#include "pch.h"

#include "transforms/frame_writer.h"
#include "common/log.h"

#include <emmintrin.h>

namespace lc
{
namespace
{

const OutputFormat kNv12{MFVideoFormat_NV12, AV_PIX_FMT_NV12, DXGI_FORMAT_NV12};
const OutputFormat kP010{MFVideoFormat_P010, AV_PIX_FMT_P010LE, DXGI_FORMAT_P010};
const OutputFormat kYuy2{MFVideoFormat_YUY2, AV_PIX_FMT_YUYV422, DXGI_FORMAT_YUY2};
const OutputFormat kYv12{MFVideoFormat_YV12, AV_PIX_FMT_YUV420P, DXGI_FORMAT_UNKNOWN};
const OutputFormat kIyuv{MFVideoFormat_IYUV, AV_PIX_FMT_YUV420P, DXGI_FORMAT_UNKNOWN};
const OutputFormat kI420{MFVideoFormat_I420, AV_PIX_FMT_YUV420P, DXGI_FORMAT_UNKNOWN};
const OutputFormat kY210{MFVideoFormat_Y210, AV_PIX_FMT_Y210LE, DXGI_FORMAT_Y210};
const OutputFormat kRgb32{MFVideoFormat_RGB32, AV_PIX_FMT_BGR0, DXGI_FORMAT_B8G8R8X8_UNORM};
const OutputFormat kArgb32{MFVideoFormat_ARGB32, AV_PIX_FMT_BGRA, DXGI_FORMAT_B8G8R8A8_UNORM};

// How many samples the others may hold at the same time. A player needs a dozen, but a program that
// collects pictures should be stopped by its memory and not by us. They are allocated on demand.
constexpr DWORD kMaxSamples = 4096;

constexpr int EvenUp(int value) noexcept
{
    return (value + 1) & ~1;
}

// Interleaves the rows of two chroma planes. FFmpeg would do this too, but not with the GPU's strides.
void InterleaveRow8(const uint8_t* u, const uint8_t* v, uint8_t* target, int width) noexcept
{
    int x = 0;
    for (; x + 16 <= width; x += 16)
    {
        const __m128i blue = _mm_loadu_si128(reinterpret_cast<const __m128i*>(u + x));
        const __m128i red = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + x));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(target + 2 * x), _mm_unpacklo_epi8(blue, red));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(target + 2 * x + 16), _mm_unpackhi_epi8(blue, red));
    }
    for (; x < width; ++x)
    {
        target[2 * x] = u[x];
        target[2 * x + 1] = v[x];
    }
}

// P010 keeps its 10 bits at the top of each word, FFmpeg's planar formats keep them at the bottom.
void ShiftRow16(const uint16_t* source, uint16_t* target, int width, int shift) noexcept
{
    const __m128i count = _mm_cvtsi32_si128(shift);
    int x = 0;
    for (; x + 8 <= width; x += 8)
    {
        const __m128i row = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + x));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(target + x), _mm_sll_epi16(row, count));
    }
    for (; x < width; ++x)
    {
        target[x] = static_cast<uint16_t>(source[x] << shift);
    }
}

void InterleaveRow16(const uint16_t* u, const uint16_t* v, uint16_t* target, int width, int shift) noexcept
{
    const __m128i count = _mm_cvtsi32_si128(shift);
    int x = 0;
    for (; x + 8 <= width; x += 8)
    {
        const __m128i blue = _mm_sll_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(u + x)), count);
        const __m128i red = _mm_sll_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(v + x)), count);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(target + 2 * x), _mm_unpacklo_epi16(blue, red));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(target + 2 * x + 8), _mm_unpackhi_epi16(blue, red));
    }
    for (; x < width; ++x)
    {
        target[2 * x] = static_cast<uint16_t>(u[x] << shift);
        target[2 * x + 1] = static_cast<uint16_t>(v[x] << shift);
    }
}

bool IsPlanar420(AVPixelFormat format, int depth) noexcept
{
    switch (depth)
    {
    case 8:
        return format == AV_PIX_FMT_YUV420P || format == AV_PIX_FMT_YUVJ420P;
    case 10:
        return format == AV_PIX_FMT_YUV420P10LE;
    case 12:
        return format == AV_PIX_FMT_YUV420P12LE;
    default:
        return false;
    }
}

