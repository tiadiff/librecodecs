#include "pch.h"

#include "codecs/decoded_texture.h"

#include <emmintrin.h>

namespace lc
{
namespace
{

// What FFmpeg calls the formats that graphics cards decode to.
AVPixelFormat PixelFormatOf(DXGI_FORMAT format) noexcept
{
    switch (format)
    {
    case DXGI_FORMAT_NV12:
        return AV_PIX_FMT_NV12;
    case DXGI_FORMAT_P010:
        return AV_PIX_FMT_P010LE;
    case DXGI_FORMAT_P016:
        return AV_PIX_FMT_P012LE;
    case DXGI_FORMAT_YUY2:
        return AV_PIX_FMT_YUYV422;
    case DXGI_FORMAT_Y210:
        return AV_PIX_FMT_Y210LE;
    case DXGI_FORMAT_Y216:
        return AV_PIX_FMT_Y212LE;
    case DXGI_FORMAT_AYUV:
        return AV_PIX_FMT_VUYX;
    case DXGI_FORMAT_Y410:
        return AV_PIX_FMT_XV30LE;
    case DXGI_FORMAT_Y416:
        return AV_PIX_FMT_XV36LE;
    default:
        return AV_PIX_FMT_NONE;
    }
}

wil::com_ptr<ID3D11DeviceContext> ContextOf(ID3D11DeviceChild* object)
{
    wil::com_ptr<ID3D11Device> device;
    object->GetDevice(device.put());
    wil::com_ptr<ID3D11DeviceContext> context;
    device->GetImmediateContext(context.put());
    return context;
}

} // namespace

DecodedTexture::DecodedTexture(const AVFrame& frame)
    : texture(reinterpret_cast<ID3D11Texture2D*>(frame.data[0])),
      slice(static_cast<UINT>(reinterpret_cast<intptr_t>(frame.data[1]))),
      left(static_cast<UINT>(frame.crop_left) & ~1u), top(static_cast<UINT>(frame.crop_top) & ~1u)
{
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    format = description.Format;
    texture->GetDevice(device.put());
}

D3D11_BOX DecodedTexture::Visible(int width, int height) const noexcept
{
    return {left, top, 0, left + static_cast<UINT>(width), top + static_cast<UINT>(height), 1};
}

// A texture that the CPU can read. It belongs to the picture that comes through it as well, until that is gone.
struct TextureReader::Staging
{
    wil::com_ptr<ID3D11Texture2D> texture;
    bool isMapped = false;
};

std::shared_ptr<TextureReader::Staging> TextureReader::FindStaging(ID3D11Device* device, DXGI_FORMAT format, UINT width,
                                                                   UINT height)
{
    if (m_device.get() != device || m_description.Format != format || m_description.Width != width ||
        m_description.Height != height)
    {
        m_stagings.clear();
        m_device = device;
        m_description = {
            .Width = width,
            .Height = height,
            .MipLevels = 1,
            .ArraySize = 1,
            .Format = format,
            .SampleDesc = {1, 0},
            .Usage = D3D11_USAGE_STAGING,
            .CPUAccessFlags = D3D11_CPU_ACCESS_READ,
        };
    }
    for (const auto& staging : m_stagings)
    {
        if (staging.use_count() == 1)
        {
            if (std::exchange(staging->isMapped, false))
            {
                ContextOf(staging->texture.get())->Unmap(staging->texture.get(), 0);
            }
            return staging;
        }
    }
    auto staging = std::make_shared<Staging>();
    THROW_IF_FAILED(device->CreateTexture2D(&m_description, nullptr, staging->texture.put()));
    m_stagings.push_back(staging);
    return staging;
}

FramePtr TextureReader::Begin(const AVFrame& frame)
{
    const DecodedTexture source(frame);
    const AVPixelFormat format = PixelFormatOf(source.format);
    THROW_HR_IF(MF_E_INVALIDMEDIATYPE, format == AV_PIX_FMT_NONE);
    const int width = (frame.width + 1) & ~1; // colours in half the resolution need even dimensions
    const int height = (frame.height + 1) & ~1;
    auto staging = FindStaging(source.device.get(), source.format, static_cast<UINT>(width), static_cast<UINT>(height));
    const D3D11_BOX visible = source.Visible(width, height);
    const auto context = ContextOf(source.texture);
    context->CopySubresourceRegion(staging->texture.get(), 0, 0, 0, 0, source.texture, source.slice, &visible);
    context->Flush();

    FramePtr picture = AllocateFrame();
    ThrowIfAvFailed(av_frame_copy_props(picture.get(), &frame));
    picture->crop_left = 0;
    picture->crop_top = 0;
    picture->crop_right = 0;
    picture->crop_bottom = 0;
    picture->format = format;
    picture->width = frame.width;
    picture->height = frame.height;

    auto owner = std::make_unique<std::shared_ptr<Staging>>(std::move(staging));
    const auto release = [](void* opaque, uint8_t*) { delete static_cast<std::shared_ptr<Staging>*>(opaque); };
    picture->buf[0] = av_buffer_create(nullptr, 0, release, owner.get(), AV_BUFFER_FLAG_READONLY);
    THROW_IF_NULL_ALLOC(picture->buf[0]);
    owner.release();
    return picture;
}

void TextureReader::Finish(AVFrame& picture)
{
    if (!IsOnItsWay(picture))
    {
        return;
    }
    Staging& staging = **static_cast<std::shared_ptr<Staging>*>(av_buffer_get_opaque(picture.buf[0]));
    D3D11_MAPPED_SUBRESOURCE mapped{};
    THROW_IF_FAILED(ContextOf(staging.texture.get())->Map(staging.texture.get(), 0, D3D11_MAP_READ, 0, &mapped));
    staging.isMapped = true;

    const auto pitch = static_cast<int>(mapped.RowPitch);
    picture.data[0] = static_cast<uint8_t*>(mapped.pData);
    picture.linesize[0] = pitch;
    if (av_pix_fmt_count_planes(static_cast<AVPixelFormat>(picture.format)) == 2)
    {
        picture.data[1] = picture.data[0] + ptrdiff_t{pitch} * ((picture.height + 1) & ~1);
        picture.linesize[1] = pitch;
    }
}

// A Main 12 picture that arrives on a second card is in P012: 12 significant bits in the high end
// of each word and one UV plane. Keep the exact planar samples the software decoder would return.
// In particular, converting P012 straight through the scaler may change the dither by one level.
FramePtr PlanarMain12(const AVFrame& picture)
{
    THROW_HR_IF(E_INVALIDARG, picture.format != AV_PIX_FMT_P012LE);
    FramePtr planar = AllocateFrame();
    planar->format = AV_PIX_FMT_YUV420P12LE;
    planar->width = picture.width;
    planar->height = picture.height;
    ThrowIfAvFailed(av_frame_get_buffer(planar.get(), 0));
    ThrowIfAvFailed(av_frame_copy_props(planar.get(), &picture));

    const auto load = [](const uint16_t* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); };
    const auto store = [](uint16_t* p, __m128i value) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), value); };
    const auto output = [&](int plane, int y) {
        return reinterpret_cast<uint16_t*>(planar->data[plane] + ptrdiff_t{y} * planar->linesize[plane]);
    };
    for (int y = 0; y < picture.height; ++y)
    {
        const auto* source = reinterpret_cast<const uint16_t*>(picture.data[0] + ptrdiff_t{y} * picture.linesize[0]);
        auto* luma = output(0, y);
        int x = 0;
        for (; x + 8 <= picture.width; x += 8)
        {
            store(luma + x, _mm_srli_epi16(load(source + x), 4));
        }
        for (; x < picture.width; ++x)
        {
            luma[x] = source[x] >> 4;
        }
    }
    const int pairs = AV_CEIL_RSHIFT(picture.width, 1);
    for (int y = 0; y < AV_CEIL_RSHIFT(picture.height, 1); ++y)
    {
        const auto* source = reinterpret_cast<const uint16_t*>(picture.data[1] + ptrdiff_t{y} * picture.linesize[1]);
        auto* u = output(1, y);
        auto* v = output(2, y);
        int x = 0;
        for (; x + 8 <= pairs; x += 8)
        {
            const __m128i a = load(source + 2 * x);
            const __m128i b = load(source + 2 * x + 8);
            const auto first = [](__m128i value) { return _mm_srli_epi32(_mm_slli_epi32(value, 16), 20); };
            store(u + x, _mm_packs_epi32(first(a), first(b)));
            store(v + x, _mm_packs_epi32(_mm_srli_epi32(a, 20), _mm_srli_epi32(b, 20)));
        }
        for (; x < pairs; ++x)
        {
            u[x] = source[2 * x] >> 4;
            v[x] = source[2 * x + 1] >> 4;
        }
    }
    return planar;
}

FramePtr TextureReader::Read(const AVFrame& frame)
{
    FramePtr picture = Begin(frame);
    Finish(*picture);
    return picture;
}

} // namespace lc
