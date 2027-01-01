#include "pch.h"

#include "image/blend.h"
#include "image/sprite_reader.h"

#include <algorithm>
#include <array>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>
#include <zlib.h>

namespace lc
{
namespace
{

constexpr size_t kHeader = 128;
constexpr size_t kFrameHeader = 16;
constexpr int kLongestSide = 8192;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

// See https://github.com/aseprite/aseprite/blob/main/docs/ase-file-specs.md.
class SpriteReader final : public PictureReader
{
public:
    explicit SpriteReader(std::span<const uint8_t> file)
        : m_width(AV_RL16(&file[8])), m_height(AV_RL16(&file[10])), m_bytes(AV_RL16(&file[12]) / 8)
    {
        Require(m_width > 0 && m_height > 0 && m_width <= kLongestSide && m_height <= kLongestSide);
        Require(m_bytes == 1 || m_bytes == 2 || m_bytes == 4);
        m_hole = file[28];
        for (size_t i = 0; i < m_palette.size(); ++i)
        {
            m_palette[i] = {static_cast<uint8_t>(i), static_cast<uint8_t>(i), static_cast<uint8_t>(i), 255};
        }
        m_pixels.resize(size_t{1} * m_width * m_height);
        ReadFrame(file.subspan(kHeader));
        Require(std::ranges::any_of(m_pixels, [](const BlendPixel& pixel) { return pixel.opacity > 0; }));
    }

    int Width() const noexcept override { return m_width * Factor(kUsual); }
    int Height() const noexcept override { return m_height * Factor(kUsual); }
    bool HasAlpha() const noexcept override { return true; }

    // The pixels have to stay sharp, so every one becomes a square.
    Picture Decode(int maxSize) override
    {
        const int factor = Factor(maxSize > 0 ? maxSize : kUsual);
        const int longer = std::max(m_width, m_height);
        const int skip = maxSize > 0 && longer > maxSize ? (longer + maxSize - 1) / maxSize : 1;
        Picture picture{.width = std::max(m_width * factor / skip, 1),
                        .height = std::max(m_height * factor / skip, 1),
                        .hasAlpha = true};
        picture.pixels.resize(size_t{4} * picture.width * picture.height);
        for (int y = 0; y < picture.height; ++y)
        {
            for (int x = 0; x < picture.width; ++x)
            {
                // Larger pictures than wanted become smaller: the middle of several pixels.
                float sum[4]{};
                for (int row = 0; row < skip; ++row)
                {
                    for (int column = 0; column < skip; ++column)
                    {
                        const int sourceX = std::min((x * skip + column) / factor, m_width - 1);
                        const int sourceY = std::min((y * skip + row) / factor, m_height - 1);
                        const BlendPixel& pixel = m_pixels[size_t{1} * sourceY * m_width + sourceX];
                        sum[0] += pixel.blue * pixel.opacity;
                        sum[1] += pixel.green * pixel.opacity;
                        sum[2] += pixel.red * pixel.opacity;
                        sum[3] += pixel.opacity;
                    }
                }
                uint8_t* const target = &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)];
                for (int channel = 0; channel < 3; ++channel)
                {
                    const float value = sum[3] > 0 ? sum[channel] / sum[3] : 0;
                    target[channel] = static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255 + 0.5f);
                }
                target[3] =
                    static_cast<uint8_t>(std::clamp(sum[3] / static_cast<float>(skip * skip), 0.0f, 1.0f) * 255 + 0.5f);
            }
        }
        return picture;
    }