// Repeats the last column and row of a picture with odd dimensions, since samples need even ones. What comes behind
// the picture must not be read instead: uncompressed video is in a buffer that ends with the last pixel.
FramePtr MakeEven(const AVFrame& frame, int width, int height)
{
    const auto format = static_cast<AVPixelFormat>(frame.format);
    FramePtr even = AllocateFrame();
    even->format = format;
    even->width = width;
    even->height = height;
    ThrowIfAvFailed(av_frame_get_buffer(even.get(), 0));
    ThrowIfAvFailed(av_frame_copy_props(even.get(), &frame));
    av_image_copy2(even->data, even->linesize, frame.data, frame.linesize, format, frame.width, frame.height);

    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(format);
    for (int plane = 0; plane < av_pix_fmt_count_planes(format); ++plane)
    {
        const int shift = plane == 1 || plane == 2 ? descriptor->log2_chroma_h : 0;
        const int rows = AV_CEIL_RSHIFT(frame.height, shift);
        const auto bytes = static_cast<size_t>(av_image_get_linesize(format, frame.width, plane));
        const auto evenBytes = static_cast<size_t>(av_image_get_linesize(format, width, plane));
        const auto row = [&](int y) { return even->data[plane] + ptrdiff_t{even->linesize[plane]} * y; };
        for (int y = 0; y < rows; ++y)
        {
            memcpy(row(y) + bytes, row(y) + bytes - (evenBytes - bytes), evenBytes - bytes);
        }
        for (int y = rows; y < AV_CEIL_RSHIFT(height, shift); ++y)
        {
            memcpy(row(y), row(rows - 1), evenBytes);
        }
    }
    return even;
}

// What the textures of a format are for: everybody reads them, and the video processor writes some.
UINT BindFlagsFor(ID3D11Device* device, DXGI_FORMAT format)
{
    constexpr UINT kTarget = D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT;
    UINT support = 0;
    const bool isTarget = SUCCEEDED(device->CheckFormatSupport(format, &support)) && (support & kTarget) != 0;
    return D3D11_BIND_SHADER_RESOURCE | (isTarget ? D3D11_BIND_RENDER_TARGET : 0);
}

struct PlaneLayout
{
    uint8_t* planes[4] = {};
    int strides[4] = {};
};

// Where the planes of a picture are when it starts at `data` and its rows are `pitch` bytes apart.
PlaneLayout LayOut(const OutputFormat& format, uint8_t* data, int pitch, int height) noexcept
{
    PlaneLayout layout;
    layout.planes[0] = data;
    layout.strides[0] = pitch;
    if (format.pixelFormat == AV_PIX_FMT_NV12 || format.pixelFormat == AV_PIX_FMT_P010LE)
    {
        layout.planes[1] = data + ptrdiff_t{pitch} * height;
        layout.strides[1] = pitch;
    }
    else if (format.pixelFormat == AV_PIX_FMT_YUV420P)
    {
        const int chromaPitch = pitch / 2;
        uint8_t* first = data + ptrdiff_t{pitch} * height;
        uint8_t* second = first + ptrdiff_t{chromaPitch} * (height / 2);
        const bool redFirst = format.subtype == MFVideoFormat_YV12;
        layout.planes[1] = redFirst ? second : first;
        layout.planes[2] = redFirst ? first : second;
        layout.strides[1] = chromaPitch;
        layout.strides[2] = chromaPitch;
    }
    return layout;
}

} // namespace

std::vector<DXGI_FORMAT> TextureFormatsOf(ID3D11Device* device)
{
    std::vector<DXGI_FORMAT> formats;
    for (const OutputFormat& format : {kNv12, kP010, kYuy2, kY210, kRgb32, kArgb32})
    {
        // CheckFormatSupport() promises too much for some devices. Creating a texture shows the truth.
        const D3D11_TEXTURE2D_DESC description{
            .Width = 64,
            .Height = 64,
            .MipLevels = 1,
            .ArraySize = 1,
            .Format = format.dxgiFormat,
            .SampleDesc = {1, 0},
            .Usage = D3D11_USAGE_DEFAULT,
            .BindFlags = BindFlagsFor(device, format.dxgiFormat),
        };
        wil::com_ptr<ID3D11Texture2D> texture;
        if (SUCCEEDED(device->CreateTexture2D(&description, nullptr, texture.put())))
        {
            formats.push_back(format.dxgiFormat);
        }
    }
    return formats;
}

