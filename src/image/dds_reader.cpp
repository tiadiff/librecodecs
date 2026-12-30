#include "pch.h"

#include "image/dds_reader.h"
#include "image/half.h"
#include "image/light.h"

#include <bit>
#include <cmath>

#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#define BCDEC_BC4BC5_PRECISE
#include <bcdec.h>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>

namespace lc
{
namespace
{

using Kind = DdsFormat::Kind;

constexpr int64_t kHeader = 128;
constexpr int64_t kNewHeader = 20; // comes after it

DdsFormat Blocks(int kind, bool isSigned = false)
{
    const int channels = kind == 4 ? 1 : kind == 5 ? 2 : kind == 6 ? 3 : 4;
    return {.kind = Kind::Blocks,
            .block = kind,
            .bits = kind == 1 || kind == 4 ? 4 : 8,
            .channels = channels,
            .isSigned = isSigned};
}

DdsFormat Numbers(Kind kind, int channels, bool isSigned = false)
{
    return {
        .kind = kind, .bits = channels * (kind == Kind::Floats ? 32 : 16), .channels = channels, .isSigned = isSigned};
}

DdsFormat Bits(int bits, std::array<uint32_t, 4> masks, int channels = 4, bool isSigned = false)
{
    return {.kind = Kind::Bits, .bits = bits, .channels = channels, .isSigned = isSigned, .masks = masks};
}

// The names of Direct3D 10 and later.
DdsFormat FromNumber(uint32_t number)
{
    switch (number)
    {
    case 1: // and the next three are different ways to understand the same
    case 2:
        return Numbers(Kind::Floats, 4);
    case 6:
        return Numbers(Kind::Floats, 3);
    case 10:
        return Numbers(Kind::Halves, 4);
    case 11:
        return Numbers(Kind::Words, 4);
    case 13:
        return Numbers(Kind::Words, 4, true);
    case 16:
        return Numbers(Kind::Floats, 2);
    case 24:
        return Bits(32, {0x3ff, 0xffc00, 0x3ff00000, 0xc0000000});
    case 26:
        return {.kind = Kind::SmallFloats, .bits = 32, .channels = 3};
    case 27:
    case 28:
    case 29:
        return Bits(32, {0xff, 0xff00, 0xff0000, 0xff000000});
    case 31:
        return Bits(32, {0xff, 0xff00, 0xff0000, 0xff000000}, 4, true);
    case 34:
        return Numbers(Kind::Halves, 2);
    case 35:
        return Numbers(Kind::Words, 2);
    case 37:
        return Numbers(Kind::Words, 2, true);
    case 41:
        return Numbers(Kind::Floats, 1);
    case 49:
        return Bits(16, {0xff, 0xff00, 0, 0}, 2);
    case 51:
        return Bits(16, {0xff, 0xff00, 0, 0}, 2, true);
    case 54:
        return Numbers(Kind::Halves, 1);
    case 56:
        return Numbers(Kind::Words, 1);
    case 58:
        return Numbers(Kind::Words, 1, true);
    case 61:
    case 65: // only the opacity, which is shown like any other number
        return Bits(8, {0xff, 0, 0, 0}, 1);
    case 63:
        return Bits(8, {0xff, 0, 0, 0}, 1, true);
    case 67:
        return {.kind = Kind::SharedExponent, .bits = 32, .channels = 3};
    case 70:
    case 71:
    case 72:
        return Blocks(1);
    case 73:
    case 74:
    case 75:
        return Blocks(2);
    case 76:
    case 77:
    case 78:
        return Blocks(3);
    case 79:
    case 80:
        return Blocks(4);
    case 81:
        return Blocks(4, true);
    case 82:
    case 83:
        return Blocks(5);
    case 84:
        return Blocks(5, true);
    case 85:
        return Bits(16, {0xf800, 0x7e0, 0x1f, 0}, 3);
    case 86:
        return Bits(16, {0x7c00, 0x3e0, 0x1f, 0x8000});
    case 87:
    case 90:
    case 91:
        return Bits(32, {0xff0000, 0xff00, 0xff, 0xff000000});
    case 88:
    case 92:
    case 93:
        return Bits(32, {0xff0000, 0xff00, 0xff, 0}, 3);
    case 94:
    case 95:
        return Blocks(6);
    case 96:
        return Blocks(6, true);
    case 97:
    case 98:
    case 99:
        return Blocks(7);
    case 115:
        return Bits(16, {0xf00, 0xf0, 0xf, 0xf000});
    default:
        return {};
    }
}

// Older files have four letters, or a number of Direct3D 9.
DdsFormat FromLetters(uint32_t letters)
{
    DdsFormat format;
    switch (letters)
    {
    case MKTAG('D', 'X', 'T', '1'):
        return Blocks(1);
    case MKTAG('D', 'X', 'T', '2'):
        format = Blocks(2);
        format.isPremultiplied = true;
        return format;
    case MKTAG('D', 'X', 'T', '3'):
        return Blocks(2);
    case MKTAG('D', 'X', 'T', '4'):
        format = Blocks(3);
        format.isPremultiplied = true;
        return format;
    case MKTAG('D', 'X', 'T', '5'):
        return Blocks(3);
    case MKTAG('A', 'T', 'I', '1'):
    case MKTAG('B', 'C', '4', 'U'):
        return Blocks(4);
    case MKTAG('B', 'C', '4', 'S'):
        return Blocks(4, true);
    case MKTAG('A', 'T', 'I', '2'):
    case MKTAG('B', 'C', '5', 'U'):
        return Blocks(5);
    case MKTAG('B', 'C', '5', 'S'):
        return Blocks(5, true);
    case 36:
        return Numbers(Kind::Words, 4);
    case 110:
        return Numbers(Kind::Words, 4, true);
    case 111:
        return Numbers(Kind::Halves, 1);
    case 112:
        return Numbers(Kind::Halves, 2);
    case 113:
        return Numbers(Kind::Halves, 4);
    case 114:
        return Numbers(Kind::Floats, 1);
    case 115:
        return Numbers(Kind::Floats, 2);
    case 116:
        return Numbers(Kind::Floats, 4);
    default:
        return {};
    }
}

// All others say which bits mean what.
DdsFormat FromMasks(const uint8_t* description)
{
    constexpr uint32_t kHasOpacity = 0x1;
    constexpr uint32_t kOnlyOpacity = 0x2;
    constexpr uint32_t kPalette = 0x20;
    constexpr uint32_t kColors = 0x40;
    constexpr uint32_t kGrey = 0x20000;
    constexpr uint32_t kOffsets = 0x80000; // with a sign
    const uint32_t flags = AV_RL32(description + 4);
    const auto bits = static_cast<int>(AV_RL32(description + 12));
    std::array<uint32_t, 4> masks{};
    for (size_t i = 0; i < masks.size(); ++i)
    {
        masks[i] = AV_RL32(description + 16 + 4 * i);
    }
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32)
    {
        return {};
    }
    if ((flags & kPalette) != 0)
    {
        return {.kind = bits == 8 ? Kind::Palette : Kind::Unknown, .bits = bits};
    }
    if ((flags & kOnlyOpacity) != 0)
    {
        return Bits(bits, {masks[3], 0, 0, 0}, 1);
    }
    masks[3] = (flags & kHasOpacity) != 0 ? masks[3] : 0;
    if ((flags & kGrey) != 0)
    {
        return Bits(bits, {masks[0], masks[0], masks[0], masks[3]});
    }
    const int channels = masks[2] != 0 || masks[3] != 0 ? 4 : masks[1] != 0 ? 2 : 1;
    return (flags & (kColors | kOffsets)) != 0 ? Bits(bits, masks, channels, (flags & kOffsets) != 0) : DdsFormat();
}

// --- Pixels --------------------------------------------------------------------------------------------------------

// Red, green, blue and opacity. Those that are not there are 0, or 1 for the opacity.
using Pixel = std::array<float, 4>;

// One number stands for a shade, and two are what they are.
Pixel Spread(Pixel pixel, int channels) noexcept
{
    if (channels == 1)
    {
        return {pixel[0], pixel[0], pixel[0], 1};
    }
    return {pixel[0], pixel[1], channels > 2 ? pixel[2] : 0.0f, channels > 3 ? pixel[3] : 1.0f};
}

// From 0 to 1, or from -1 to 1 if there is a sign.
float FromBits(uint32_t number, uint32_t mask, bool isSigned) noexcept
{
    if (mask == 0)
    {
        return 0;
    }
    const int shift = std::countr_zero(mask);
    const uint32_t most = mask >> shift;
    const uint32_t value = (number & mask) >> shift;
    if (!isSigned || most <= 3) // so few bits never have one
    {
        return static_cast<float>(value) / static_cast<float>(most);
    }
    const float above = value > most / 2 ? static_cast<float>(most) + 1 : 0.0f;
    return std::max((static_cast<float>(value) - above) / static_cast<float>(most / 2), -1.0f);
}

// Directions, which point to either side, become shades. The opacity has no other side.
Pixel WithoutSigns(Pixel pixel) noexcept
{
    return {pixel[0] / 2 + 0.5f, pixel[1] / 2 + 0.5f, pixel[2] / 2 + 0.5f, std::max(pixel[3], 0.0f)};
}

Pixel ReadPixel(const uint8_t* place, const DdsFormat& format, const std::vector<uint8_t>& palette) noexcept
{
    Pixel pixel{};
    const auto channels = static_cast<size_t>(format.channels);
    switch (format.kind)
    {
    case Kind::Bits:
    {
        uint32_t number = 0;
        for (int i = 0; i < format.bits / 8; ++i)
        {
            number |= uint32_t{place[i]} << (8 * i);
        }
        for (size_t i = 0; i < pixel.size(); ++i)
        {
            pixel[i] = FromBits(number, format.masks[i], format.isSigned);
        }
        pixel[3] = format.masks[3] != 0 ? pixel[3] : 1;
        break;
    }
    case Kind::Palette:
        for (size_t i = 0; i < pixel.size(); ++i)
        {
            pixel[i] = static_cast<float>(palette[size_t{4} * *place + i]) / 255;
        }
        break;
    case Kind::Words:
        for (size_t i = 0; i < channels; ++i)
        {
            pixel[i] = FromBits(AV_RL16(place + 2 * i), 0xffff, format.isSigned);
        }
        break;
    case Kind::Halves:
        for (size_t i = 0; i < channels; ++i)
        {
            pixel[i] = HalfToFloat(AV_RL16(place + 2 * i));
        }
        break;
    case Kind::Floats:
        for (size_t i = 0; i < channels; ++i)
        {
            pixel[i] = av_int2float(AV_RL32(place + 4 * i));
        }
        break;
    case Kind::SmallFloats:
    {
        // Like halves without a sign, and with a shorter fraction
        const uint32_t number = AV_RL32(place);
        pixel[0] = HalfToFloat(static_cast<uint16_t>((number & 0x7ff) << 4));
        pixel[1] = HalfToFloat(static_cast<uint16_t>((number >> 11 & 0x7ff) << 4));
        pixel[2] = HalfToFloat(static_cast<uint16_t>((number >> 22) << 5));
        break;
    }
    case Kind::SharedExponent:
    {
        const uint32_t number = AV_RL32(place);
        for (size_t i = 0; i < 3; ++i)
        {
            pixel[i] = std::ldexp(static_cast<float>(number >> (9 * i) & 0x1ff), static_cast<int>(number >> 27) - 24);
        }
        break;
    }
    default:
        break;
    }
    return Spread(format.isSigned ? WithoutSigns(pixel) : pixel, format.channels);
}

using Block = std::array<Pixel, 16>;

Block ReadBlock(const uint8_t* place, const DdsFormat& format) noexcept
{
    Block block;
    if (format.IsLight())
    {
        std::array<float, 48> numbers{};
        bcdec_bc6h_float(place, numbers.data(), 12, format.isSigned);
        for (size_t i = 0; i < block.size(); ++i)
        {
            block[i] = {numbers[3 * i], numbers[3 * i + 1], numbers[3 * i + 2], 1};
        }
        return block;
    }
    const auto channels = static_cast<size_t>(format.channels);
    const int pitch = 4 * format.channels;
    std::array<uint8_t, 64> numbers{};
    switch (format.block)
    {
    case 1:
        bcdec_bc1(place, numbers.data(), pitch);
        break;
    case 2:
        bcdec_bc2(place, numbers.data(), pitch);
        break;
    case 3:
        bcdec_bc3(place, numbers.data(), pitch);
        break;
    case 4:
        bcdec_bc4(place, numbers.data(), pitch, format.isSigned);
        break;
    case 5:
        bcdec_bc5(place, numbers.data(), pitch, format.isSigned);
        break;
    default:
        bcdec_bc7(place, numbers.data(), pitch);
        break;
    }
    for (size_t i = 0; i < block.size(); ++i)
    {
        Pixel pixel{};
        for (size_t channel = 0; channel < channels; ++channel)
        {
            pixel[channel] = FromBits(numbers[channels * i + channel], 0xff, format.isSigned);
        }
        block[i] = Spread(format.isSigned ? WithoutSigns(pixel) : pixel, format.channels);
    }
    return block;
}

void WritePixel(AVFrame& frame, int x, int y, Pixel pixel, bool isPremultiplied) noexcept
{
    if (frame.format == AV_PIX_FMT_GBRAPF32LE)
    {
        constexpr std::array<size_t, 4> kOrder = {1, 2, 0, 3};
        for (size_t plane = 0; plane < kOrder.size(); ++plane)
        {
            auto* const row = reinterpret_cast<float*>(frame.data[plane] + ptrdiff_t{frame.linesize[plane]} * y);
            row[x] = pixel[kOrder[plane]];
        }
        return;
    }
    uint8_t* const target = frame.data[0] + ptrdiff_t{frame.linesize[0]} * y + 4 * x;
    const float factor = isPremultiplied && pixel[3] > 0 ? 1 / pixel[3] : 1;
    const auto toByte = [](float number) { return static_cast<uint8_t>(std::clamp(number, 0.0f, 1.0f) * 255 + 0.5f); };
    target[0] = toByte(pixel[2] * factor);
    target[1] = toByte(pixel[1] * factor);
    target[2] = toByte(pixel[0] * factor);
    target[3] = toByte(pixel[3]);
}

} // namespace

