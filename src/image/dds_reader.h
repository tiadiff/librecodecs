#pragma once

// Shows the textures of games (DDS). They are stored the way graphics cards want them, often compressed in blocks of 16
// pixels, and in several sizes. Windows only opens the oldest three of these kinds.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lc
{

// How the pixels are stored.
struct DdsFormat
{
    enum class Kind : uint8_t
    {
        Unknown,
        Blocks, // 1 to 7 are the kinds of BC
        Bits,   // every channel has some of the bits of a number
        Palette,
        Words,       // 16 bits for each channel
        Halves,      // floating-point numbers with 16 bits
        Floats,      // and with 32
        SmallFloats, // three of them in 32 bits
        SharedExponent,
    };

    Kind kind = Kind::Unknown;
    int block = 0;    // which kind of BC
    int bits = 0;     // of a pixel
    int channels = 4; // that are there. One alone is grey.
    bool isSigned = false;
    std::array<uint32_t, 4> masks{}; // of red, green, blue and opacity
    bool isPremultiplied = false;    // the colours are stored multiplied by the opacity

    bool IsLight() const noexcept;
    bool HasOpacity() const noexcept;
};

class DdsReader final : public PictureReader
{
public:
    // Throws when the file is no texture, or one of a kind that nobody uses for pictures.
    explicit DdsReader(std::unique_ptr<InputStream> input);

    int Width() const noexcept override { return m_isCube ? 4 * m_width : m_width; }
    int Height() const noexcept override { return m_isCube ? 3 * m_height : m_height; }
    bool HasAlpha() const noexcept override { return m_hasAlpha; }
    Picture Decode(int maxSize = 0) override;

private:
    int64_t SizeOf(int level) const noexcept;
    std::vector<uint8_t> ReadSurface(int face, int level) const;
    void Unpack(const std::vector<uint8_t>& data, const SIZE& size, AVFrame& target, const POINT& place) const;
    FramePtr DecodeLevel(int level) const;
    void FindOpacity();

    std::unique_ptr<InputStream> m_input;
    DdsFormat m_format;
    std::vector<uint8_t> m_palette; // red, green, blue and opacity
    int64_t m_begin = 0;            // of the pixels
    int m_width = 0;
    int m_height = 0;
    int m_depth = 1;       // of a texture with several layers, of which the first one is shown
    int m_levels = 1;      // in how many sizes it is there
    bool m_isCube = false; // six pictures of everything around somebody, which are shown like an unfolded box
    bool m_hasAlpha = false;
};

} // namespace lc
