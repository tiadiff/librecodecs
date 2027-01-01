// Files for graphics cards with very few pixels, which are made here.

#include "pch.h"

#include "image/dds_reader.h"
#include "image/picture_formats.h"

#include <gtest/gtest.h>
#include <shlwapi.h>
#include <wincodec.h>

namespace lctest
{
namespace
{

using Bytes = std::vector<uint8_t>;

struct Header
{
    UINT width = 1;
    UINT height = 1;
    UINT depth = 0;
    UINT levels = 1;
    UINT flags = 0x4; // four letters follow
    std::string letters = std::string(4, '\0');
    UINT bits = 0;
    std::array<UINT, 4> masks{};
    UINT sides = 0;
};

void Append(Bytes& data, UINT number)
{
    const auto* const bytes = reinterpret_cast<const uint8_t*>(&number);
    data.insert(data.end(), bytes, bytes + sizeof(number));
}

Bytes MakeTexture(const Header& header, const Bytes& pixels)
{
    Bytes data = {'D', 'D', 'S', ' '};
    for (const UINT number : {124u, 0x1007u, header.height, header.width, 0u, header.depth, header.levels})
    {
        Append(data, number);
    }
    data.resize(data.size() + 44);
    Append(data, 32);
    Append(data, header.flags);
    data.insert(data.end(), header.letters.begin(), header.letters.end());
    Append(data, header.bits);
    for (const UINT mask : header.masks)
    {
        Append(data, mask);
    }
    Append(data, 0x1000);
    Append(data, header.sides);
    data.resize(128);
    data.insert(data.end(), pixels.begin(), pixels.end());
    return data;
}

// With the numbers of Direct3D 10 and later.
Bytes MakeNewTexture(UINT format, const Bytes& pixels, Header header = {}, UINT more = 0)
{
    header.letters = "DX10";
    Bytes content;
    for (const UINT number : {format, 3u, more, 1u, 0u})
    {
        Append(content, number);
    }
    content.insert(content.end(), pixels.begin(), pixels.end());
    return MakeTexture(header, content);
}

lc::Picture Show(const Bytes& data, int maxSize = 0)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    return lc::DdsReader(lc::InputStream::Create(stream.get())).Decode(maxSize);
}

using Color = std::array<int, 3>; // red, green and blue

Color ColorAt(const lc::Picture& picture, int x, int y)
{
    const auto place = size_t{4} * (size_t{1} * y * picture.width + x);
    return {picture.pixels[place + 2], picture.pixels[place + 1], picture.pixels[place]};
}

constexpr Color kOrange = {255, 128, 0};
constexpr Color kLight = {255, 188, 0}; // the same as light, half of which looks brighter
constexpr Color kGrey = {128, 128, 128};
constexpr Color kWhite = {255, 255, 255};

TEST(Texture, MayHaveAnyFormat)
{
    struct
    {
        UINT format;
        Bytes pixel;
        Color color;
    } const kCases[] = {
        {2, {0, 0, 0x80, 0x3f, 0, 0, 0, 0x3f, 0, 0, 0, 0, 0, 0, 0x80, 0x3f}, kLight}, // floating-point numbers
        {6, {0, 0, 0x80, 0x3f, 0, 0, 0, 0x3f, 0, 0, 0, 0}, kLight},
        {10, {0, 0x3c, 0, 0x38, 0, 0, 0, 0x3c}, kLight},
        {16, {0, 0, 0x80, 0x3f, 0, 0, 0, 0x3f}, kLight},
        {26, {0xc0, 0x03, 0x1c, 0}, kLight},
        {34, {0, 0x3c, 0, 0x38}, kLight},
        {41, {0, 0, 0x80, 0x3f}, kWhite},
        {54, {0, 0x3c}, kWhite},
        {67, {0, 0x01, 0x01, 0x80}, kLight},
        {11, {0xff, 0xff, 0, 0x80, 0, 0, 0xff, 0xff}, kOrange}, // whole ones
        {24, {0xff, 0x03, 0x08, 0xc0}, kOrange},
        {28, {255, 128, 0, 255}, kOrange},
        {35, {0xff, 0xff, 0, 0x80}, kOrange},
        {49, {255, 128}, kOrange},
        {56, {0, 0x80}, kGrey},
        {61, {128}, kGrey},
        {65, {128}, kGrey},
        {85, {0, 0xfc}, {255, 130, 0}},
        {86, {0, 0xfe}, {255, 132, 0}},
        {87, {0, 128, 255, 255}, kOrange},
        {88, {0, 128, 255, 0}, kOrange},
        {115, {0x80, 0xff}, {255, 136, 0}},
        {13, {0xff, 0x7f, 0, 0, 0x01, 0x80, 0xff, 0x7f}, kOrange}, // and with signs
        {31, {0x7f, 0, 0x81, 0x7f}, kOrange},
        {37, {0xff, 0x7f, 0, 0}, kOrange},
        {51, {0x7f, 0}, kOrange},
        {58, {0, 0}, kGrey},
        {63, {0}, kGrey},
        {71, {0, 0xfc, 0, 0, 0, 0, 0, 0}, {255, 130, 0}}, // blocks
        {74, {255, 255, 255, 255, 255, 255, 255, 255, 0, 0xfc, 0, 0, 0, 0, 0, 0}, {255, 130, 0}},
        {77, {255, 0, 0, 0, 0, 0, 0, 0, 0, 0xfc, 0, 0, 0, 0, 0, 0}, {255, 130, 0}},
        {80, {128, 0, 0, 0, 0, 0, 0, 0}, kGrey},
        {81, {0, 0x81, 0, 0, 0, 0, 0, 0}, kGrey},
        {83, {255, 0, 0, 0, 0, 0, 0, 0, 128, 0, 0, 0, 0, 0, 0, 0}, kOrange},
        {84, {0x7f, 0x81, 0, 0, 0, 0, 0, 0, 0, 0x81, 0, 0, 0, 0, 0, 0}, kOrange},
    };
    for (const auto& test : kCases)
    {
        const lc::Picture picture = Show(MakeNewTexture(test.format, test.pixel));
        ASSERT_EQ(picture.width, 1);
        ASSERT_EQ(picture.height, 1);
        const Color color = ColorAt(picture, 0, 0);
        for (size_t i = 0; i < color.size(); ++i)
        {
            EXPECT_NEAR(color[i], test.color[i], 1) << "format " << test.format << ", color " << i;
        }
        EXPECT_FALSE(picture.hasAlpha) << "format " << test.format;
    }
}

TEST(Texture, MayBeOld)
{
    const Bytes color = {0, 0xfc, 0, 0, 0, 0, 0, 0};
    Bytes withOpacity = {255, 255, 255, 255, 255, 255, 255, 255};
    withOpacity.insert(withOpacity.end(), color.begin(), color.end());
    const Bytes grey = {128, 0, 0, 0, 0, 0, 0, 0};
    const Bytes two = {255, 0, 0, 0, 0, 0, 0, 0, 128, 0, 0, 0, 0, 0, 0, 0};
    constexpr Color kShown = {255, 130, 0};
    struct
    {
        std::string letters;
        Bytes pixels;
        Color color;
    } const kCases[] = {
        {"DXT1", color, kShown},
        {"DXT2", withOpacity, kShown},
        {"DXT3", withOpacity, kShown},
        {"ATI1", grey, kGrey},
        {"BC4U", grey, kGrey},
        {"ATI2", two, kOrange},
        {"BC5U", two, kOrange},
        {std::string("\x24\0\0\0", 4), {0xff, 0xff, 0, 0x80, 0, 0, 0xff, 0xff}, kOrange},
        {std::string("\x71\0\0\0", 4), {0, 0x3c, 0, 0x38, 0, 0, 0, 0x3c}, kLight},
    };
    for (const auto& test : kCases)
    {
        const lc::Picture picture = Show(MakeTexture({.letters = test.letters}, test.pixels));
        EXPECT_EQ(ColorAt(picture, 0, 0), test.color) << test.letters;
    }
}

TEST(Texture, SaysWhichBitsMeanWhat)
{
    const auto show = [](UINT flags, UINT bits, std::array<UINT, 4> masks, const Bytes& pixels) {
        const lc::Picture picture = Show(MakeTexture({.flags = flags, .bits = bits, .masks = masks}, pixels));
        return ColorAt(picture, 0, 0);
    };
    EXPECT_EQ(show(0x40, 24, {0xff0000, 0xff00, 0xff}, {0, 128, 255}), kOrange);
    EXPECT_EQ(show(0x40, 32, {0xff, 0xff00, 0xff0000}, {255, 128, 0, 0}), kOrange);
    EXPECT_EQ(show(0x41, 16, {0xf00, 0xf0, 0xf, 0xf000}, {0x80, 0xff}), (Color{255, 136, 0}));
    EXPECT_EQ(show(0x40, 8, {0xe0, 0x1c, 0x03}, {0xf0}), (Color{255, 146, 0}));
    EXPECT_EQ(show(0x20000, 8, {0xff}, {128}), kGrey);
    EXPECT_EQ(show(0x20001, 16, {0xff, 0, 0, 0xff00}, {128, 255}), kGrey);
    EXPECT_EQ(show(0x2, 8, {0, 0, 0, 0xff}, {128}), kGrey);
    EXPECT_EQ(show(0x80000, 16, {0xff, 0xff00}, {0x7f, 0}), kOrange);

    Bytes palette(size_t{4} * 256 + 1);
    palette.back() = 7;
    const Bytes orange = {255, 128, 0, 255};
    std::ranges::copy(orange, palette.begin() + 4 * 7);
    EXPECT_EQ(show(0x20, 8, {}, palette), kOrange);
}

// Six pictures of what is on the right, on the left, above, below, in front and behind.
TEST(Texture, UnfoldsCubes)
{
    Bytes pixels;
    for (uint8_t side = 10; side <= 60; side += 10)
    {
        pixels.insert(pixels.end(), {side, side, side, 0});
    }
    const Header old{.flags = 0x41, .bits = 32, .masks = {0xff0000, 0xff00, 0xff, 0xff000000}, .sides = 0xfe00};
    for (const Bytes& data : {MakeTexture(old, pixels), MakeNewTexture(87, pixels, {}, 4)})
    {
        const lc::Picture picture = Show(data);
        ASSERT_EQ(picture.width, 4);
        ASSERT_EQ(picture.height, 3);
        std::vector<int> shades;
        for (int i = 0; i < 12; ++i)
        {
            shades.push_back(ColorAt(picture, i % 4, i / 4)[0]);
        }
        EXPECT_EQ(shades, (std::vector{0, 30, 0, 0, 20, 50, 10, 60, 0, 40, 0, 0}));
        EXPECT_FALSE(picture.hasAlpha);
    }
}

// A large texture is there in smaller sizes as well, and one with several layers has all of them in every size.
TEST(Texture, TakesASmallOneForThumbnails)
{
    for (const UINT depth : {0u, 4u})
    {
        Bytes pixels;
        for (UINT size = 64, layers = std::max(depth, 1u), shade = 200; size > 0; size /= 2, shade -= 20)
        {
            pixels.insert(pixels.end(), size_t{1} * size * size * layers, static_cast<uint8_t>(shade));
            layers = std::max(layers / 2, 1u);
        }
        const Bytes data = MakeNewTexture(61, pixels, {.width = 64, .height = 64, .depth = depth, .levels = 7});
        EXPECT_EQ(ColorAt(Show(data), 63, 63)[0], 200);
        const lc::Picture thumbnail = Show(data, 16);
        EXPECT_EQ(thumbnail.width, 16);
        EXPECT_EQ(ColorAt(thumbnail, 15, 15)[0], 160);
    }
}

TEST(Texture, IsTransparentIfItHasToBe)
{
    const auto show = [](uint8_t first, uint8_t second, UINT format = 28) {
        const Bytes pixels = {200, 200, 200, first, 200, 200, 200, second};
        return Show(MakeNewTexture(format, pixels, {.width = 2}));
    };
    EXPECT_TRUE(show(255, 0).hasAlpha);
    EXPECT_FALSE(show(255, 254).hasAlpha); // some programs lose a bit
    EXPECT_FALSE(show(0, 0).hasAlpha);     // nobody makes such a picture on purpose

    // The colours may be stored as they look on black.
    const Bytes pixels = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f, 0xe7, 0x39, 0, 0, 0, 0, 0, 0};
    const lc::Picture premultiplied = Show(MakeTexture({.width = 4, .height = 4, .letters = "DXT2"}, pixels));
    EXPECT_TRUE(premultiplied.hasAlpha);
    EXPECT_EQ(ColorAt(premultiplied, 0, 0)[0], 58);
    EXPECT_NEAR(ColorAt(premultiplied, 3, 3)[0], 58 * 15 / 7, 1);
}

