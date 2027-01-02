#include "pch.h"

#include "transforms/frame_writer.h"
#include "common/log.h"
#include "transforms/chroma.h"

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
    m_converter.reset();
    m_converterFailed = false;
    m_reader = {};
}

void FrameWriter::SetFormat(const OutputFormat& format, int width, int height, IMFAttributes* attributes)
{
    m_format = format;
    m_width = EvenUp(width);
    m_height = EvenUp(height);
    m_staging = {};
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

    WriteTexture(frame, target);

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

void FrameWriter::WriteTexture(const AVFrame& frame, const TextureTarget& target)
{
    if (frame.format != AV_PIX_FMT_D3D11)
    {
        Upload(frame, target);
        return;
    }
    const DecodedTexture source(frame);
    if (source.format == m_format.dxgiFormat)
    {
        const D3D11_BOX visible = source.Visible(m_width, m_height);
        m_context->CopySubresourceRegion(target.texture.get(), target.subresource, 0, 0, 0, source.texture,
                                         source.slice, &visible);
        return;
    }
    if (!ConvertTexture(source, target))
    {
        const FramePtr picture = m_reader.Read(frame);
        Upload(*picture, target);
    }
}

// Returns false if the graphics card does not know how to do it.
bool FrameWriter::ConvertTexture(const DecodedTexture& source, const TextureTarget& target)
{
    if (m_converterFailed)
    {
        return false;
    }
    try
    {
        if (!m_converter)
        {
            m_converter = std::make_unique<TextureConverter>(m_device.get());
        }
        if (m_converter->Supports(source.format, m_format.dxgiFormat))
        {
            m_converter->Convert(source, target.texture.get(), target.subresource, m_width, m_height);
            return true;
        }
    }
    catch (const wil::ResultException& error)
    {
        Log(LogLevel::Warning, "the GPU does not convert its pictures: 0x%08lX", error.GetErrorCode());
        m_converterFailed = true;
    }
    return false;
}

void FrameWriter::ConvertPicture(const AVFrame& original, uint8_t* const planes[], const int strides[])
{
    const FramePtr grey = WithGreyChroma(original);
    const AVFrame& picture = grey ? *grey : original;
    const bool isEven = picture.width == m_width && picture.height == m_height;
    const FramePtr even = isEven ? nullptr : MakeEven(picture, m_width, m_height);
    const AVFrame& frame = isEven ? picture : *even;
    const auto sourceFormat = static_cast<AVPixelFormat>(frame.format);

    const bool keepsMatrix = m_matrix == AVCOL_SPC_UNSPECIFIED;
    if (keepsMatrix && ConvertTo420(frame, m_format.pixelFormat, planes, strides))
    {
        return;
    }
    if (keepsMatrix && sourceFormat == m_format.pixelFormat)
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
        if (!keepsMatrix && !isRgb(source->format))
        {
            source->colorspace = m_matrix;
        }
    }
    if (source->chroma_location == AVCHROMA_LOC_UNSPECIFIED)
    {
        // This is where players expect the colours if nobody tells them. swscale would take the middle.
        source->chroma_location = AVCHROMA_LOC_LEFT;
    }
    target->chroma_location = source->chroma_location;
    ThrowIfAvFailed(sws_scale_frame(m_scaler.get(), target.get(), source.get()));
}

} // namespace lc