std::vector<OutputFormat> OutputFormatsFor(AVPixelFormat decoded, std::span<const DXGI_FORMAT> textureFormats)
{
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(decoded);
    std::vector<OutputFormat> formats;
    if (descriptor && (descriptor->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)))
    {
        if (descriptor->flags & AV_PIX_FMT_FLAG_ALPHA && !(descriptor->flags & AV_PIX_FMT_FLAG_PAL))
        {
            formats = {kRgb32, kArgb32, kNv12, kYuy2};
        }
        else
        {
            formats = {kRgb32, kNv12, kYuy2};
        }
    }
    else if (descriptor && descriptor->comp[0].depth > 8)
    {
        // Every renderer accepts P010, while few accept the 4:2:2 formats: offer those second.
        formats = {kP010, kY210, kNv12, kYv12, kIyuv, kI420, kYuy2};
        if (descriptor->log2_chroma_w == 1 && descriptor->log2_chroma_h == 1)
        {
            formats.erase(formats.begin() + 1);
        }
    }
    else
    {
        // A caller may want the last two all the same.
        formats = {kNv12, kYv12, kIyuv, kI420, kYuy2, kP010, kY210};
    }
    if (!textureFormats.empty())
    {
        // Pictures with 4:2:0 chroma usually come from the GPU, which converts between NV12 and P010 only.
        const bool halfHeightChroma = descriptor && descriptor->log2_chroma_h == 1;
        std::erase_if(formats, [&](const OutputFormat& format) {
            return std::ranges::find(textureFormats, format.dxgiFormat) == textureFormats.end() ||
                   (halfHeightChroma && format.dxgiFormat == DXGI_FORMAT_YUY2);
        });
    }
    return formats;
}

void FrameWriter::SetDevice(IMFDXGIDeviceManager* manager, ID3D11Device* device)
{
    m_manager = manager;
    m_device = device;
    m_context.reset();
    if (device)
    {
        device->GetImmediateContext(&m_context);
    }
    m_allocator.reset();
    m_staging = {};
    m_processor.reset();
    m_processorEnumerator.reset();
}

void FrameWriter::SetFormat(const OutputFormat& format, int width, int height, IMFAttributes* attributes)
{
    m_format = format;
    m_width = EvenUp(width);
    m_height = EvenUp(height);
    m_staging = {};
    m_processor.reset();
    m_processorEnumerator.reset();
    m_scaler.reset();

    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(MFCreateMediaType(&type));
    THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, format.subtype));
    THROW_IF_FAILED(MFSetAttributeSize(type.get(), MF_MT_FRAME_SIZE, m_width, m_height));

    wil::com_ptr<IMFAttributes> allocation;
    THROW_IF_FAILED(MFCreateAttributes(&allocation, 8));
    if (m_device)
    {
        UINT32 bindFlags = 0;
        if (attributes)
        {
            // Nothing is decoded into these textures, and graphics cards refuse that together with what we need.
            bindFlags = MFGetAttributeUINT32(attributes, MF_SA_D3D11_BINDFLAGS, 0) & ~D3D11_BIND_DECODER;
            for (const GUID& key : {MF_SA_D3D11_SHARED, MF_SA_D3D11_SHARED_WITHOUT_MUTEX})
            {
                if (const UINT32 value = MFGetAttributeUINT32(attributes, key, FALSE))
                {
                    THROW_IF_FAILED(allocation->SetUINT32(key, value));
                }
            }
        }
        bindFlags |= BindFlagsFor(m_device.get(), format.dxgiFormat);
        THROW_IF_FAILED(allocation->SetUINT32(MF_SA_D3D11_BINDFLAGS, bindFlags));
        THROW_IF_FAILED(allocation->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT));
    }

    m_allocator.reset();
    THROW_IF_FAILED(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&m_allocator)));
    if (m_manager)
    {
        THROW_IF_FAILED(m_allocator->SetDirectXManager(m_manager.get()));
    }
    THROW_IF_FAILED(m_allocator->InitializeSampleAllocatorEx(1, kMaxSamples, allocation.get(), type.get()));
}

wil::com_ptr<IMFSample> FrameWriter::AllocateSample()
{
    wil::com_ptr<IMFSample> sample;
    THROW_IF_FAILED(m_allocator->AllocateSample(&sample));
    return sample;
}

