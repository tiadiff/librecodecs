#include "pch.h"

#include "image/xcf_reader.h"
#include "image/color_profile.h"

#include <atomic>
#include <cmath>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>

namespace lc
{
namespace
{

constexpr int kPassThrough = 61; // The members of a group are treated as if there was no group.

float HalfToFloat(uint16_t half) noexcept
{
    const int exponent = half >> 10 & 0x1f;
    const auto fraction = static_cast<float>(half & 0x3ff);
    const float value = exponent == 0    ? std::ldexp(fraction, -24)
                        : exponent == 31 ? 0.0f // nothing that can be shown
                                         : std::ldexp(fraction + 1024, exponent - 25);
    return (half & 0x8000) != 0 ? -value : value;
}

// Whether nothing behind a layer can be seen.
bool IsOpaque(const XcfLayer& layer, int width, int height) noexcept
{
    return layer.isVisible && !layer.isGroup && !layer.hasOpacity && !layer.mask && layer.opacity >= 1 &&
           layer.left <= 0 && layer.top <= 0 && layer.left + layer.pixels.width >= width &&
           layer.top + layer.pixels.height >= height;
}

} // namespace

XcfReader::XcfReader(std::unique_ptr<InputStream> input)
    : m_data(ReadWhole(*input)), m_file({m_data->data, static_cast<size_t>(m_data->size)})
{
    constexpr int64_t kMostPixels = int64_t{1} << 28;
    THROW_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, int64_t{Width()} * Height() > kMostPixels);
    m_hasOpacity = std::ranges::none_of(m_file.Layers(),
                                        [&](const XcfLayer& layer) { return IsOpaque(layer, Width(), Height()); });
    if (IsRgbProfile(m_file.Profile()))
    {
        m_iccProfile = m_file.Profile();
    }
    for (int i = 0; i < 256; ++i)
    {
        const float shade = static_cast<float>(i) / 255;
        m_shades.push_back(m_file.Precision().isLinear ? ToScreen(shade) : shade);
    }
}

XcfReader::Band XcfReader::NewBand(int top, int bottom) const
{
    return {top, bottom, std::vector<BlendPixel>(size_t{1} * Width() * (bottom - top))};
}

// From 0 to 1.
float XcfReader::ReadNumber(const uint8_t* stored) const noexcept
{
    const XcfPrecision& precision = m_file.Precision();
    switch (precision.bytes)
    {
    case 1:
        return static_cast<float>(*stored) / 255;
    case 2:
        return precision.isReal ? HalfToFloat(AV_RB16(stored)) : static_cast<float>(AV_RB16(stored)) / 65535;
    case 4:
        return precision.isReal ? av_int2float(AV_RB32(stored)) : static_cast<float>(AV_RB32(stored)) / 4294967295.0f;
    default:
        return static_cast<float>(av_int2double(AV_RB64(stored)));
    }
}

std::vector<BlendPixel> XcfReader::ReadColors(const XcfLayer& layer, const RECT& part) const
{
    const XcfPrecision& precision = m_file.Precision();
    const XcfColors colors = m_file.Colors();
    const int bytes = precision.bytes;
    const int channels = colors == XcfColors::Rgb ? 3 : 1;
    const auto shadeAt = [&](const uint8_t* place) {
        if (bytes == 1)
        {
            return m_shades[*place];
        }
        const float number = ReadNumber(place);
        const float shade = std::isfinite(number) ? number : 0.0f;
        return precision.isLinear ? ToScreen(shade) : shade;
    };
    const std::vector<uint8_t> stored = m_file.Read(layer.pixels, part);
    std::vector<BlendPixel> pixels(stored.size() / static_cast<size_t>(layer.pixels.bytes));
    const uint8_t* place = stored.data();
    for (BlendPixel& pixel : pixels)
    {
        if (colors == XcfColors::Palette)
        {
            const uint8_t* const color = m_file.Palette().data() + size_t{3} * *place;
            pixel = {static_cast<float>(color[0]) / 255, static_cast<float>(color[1]) / 255,
                     static_cast<float>(color[2]) / 255, 1};
        }
        else
        {
            const float first = shadeAt(place);
            pixel = colors == XcfColors::Grey
                        ? BlendPixel{first, first, first, 1}
                        : BlendPixel{first, shadeAt(place + bytes), shadeAt(place + 2 * bytes), 1};
        }
        place += channels * bytes;
        if (layer.hasOpacity)
        {
            const float opacity = ReadNumber(place);
            const bool isHard = colors == XcfColors::Palette; // There, a pixel is visible or not.
            pixel.opacity = isHard ? (opacity >= 0.5f ? 1.0f : 0.0f) : opacity > 0 ? std::min(opacity, 1.0f) : 0.0f;
            place += bytes;
        }
    }
    return pixels;
}