private:
    static constexpr int kUsual = 1024;

    int Factor(int size) const noexcept { return std::max(size / std::max(m_width, m_height), 1); }

    struct Layer
    {
        bool isVisible = false;
        int mode = 0;
        float opacity = 1;
    };

    void ReadFrame(std::span<const uint8_t> file)
    {
        Require(file.size() >= kFrameHeader);
        const size_t end = std::min<size_t>(AV_RL32(file.data()), file.size());
        std::vector<bool> isOpen = {true}; // whether the groups around a layer can be seen
        for (size_t place = kFrameHeader; place + 6 <= end;)
        {
            const size_t length = AV_RL32(&file[place]);
            Require(length >= 6);
            const std::span<const uint8_t> piece = file.subspan(place + 6, std::min(length, end - place) - 6);
            switch (AV_RL16(&file[place + 4]))
            {
            case 0x0004:
            case 0x0011:
                ReadOldPalette(piece, AV_RL16(&file[place + 4]) == 0x0011);
                break;
            case 0x2004:
                if (piece.size() >= 16)
                {
                    const size_t depth = std::min<size_t>(AV_RL16(&piece[4]), isOpen.size() - 1);
                    const bool isVisible = (piece[0] & 1) != 0 && isOpen[depth];
                    isOpen.resize(depth + 1);
                    isOpen.push_back(isVisible);
                    m_layers.push_back({isVisible, AV_RL16(&piece[10]), static_cast<float>(piece[12]) / 255});
                }
                break;
            case 0x2005:
                Draw(piece);
                break;
            case 0x2019:
                for (size_t i = piece.size() >= 20 ? AV_RL32(&piece[4]) : 256, entry = 20;
                     i < m_palette.size() && entry + 6 <= piece.size(); ++i)
                {
                    m_palette[i] = {piece[entry + 2], piece[entry + 3], piece[entry + 4], piece[entry + 5]};
                    const bool hasName = (piece[entry] & 1) != 0 && entry + 8 <= piece.size();
                    entry += 6 + (hasName ? 2 + size_t{AV_RL16(&piece[entry + 6])} : 0);
                }
                m_hasPalette = true;
                break;
            default:
                break;
            }
            place += length;
        }
    }

    void ReadOldPalette(std::span<const uint8_t> piece, bool isDark)
    {
        size_t index = 0;
        size_t place = 2;
        for (int packets = piece.size() >= 2 && !m_hasPalette ? AV_RL16(piece.data()) : 0; packets > 0; --packets)
        {
            if (place + 2 > piece.size())
            {
                return;
            }
            index += piece[place];
            int count = piece[place + 1] == 0 ? 256 : piece[place + 1];
            for (place += 2; count > 0 && place + 3 <= piece.size(); --count, ++index, place += 3)
            {
                const auto channel = [&](size_t i) {
                    const int value = piece[place + i];
                    return static_cast<uint8_t>(isDark ? std::min(value * 255 / 63, 255) : value); // up to 63
                };
                if (index < m_palette.size())
                {
                    m_palette[index] = {channel(0), channel(1), channel(2), 255};
                }
            }
        }
    }

    // The part of a layer that is not empty
    void Draw(std::span<const uint8_t> piece)
    {
        constexpr size_t kBegin = 20;
        constexpr int kRaw = 0;
        constexpr int kPacked = 2;
        if (piece.size() < kBegin || AV_RL16(&piece[0]) >= m_layers.size())
        {
            return;
        }
        const Layer& layer = m_layers[AV_RL16(&piece[0])];
        const int kind = AV_RL16(&piece[7]);
        if (!layer.isVisible || (kind != kRaw && kind != kPacked))
        {
            return;
        }
        const int left = static_cast<int16_t>(AV_RL16(&piece[2]));
        const int top = static_cast<int16_t>(AV_RL16(&piece[4]));
        const float opacity = layer.opacity * static_cast<float>(piece[6]) / 255;
        const int width = AV_RL16(&piece[16]);
        const int height = AV_RL16(&piece[18]);
        Require(width <= kLongestSide && height <= kLongestSide);
        std::vector<uint8_t> data(size_t{1} * width * height * m_bytes);
        const std::span<const uint8_t> content = piece.subspan(kBegin);
        if (kind == kRaw)
        {
            std::copy_n(content.begin(), std::min(content.size(), data.size()), data.begin());
        }
        else
        {
            uLongf size = static_cast<uLongf>(data.size());
            const int result = uncompress(data.data(), &size, content.data(), static_cast<uLong>(content.size()));
            Require(result == Z_OK || result == Z_BUF_ERROR);
        }

        // The modes of GIMP that do the same as those of Aseprite: normal, multiply, screen, overlay, darken, lighten,
        // dodge, burn, hard light, soft light, difference, exclusion, hue, saturation, colour, brightness, addition,
        // subtract and divide
        constexpr std::array<int, 19> kModes = {28, 30, 31, 23, 35, 36, 42, 43, 44, 45,
                                                32, 52, 37, 38, 39, 40, 33, 34, 41};
        const int mode = layer.mode < static_cast<int>(kModes.size()) ? kModes[layer.mode] : kModes[0];
        constexpr int kScreen = 2; // Colours are mixed as they are in the file.
        const BlendRule rule = BlendRule::Create(mode, kScreen, kScreen, 1);
        std::vector<BlendPixel> row(static_cast<size_t>(m_width));
        for (int y = std::max(top, 0); y < std::min(top + height, m_height); ++y)
        {
            for (int x = 0; x < m_width; ++x)
            {
                const bool isThere = x >= left && x < left + width;
                row[x] = isThere ? PixelAt(&data[m_bytes * (size_t{1} * (y - top) * width + x - left)], opacity)
                                 : BlendPixel();
            }
            Blend(std::span(m_pixels).subspan(size_t{1} * y * m_width, static_cast<size_t>(m_width)), row, rule);
        }
    }

    BlendPixel PixelAt(const uint8_t* data, float opacity) const noexcept
    {
        const auto make = [&](int red, int green, int blue, int alpha) {
            return BlendPixel{static_cast<float>(red) / 255, static_cast<float>(green) / 255,
                              static_cast<float>(blue) / 255, opacity * static_cast<float>(alpha) / 255};
        };
        if (m_bytes == 4)
        {
            return make(data[0], data[1], data[2], data[3]);
        }
        if (m_bytes == 2)
        {
            return make(data[0], data[0], data[0], data[1]);
        }
        const auto& [red, green, blue, alpha] = m_palette[data[0]];
        return make(red, green, blue, data[0] == m_hole ? 0 : alpha);
    }

    const int m_width;
    const int m_height;
    const size_t m_bytes; // of a pixel
    uint8_t m_hole = 0;   // the colour that is none
    bool m_hasPalette = false;
    std::array<std::array<uint8_t, 4>, 256> m_palette{};
    std::vector<Layer> m_layers;
    std::vector<BlendPixel> m_pixels;
};

} // namespace

bool IsSprite(std::span<const uint8_t> beginning) noexcept
{
    constexpr int kFile = 0xa5e0;
    constexpr int kFrame = 0xf1fa;
    return beginning.size() >= kHeader + kFrameHeader && AV_RL16(&beginning[4]) == kFile &&
           AV_RL16(&beginning[kHeader + 4]) == kFrame;
}

std::unique_ptr<PictureReader> OpenSprite(std::span<const uint8_t> file)
{
    Require(IsSprite(file));
    return std::make_unique<SpriteReader>(file);
}

} // namespace lc