bool DdsFormat::IsLight() const noexcept
{
    return kind == Kind::Halves || kind == Kind::Floats || kind == Kind::SmallFloats || kind == Kind::SharedExponent ||
           (kind == Kind::Blocks && block == 6);
}

bool DdsFormat::HasOpacity() const noexcept
{
    const bool isPossible = channels == 4 && kind != Kind::SmallFloats && kind != Kind::SharedExponent;
    return isPossible && (kind != Kind::Bits || masks[3] != 0);
}

DdsReader::DdsReader(std::unique_ptr<InputStream> input) : m_input(std::move(input))
{
    constexpr uint32_t kHasLetters = 0x4;
    constexpr uint32_t kIsCube = 0x200;
    constexpr uint32_t kHasAllSides = 0xfc00;
    constexpr uint32_t kIsNewCube = 0x4;
    constexpr uint32_t kIsOpaque = 3;
    constexpr uint32_t kLongestSide = 1 << 16;
    AVIOContext* const file = m_input->Context();
    std::array<uint8_t, kHeader + kNewHeader> header{};
    avio_seek(file, 0, SEEK_SET);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_read(file, header.data(), static_cast<int>(header.size())) < kHeader);
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, AV_RL32(header.data()) != MKTAG('D', 'D', 'S', ' '));
    const uint8_t* const description = header.data() + 76;
    const uint32_t letters = AV_RL32(description + 8);
    const bool hasLetters = (AV_RL32(description + 4) & kHasLetters) != 0;
    const uint32_t sides = AV_RL32(header.data() + 112);
    m_begin = kHeader;
    bool isOpaque = false;
    if (hasLetters && letters == MKTAG('D', 'X', '1', '0'))
    {
        const uint8_t* const more = header.data() + kHeader;
        m_format = FromNumber(AV_RL32(more));
        m_isCube = (AV_RL32(more + 8) & kIsNewCube) != 0;
        isOpaque = AV_RL32(more + 16) == kIsOpaque;
        m_begin += kNewHeader;
    }
    else
    {
        m_format = hasLetters ? FromLetters(letters) : FromMasks(description);
        m_isCube = (sides & kIsCube) != 0 && (sides & kHasAllSides) == kHasAllSides;
    }
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, m_format.kind == Kind::Unknown);
    const uint32_t height = AV_RL32(header.data() + 12);
    const uint32_t width = AV_RL32(header.data() + 16);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, width == 0 || height == 0 || width > kLongestSide || height > kLongestSide);
    THROW_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, uint64_t{width} * height * (m_isCube ? 12 : 1) > uint64_t{1} << 28);
    m_width = static_cast<int>(width);
    m_height = static_cast<int>(height);
    m_depth = static_cast<int>(std::clamp<uint32_t>(AV_RL32(header.data() + 24), 1, kLongestSide));
    const auto mostLevels = static_cast<uint32_t>(std::bit_width(std::max(width, height)));
    m_levels = static_cast<int>(std::clamp<uint32_t>(AV_RL32(header.data() + 28), 1, mostLevels));
    if (m_format.kind == Kind::Palette)
    {
        m_palette.resize(size_t{4} * 256);
        avio_seek(file, m_begin, SEEK_SET);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_read(file, m_palette.data(), static_cast<int>(m_palette.size())) !=
                                               static_cast<int>(m_palette.size()));
        m_begin += static_cast<int64_t>(m_palette.size());
    }
    // The end may be missing, but a few bytes do not become a picture with millions of pixels.
    const int64_t length = avio_size(file);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length >= 0 && (length - m_begin) * 8 < SizeOf(0));
    if (m_format.HasOpacity() && !isOpaque && !m_isCube)
    {
        FindOpacity();
    }
}