wil::com_ptr<IMFSample> FrameWriter::Write(const AVFrame& frame)
{
    wil::com_ptr<IMFSample> sample = AllocateSample();
    if (!m_device)
    {
        WriteToMemory(frame, sample.get());
        return sample;
    }

    wil::com_ptr<IMFMediaBuffer> buffer;
    THROW_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
    const auto dxgiBuffer = buffer.query<IMFDXGIBuffer>();
    TextureTarget target;
    THROW_IF_FAILED(dxgiBuffer->GetResource(IID_PPV_ARGS(&target.texture)));
    THROW_IF_FAILED(dxgiBuffer->GetSubresourceIndex(&target.subresource));

    // Only textures shared between devices have a mutex.
    const auto mutex = target.texture.try_query<IDXGIKeyedMutex>();
    if (mutex)
    {
        THROW_IF_FAILED(mutex->AcquireSync(0, INFINITE));
    }
    const auto release = wil::scope_exit([&] {
        if (mutex)
        {
            mutex->ReleaseSync(0);
        }
    });

    if (frame.format != AV_PIX_FMT_D3D11)
    {
        Upload(frame, target);
    }
    else
    {
        D3D11_TEXTURE2D_DESC description{};
        reinterpret_cast<ID3D11Texture2D*>(frame.data[0])->GetDesc(&description);
        if (description.Format == m_format.dxgiFormat)
        {
            CopyTexture(frame, target);
        }
        else
        {
            ConvertTexture(frame, target);
        }
    }

    // Consumers that read the buffer as memory need to know its length.
    DWORD length = 0;
    THROW_IF_FAILED(buffer->GetMaxLength(&length));
    THROW_IF_FAILED(buffer->SetCurrentLength(length));
    return sample;
}

void FrameWriter::WriteToMemory(const AVFrame& frame, IMFSample* sample)
{
    THROW_HR_IF(E_UNEXPECTED, frame.format == AV_PIX_FMT_D3D11);
    wil::com_ptr<IMFMediaBuffer> buffer;
    THROW_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
    const auto surface = buffer.query<IMF2DBuffer2>();
    BYTE* scanline = nullptr;
    LONG pitch = 0;
    BYTE* start = nullptr;
    DWORD length = 0;
    THROW_IF_FAILED(surface->Lock2DSize(MF2DBuffer_LockFlags_Write, &scanline, &pitch, &start, &length));
    {
        const auto unlock = wil::scope_exit([&] { surface->Unlock2D(); });
        const PlaneLayout layout = LayOut(m_format, scanline, pitch, m_height);
        ConvertPicture(frame, layout.planes, layout.strides);
    }
    DWORD contiguousLength = 0;
    THROW_IF_FAILED(surface->GetContiguousLength(&contiguousLength));
    THROW_IF_FAILED(buffer->SetCurrentLength(contiguousLength));
}

void FrameWriter::CreateStagingTextures()
{
    const D3D11_TEXTURE2D_DESC description{
        .Width = static_cast<UINT>(m_width),
        .Height = static_cast<UINT>(m_height),
        .MipLevels = 1,
        .ArraySize = 1,
        .Format = m_format.dxgiFormat,
        .SampleDesc = {1, 0},
        .Usage = D3D11_USAGE_STAGING,
        .BindFlags = 0,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,
        .MiscFlags = 0,
    };
    for (auto& texture : m_staging)
    {
        THROW_IF_FAILED(m_device->CreateTexture2D(&description, nullptr, texture.put()));
    }
}

void FrameWriter::Upload(const AVFrame& frame, const TextureTarget& target)
{
    if (!m_staging[0])
    {
        CreateStagingTextures();
    }
    ID3D11Texture2D* staging = m_staging[m_nextStaging].get();
    m_nextStaging = (m_nextStaging + 1) % m_staging.size();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    THROW_IF_FAILED(m_context->Map(staging, 0, D3D11_MAP_WRITE, 0, &mapped));
    {
        const auto unmap = wil::scope_exit([&] { m_context->Unmap(staging, 0); });
        const PlaneLayout layout =
            LayOut(m_format, static_cast<uint8_t*>(mapped.pData), static_cast<int>(mapped.RowPitch), m_height);
        ConvertPicture(frame, layout.planes, layout.strides);
    }
    m_context->CopySubresourceRegion(target.texture.get(), target.subresource, 0, 0, 0, staging, 0, nullptr);
}