TEST(Texture, IsShownWhenItsEndIsMissing)
{
    Bytes data = MakeNewTexture(61, Bytes(16, 200), {.width = 4, .height = 4});
    data.resize(data.size() - 8);
    const lc::Picture picture = Show(data);
    EXPECT_EQ(ColorAt(picture, 3, 1)[0], 200);
    EXPECT_EQ(ColorAt(picture, 0, 2)[0], 0);
    EXPECT_THROW(Show(MakeNewTexture(61, Bytes(16), {.width = 16384, .height = 16384})), wil::ResultException)
        << "there is hardly anything of it";
}

// Windows opens some textures itself, and its decoder fails when it is not the first one that is asked.
TEST(Texture, StaysWithWindowsIfThatKnowsIt)
{
    std::vector<lc::FilePattern> patterns;
    for (const lc::ImagingClass& type : lc::ImagingClasses())
    {
        for (const lc::PictureFormat& format : type.formats)
        {
            const auto& asked = format.unknownToWindows.empty() ? format.patterns : format.unknownToWindows;
            patterns.insert(patterns.end(), asked.begin(), asked.end());
        }
    }
    const auto isOurs = [&](const Bytes& data) {
        return std::ranges::any_of(patterns, [&](const auto& pattern) { return lc::Matches(pattern, data); });
    };
    for (UINT format = 1; format < 132; ++format)
    {
        const bool isKnown = format >= 70 && format <= 78;
        EXPECT_EQ(isOurs(MakeNewTexture(format, Bytes(16))), !isKnown) << format;
        EXPECT_TRUE(isOurs(MakeNewTexture(format, Bytes(16), {}, 4))) << format << " as a cube";
    }
    for (const char* letters : {"DXT1", "DXT2", "DXT3", "DXT4", "DXT5"})
    {
        EXPECT_FALSE(isOurs(MakeTexture({.letters = letters}, Bytes(16)))) << letters;
        EXPECT_TRUE(isOurs(MakeTexture({.letters = letters, .sides = 0xfe00}, Bytes(16)))) << letters << " as a cube";
    }
    for (const char* letters : {"ATI1", "ATI2", "BC4U", "BC4S", "BC5U", "BC5S"})
    {
        EXPECT_TRUE(isOurs(MakeTexture({.letters = letters}, Bytes(16)))) << letters;
    }
    for (const char number : {'\x24', '\x6e', '\x6f', '\x70', '\x71', '\x72', '\x73', '\x74'})
    {
        EXPECT_TRUE(isOurs(MakeTexture({.letters = {number, 0, 0, 0}}, Bytes(16)))) << int{number};
    }
    EXPECT_TRUE(isOurs(MakeTexture({.flags = 0x41, .bits = 32}, Bytes(16))));
}

TEST(Texture, IsRefusedIfNobodyKnowsIt)
{
    EXPECT_THROW(Show(MakeNewTexture(1000, Bytes(16))), wil::ResultException);
    EXPECT_THROW(Show(MakeTexture({.letters = "ABCD"}, Bytes(16))), wil::ResultException);
    EXPECT_THROW(Show(MakeTexture({.flags = 0x40, .bits = 7}, Bytes(16))), wil::ResultException);
    EXPECT_THROW(Show(MakeTexture({.width = 0, .letters = "DXT1"}, Bytes(16))), wil::ResultException);
    EXPECT_THROW(Show(MakeTexture({.width = 60000, .height = 60000, .letters = "DXT1"}, {})), wil::ResultException);
}

} // namespace
} // namespace lctest