// Many textures use this channel for something else, like how much something shines.
void DdsReader::FindOpacity()
{
    constexpr int kEnough = 32;
    constexpr float kNearlyAll = 0.98f; // some programs lose a bit
    int level = 0;
    while (level + 1 < m_levels && std::max(m_width, m_height) >> (level + 1) >= kEnough)
    {
        ++level;
    }
    const FramePtr frame = DecodeLevel(level);
    float most = 0;
    float least = 1;
    for (int y = 0; y < frame->height; ++y)
    {
        for (int x = 0; x < frame->width; ++x)
        {
            const float opacity =
                m_format.IsLight()
                    ? reinterpret_cast<const float*>(frame->data[3] + ptrdiff_t{frame->linesize[3]} * y)[x]
                    : static_cast<float>(frame->data[0][ptrdiff_t{frame->linesize[0]} * y + 4 * x + 3]) / 255;
            most = std::max(most, opacity);
            least = std::min(least, opacity);
        }
    }
    m_hasAlpha = most > 0 && least < kNearlyAll;
}

// Of one layer.
int64_t DdsReader::SizeOf(int level) const noexcept
{
    const int64_t width = std::max(m_width >> level, 1);
    const int64_t height = std::max(m_height >> level, 1);
    return m_format.kind == Kind::Blocks ? (width + 3) / 4 * ((height + 3) / 4) * 2 * m_format.bits
                                         : (width * m_format.bits + 7) / 8 * height;
}