// Outside of the mask, there is nothing.
void XcfReader::ApplyMask(const XcfLayer& layer, const RECT& area, std::vector<BlendPixel>& pixels) const
{
    const XcfPixels& mask = *layer.mask;
    const RECT whole{layer.left, layer.top, layer.left + mask.width, layer.top + mask.height};
    RECT common{};
    std::vector<uint8_t> stored;
    if (IntersectRect(&common, &whole, &area))
    {
        RECT part = common;
        OffsetRect(&part, -layer.left, -layer.top);
        stored = m_file.Read(mask, part);
    }
    const uint8_t* place = stored.data();
    auto pixel = pixels.begin();
    for (LONG y = area.top; y < area.bottom; ++y)
    {
        for (LONG x = area.left; x < area.right; ++x, ++pixel)
        {
            const bool isInside = y >= common.top && y < common.bottom && x >= common.left && x < common.right;
            const float opacity = isInside ? ReadNumber(place) : 0.0f;
            place += isInside ? mask.bytes : 0;
            pixel->opacity *= opacity > 0 ? std::min(opacity, 1.0f) : 0.0f;
        }
    }
}

void XcfReader::PutLayers(Band& band, const std::vector<XcfLayer>& layers) const
{
    bool isLowest = true;
    for (const XcfLayer& layer : layers)
    {
        if (!layer.isVisible)
        {
            continue;
        }
        if (layer.isGroup && layer.mode == kPassThrough)
        {
            PutLayers(band, layer.members);
        }
        else
        {
            // There is nothing below the first one that it could be mixed with.
            PutLayer(band, layer,
                     isLowest
                         ? BlendRule()
                         : BlendRule::Create(layer.mode, layer.blendSpace, layer.compositeSpace, layer.compositeMode));
        }
        isLowest = false;
    }
}

void XcfReader::PutLayer(Band& band, const XcfLayer& layer, const BlendRule& rule) const
{
    const RECT all{0, band.top, Width(), band.bottom};
    RECT area = all;
    std::vector<BlendPixel> pixels;
    if (layer.isGroup)
    {
        Band members = NewBand(band.top, band.bottom);
        PutLayers(members, layer.members);
        pixels = std::move(members.pixels);
    }
    else
    {
        const RECT whole{layer.left, layer.top, layer.left + layer.pixels.width, layer.top + layer.pixels.height};
        if (IntersectRect(&area, &whole, &all))
        {
            RECT part = area;
            OffsetRect(&part, -layer.left, -layer.top);
            pixels = ReadColors(layer, part);
        }
    }
    if (layer.mask && !pixels.empty())
    {
        ApplyMask(layer, area, pixels);
    }
    for (BlendPixel& pixel : pixels)
    {
        pixel.opacity *= layer.opacity;
    }

    const auto width = static_cast<size_t>(area.right - area.left);
    for (LONG y = band.top; y < band.bottom; ++y)
    {
        const auto row = std::span(band.pixels).subspan(size_t{1} * Width() * (y - band.top), Width());
        const bool isInside = !pixels.empty() && y >= area.top && y < area.bottom;
        const LONG left = isInside ? area.left : 0;
        const LONG right = isInside ? area.right : 0;
        if (isInside)
        {
            Blend(row.subspan(left, width), std::span(pixels).subspan(width * (y - area.top), width), rule);
        }
        if (rule.HidesWhatIsBelow())
        {
            for (LONG x = 0; x < Width(); ++x)
            {
                row[x].opacity = x >= left && x < right ? row[x].opacity : 0;
            }
        }
    }
}

Picture XcfReader::Decode(int maxSize)
{
    constexpr int kRows = 64;
    const FramePtr frame = AllocateFrame();
    frame->format = m_hasOpacity ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
    frame->width = Width();
    frame->height = Height();
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    std::atomic<HRESULT> result = S_OK;
    WorkOnRows(Height(), [&](int first, int last) noexcept {
        try
        {
            for (int top = first; top < last; top += kRows)
            {
                Band band = NewBand(top, std::min(top + kRows, last));
                PutLayers(band, m_file.Layers());
                const BlendPixel* pixel = band.pixels.data();
                for (int y = band.top; y < band.bottom; ++y)
                {
                    uint8_t* target = frame->data[0] + ptrdiff_t{frame->linesize[0]} * y;
                    for (int x = 0; x < Width(); ++x, ++pixel)
                    {
                        for (const float number : {pixel->blue, pixel->green, pixel->red, pixel->opacity})
                        {
                            *target++ = static_cast<uint8_t>(std::clamp(number, 0.0f, 1.0f) * 255 + 0.5f);
                        }
                    }
                }
            }
        }
        catch (...)
        {
            result = wil::ResultFromCaughtException();
        }
    });
    THROW_IF_FAILED(result.load());
    return RenderPicture(*frame, {
                                     .maxSize = maxSize,
                                     .isStillImage = true,
                                     .hasProfile = !m_iccProfile.empty(),
                                 });
}

} // namespace lc