void FrameWriter::CopyTexture(const AVFrame& frame, const TextureTarget& target)
{
    // The decoder works on surfaces that are larger than the picture.
    const UINT left = static_cast<UINT>(frame.crop_left) & ~1u;
    const UINT top = static_cast<UINT>(frame.crop_top) & ~1u;
    const D3D11_BOX box{left, top, 0, left + m_width, top + m_height, 1};
    auto* source = reinterpret_cast<ID3D11Texture2D*>(frame.data[0]);
    const auto slice = static_cast<UINT>(reinterpret_cast<intptr_t>(frame.data[1]));
    m_context->CopySubresourceRegion(target.texture.get(), target.subresource, 0, 0, 0, source, slice, &box);
}

void FrameWriter::ConvertTexture(const AVFrame& frame, const TextureTarget& target)
{
    const auto videoDevice = m_device.query<ID3D11VideoDevice>();
    const auto videoContext = m_context.query<ID3D11VideoContext>();
    auto* source = reinterpret_cast<ID3D11Texture2D*>(frame.data[0]);
    const auto slice = static_cast<UINT>(reinterpret_cast<intptr_t>(frame.data[1]));

    if (!m_processor)
    {
        D3D11_TEXTURE2D_DESC description{};
        source->GetDesc(&description);
        const D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{
            .InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE,
            .InputFrameRate = {1, 1},
            .InputWidth = description.Width,
            .InputHeight = description.Height,
            .OutputFrameRate = {1, 1},
            .OutputWidth = static_cast<UINT>(m_width),
            .OutputHeight = static_cast<UINT>(m_height),
            .Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL,
        };
        THROW_IF_FAILED(videoDevice->CreateVideoProcessorEnumerator(&content, m_processorEnumerator.put()));
        THROW_IF_FAILED(videoDevice->CreateVideoProcessor(m_processorEnumerator.get(), 0, m_processor.put()));
        // Only the number of bits changes. The same colour space on both sides keeps the driver from
        // converting anything else, and the picture must not be "enhanced" either.
        const D3D11_VIDEO_PROCESSOR_COLOR_SPACE colorSpace{};
        videoContext->VideoProcessorSetStreamColorSpace(m_processor.get(), 0, &colorSpace);
        videoContext->VideoProcessorSetOutputColorSpace(m_processor.get(), &colorSpace);
        videoContext->VideoProcessorSetStreamAutoProcessingMode(m_processor.get(), 0, FALSE);
    }

    const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDescription{
        .FourCC = 0,
        .ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D,
        .Texture2D = {.MipSlice = 0, .ArraySlice = slice},
    };
    wil::com_ptr<ID3D11VideoProcessorInputView> input;
    THROW_IF_FAILED(videoDevice->CreateVideoProcessorInputView(source, m_processorEnumerator.get(), &inputDescription,
                                                               input.put()));
    const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDescription{
        .ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY,
        .Texture2DArray = {.MipSlice = 0, .FirstArraySlice = target.subresource, .ArraySize = 1},
    };
    wil::com_ptr<ID3D11VideoProcessorOutputView> output;
    THROW_IF_FAILED(videoDevice->CreateVideoProcessorOutputView(target.texture.get(), m_processorEnumerator.get(),
                                                                &outputDescription, output.put()));

    const LONG left = static_cast<LONG>(frame.crop_left) & ~1;
    const LONG top = static_cast<LONG>(frame.crop_top) & ~1;
    const RECT visible{left, top, left + m_width, top + m_height};
    const RECT whole{0, 0, m_width, m_height};
    videoContext->VideoProcessorSetStreamSourceRect(m_processor.get(), 0, TRUE, &visible);
    videoContext->VideoProcessorSetStreamDestRect(m_processor.get(), 0, TRUE, &whole);
    const D3D11_VIDEO_PROCESSOR_STREAM stream{.Enable = TRUE, .pInputSurface = input.get()};
    THROW_IF_FAILED(videoContext->VideoProcessorBlt(m_processor.get(), output.get(), 0, 1, &stream));
}