std::vector<uint8_t> DdsReader::ReadSurface(int face, int level) const
{
    int64_t before = 0;
    int64_t all = 0;
    for (int i = 0; i < m_levels; ++i)
    {
        const int64_t size = SizeOf(i) * std::max(m_depth >> i, 1);
        before += i < level ? size : 0;
        all += size;
    }
    const int64_t size = SizeOf(level);
    THROW_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, size > INT_MAX);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    AVIOContext* const file = m_input->Context();
    if (avio_seek(file, m_begin + face * all + before, SEEK_SET) >= 0)
    {
        avio_read(file, data.data(), static_cast<int>(size)); // the end may be missing
    }
    return data;
}

void DdsReader::Unpack(const std::vector<uint8_t>& data, const SIZE& size, AVFrame& target, const POINT& place) const
{
    if (m_format.kind == Kind::Blocks)
    {
        const int columns = (size.cx + 3) / 4;
        const size_t bytes = size_t{2} * m_format.bits;
        WorkOnRows((size.cy + 3) / 4, [&](int first, int last) noexcept {
            for (int row = first; row < last; ++row)
            {
                for (int column = 0; column < columns; ++column)
                {
                    const Block block = ReadBlock(data.data() + (size_t{1} * columns * row + column) * bytes, m_format);
                    for (int i = 0; i < 16; ++i)
                    {
                        const int x = 4 * column + i % 4;
                        const int y = 4 * row + i / 4;
                        if (x < size.cx && y < size.cy)
                        {
                            WritePixel(target, place.x + x, place.y + y, block[static_cast<size_t>(i)],
                                       m_format.isPremultiplied);
                        }
                    }
                }
            }
        });
        return;
    }
    const size_t stride = (size_t{1} * size.cx * m_format.bits + 7) / 8;
    WorkOnRows(size.cy, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            const uint8_t* const row = data.data() + stride * y;
            for (int x = 0; x < size.cx; ++x)
            {
                const Pixel pixel = ReadPixel(row + ptrdiff_t{m_format.bits / 8} * x, m_format, m_palette);
                WritePixel(target, place.x + x, place.y + y, pixel, m_format.isPremultiplied);
            }
        }
    });
}