void FrameWriter::ConvertPicture(const AVFrame& original, uint8_t* const planes[4], const int strides[4])
{
    const FramePtr grey = WithGreyChroma(original);
    const AVFrame& picture = grey ? *grey : original;
    const bool isEven = picture.width == m_width && picture.height == m_height;
    const FramePtr even = isEven ? nullptr : MakeEven(picture, m_width, m_height);
    const AVFrame& frame = isEven ? picture : *even;
    const auto sourceFormat = static_cast<AVPixelFormat>(frame.format);
    const int chromaWidth = m_width / 2;
    const int chromaHeight = m_height / 2;

    if (m_format.pixelFormat == AV_PIX_FMT_NV12 && IsPlanar420(sourceFormat, 8))
    {
        av_image_copy_plane(planes[0], strides[0], frame.data[0], frame.linesize[0], m_width, m_height);
        for (int y = 0; y < chromaHeight; ++y)
        {
            InterleaveRow8(frame.data[1] + ptrdiff_t{frame.linesize[1]} * y,
                           frame.data[2] + ptrdiff_t{frame.linesize[2]} * y, planes[1] + ptrdiff_t{strides[1]} * y,
                           chromaWidth);
        }
        return;
    }
    if (m_format.pixelFormat == AV_PIX_FMT_P010LE && (IsPlanar420(sourceFormat, 10) || IsPlanar420(sourceFormat, 12)))
    {
        const int shift = IsPlanar420(sourceFormat, 10) ? 6 : 4;
        const auto row = [&](int plane, int y) {
            return reinterpret_cast<const uint16_t*>(frame.data[plane] + ptrdiff_t{frame.linesize[plane]} * y);
        };
        for (int y = 0; y < m_height; ++y)
        {
            ShiftRow16(row(0, y), reinterpret_cast<uint16_t*>(planes[0] + ptrdiff_t{strides[0]} * y), m_width, shift);
        }
        for (int y = 0; y < chromaHeight; ++y)
        {
            InterleaveRow16(row(1, y), row(2, y), reinterpret_cast<uint16_t*>(planes[1] + ptrdiff_t{strides[1]} * y),
                            chromaWidth, shift);
        }
        return;
    }

    if (sourceFormat == m_format.pixelFormat)
    {
        // Not a job for swscale: when it only has to copy, its threads forget rows of chroma.
        av_image_copy2(planes, strides, frame.data, frame.linesize, sourceFormat, m_width, m_height);
        return;
    }

    // Everything else goes through swscale. It should only change the layout and never the meaning of the
    // values, so it does not get to know about high dynamic range and wide gamut: it would map them to
    // something else. RGB is the exception: when it becomes YUV, it is BT.709 like the media type says.
    if (!m_scaler)
    {
        m_scaler.reset(sws_alloc_context());
        THROW_IF_NULL_ALLOC(m_scaler.get());
        m_scaler->flags = SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT;
    }
    const AVPixFmtDescriptor* sourceLayout = av_pix_fmt_desc_get(sourceFormat);
    const AVPixFmtDescriptor* targetLayout = av_pix_fmt_desc_get(m_format.pixelFormat);
    // As many threads as useful, except for 4:1:0, where they make the same mistake as with copies.
    m_scaler->threads = sourceLayout->log2_chroma_h > 1 ? 1 : 0;
    FramePtr source(av_frame_clone(&frame));
    THROW_IF_NULL_ALLOC(source.get());
    source->color_primaries = AVCOL_PRI_UNSPECIFIED;
    source->color_trc = AVCOL_TRC_UNSPECIFIED;
    if (m_height % (2 << std::max(sourceLayout->log2_chroma_h, targetLayout->log2_chroma_h)) != 0)
    {
        // The fields of an interlaced picture are converted separately, but only if each has its own rows of chroma.
        source->flags &= ~AV_FRAME_FLAG_INTERLACED;
    }

    FramePtr target = AllocateFrame();
    target->flags = source->flags;
    target->format = m_format.pixelFormat;
    target->width = m_width;
    target->height = m_height;
    for (int i = 0; i < 4; ++i)
    {
        target->data[i] = planes[i];
        target->linesize[i] = strides[i];
    }
    const auto isRgb = [](int format) {
        const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(format));
        return descriptor && (descriptor->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) != 0;
    };
    if (!isRgb(source->format))
    {
        // The target has the same matrix, so it does not matter which one it is. swscale does not know all of them.
        source->colorspace = AVCOL_SPC_BT709;
    }
    if (isRgb(source->format) && !isRgb(target->format))
    {
        target->colorspace = AVCOL_SPC_BT709;
        target->color_range = AVCOL_RANGE_MPEG;
    }
    else
    {
        target->colorspace = source->colorspace;
        target->color_range = source->color_range;
        target->chroma_location = source->chroma_location;
    }
    ThrowIfAvFailed(sws_scale_frame(m_scaler.get(), target.get(), source.get()));
}

} // namespace lc