FramePtr DdsReader::DecodeLevel(int level) const
{
    // Right, left, above, below, in front and behind, on a cross.
    constexpr std::array<POINT, 6> kPlaces = {{{2, 1}, {0, 1}, {1, 0}, {1, 2}, {1, 1}, {3, 1}}};
    const SIZE size{std::max(m_width >> level, 1), std::max(m_height >> level, 1)};
    FramePtr frame = AllocateFrame();
    frame->format = m_format.IsLight() ? AV_PIX_FMT_GBRAPF32LE : AV_PIX_FMT_BGRA;
    frame->width = m_isCube ? 4 * size.cx : size.cx;
    frame->height = m_isCube ? 3 * size.cy : size.cy;
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    if (!m_isCube)
    {
        Unpack(ReadSurface(0, level), size, *frame, {});
        return frame;
    }
    for (int plane = 0; plane < 4 && frame->data[plane]; ++plane)
    {
        std::fill_n(frame->data[plane], ptrdiff_t{frame->linesize[plane]} * frame->height, uint8_t{0});
    }
    for (int face = 0; face < static_cast<int>(kPlaces.size()); ++face)
    {
        const POINT& place = kPlaces[static_cast<size_t>(face)];
        Unpack(ReadSurface(face, level), size, *frame, {place.x * size.cx, place.y * size.cy});
    }
    return frame;
}

Picture DdsReader::Decode(int maxSize)
{
    int level = 0;
    while (maxSize > 0 && level + 1 < m_levels && std::max(Width(), Height()) >> (level + 1) >= maxSize)
    {
        ++level;
    }
    const FramePtr frame = DecodeLevel(level);
    if (m_format.IsLight())
    {
        frame->format = m_hasAlpha ? AV_PIX_FMT_GBRAPF32LE : AV_PIX_FMT_GBRPF32LE;
        return RenderLight(*frame, {.isPremultiplied = m_format.isPremultiplied, .maxSize = maxSize});
    }
    frame->format = m_hasAlpha ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
    return RenderPicture(*frame, {.maxSize = maxSize, .isStillImage = true});
}

} // namespace lc
