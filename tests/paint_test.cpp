// Brushes, patterns, colours and textures. The tests write small ones, in the way of every program.

#include "pch.h"

#include "image/previews.h"
#include "support/made_files.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

constexpr uint32_t kRed = 0xff0000;
constexpr uint32_t kGreen = 0x00ff00;
constexpr uint32_t kBlue = 0x0000ff;
constexpr uint32_t kWhite = 0xffffff;
constexpr uint32_t kBlack = 0;

lc::Picture Show(const std::string& file, const wchar_t* name = nullptr)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), name);
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode();
}

// Rounded to colours that are easy to write. The shares are those of its width and height.
uint32_t ColorAt(const lc::Picture& picture, float across, float down)
{
    const auto x = static_cast<size_t>(across * static_cast<float>(picture.width));
    const auto y = static_cast<size_t>(down * static_cast<float>(picture.height));
    const uint8_t* const pixel = &picture.pixels[4 * (y * static_cast<size_t>(picture.width) + x)];
    const auto round = [&](size_t channel) { return static_cast<uint32_t>((pixel[channel] + 8) / 17 * 17); };
    return round(2) << 16 | round(1) << 8 | round(0);
}

// Numbers whose largest part comes first
template <typename Number>
std::string Large(Number number)
{
    std::string text = Bytes(number);
    std::ranges::reverse(text);
    return text;
}

std::string WithLength(const std::string& content)
{
    return Large(static_cast<uint32_t>(content.size())) + content;
}

// --- Brushes --------------------------------------------------------------------------------------------------------

// The tip of a brush with four pixels, of which only the first one has ink
std::string MakeTip(bool isPacked)
{
    const std::string place = Large(5) + Large(7) + Large(7) + Large(9);
    const std::string pixels = isPacked ? "\0\3\0\2"s + "\1\xff\0"s + "\xff\0"s : "\xff\0\0\0"s;
    return place + Large(uint16_t{8}) + (isPacked ? "\1"s : "\0"s) + pixels;
}

void ExpectTip(const std::string& file, const wchar_t* name = nullptr)
{
    const lc::Picture picture = Show(file, name);
    EXPECT_EQ(ColorAt(picture, 0.2f, 0.2f), kBlack);
    EXPECT_EQ(ColorAt(picture, 0.8f, 0.2f), kWhite);
    EXPECT_EQ(ColorAt(picture, 0.2f, 0.8f), kWhite);
}

TEST(Brush, OfPhotoshopHasATip)
{
    for (const bool isPacked : {false, true})
    {
        for (const uint16_t kind : {uint16_t{1}, uint16_t{2}})
        {
            const std::string brush = "\4name"s + std::string(kind == 1 ? 10 : 264, '\0') + MakeTip(isPacked);
            const std::string all = WithLength(brush) + std::string((4 - brush.size() % 4) % 4, '\0');
            ExpectTip(Large(uint16_t{6}) + Large(kind) + "8BIMsamp" + WithLength(all));
        }
    }
    const std::string old = std::string(6, '\0') + Large(3u) + "\0a\0b\0\0"s + std::string(9, '\0') + MakeTip(false);
    ExpectTip(Large(uint16_t{2}) + Large(uint16_t{1}) + Large(uint16_t{2}) + WithLength(old), L"old.abr");
}

TEST(Brush, CanBeACircle)
{
    const std::string circle =
        std::string(6, '\0') + Large(uint16_t{200}) + std::string(4, '\0') + Large(uint16_t{100});
    const lc::Picture picture =
        Show(Large(uint16_t{1}) + Large(uint16_t{1}) + Large(uint16_t{1}) + WithLength(circle), L"round.abr");
    EXPECT_EQ(ColorAt(picture, 0.5f, 0.5f), kBlack);
    EXPECT_EQ(ColorAt(picture, 0.5f, 0.2f), kBlack);
    EXPECT_EQ(ColorAt(picture, 0.5f, 0.05f), kWhite);
}

std::string MakeGimp(uint32_t width, uint32_t depth, const std::string& mark, const std::string& pixels)
{
    const std::string name = mark + (mark == "GIMP" ? Large(10u) : ""s) + "name\0"s;
    return Large(static_cast<uint32_t>(20 + name.size())) + Large(mark == "GIMP" ? 2u : 1u) + Large(width) + Large(1u) +
           Large(depth) + name + pixels;
}

TEST(Brush, OfGimpHasPictures)
{
    const std::string ink = MakeGimp(2, 1, "GIMP", "\xff\0"s);
    const lc::Picture brush = Show(ink);
    EXPECT_EQ(brush.width, 2);
    EXPECT_EQ(ColorAt(brush, 0.2f, 0), kBlack);
    EXPECT_EQ(ColorAt(brush, 0.8f, 0), kWhite);
    EXPECT_EQ(ColorAt(Show(MakeGimp(2, 4, "GIMP", "\xff\0\0\xff\0\0\xff\xff"s)), 0.8f, 0), kBlue);
    EXPECT_EQ(ColorAt(Show(MakeGimp(2, 3, "GPAT", "\xff\0\0\0\xff\0"s)), 0.8f, 0), kGreen);
    const std::string red = MakeGimp(1, 3, "GIMP", "\xff\0\0"s);
    const std::string blue = MakeGimp(1, 3, "GIMP", "\0\0\xff"s);
    const lc::Picture pipe = Show("two of them\n2 ncells:2 step:100\n" + red + blue);
    EXPECT_EQ(ColorAt(pipe, 0.245f, 0.5f), kRed);
    EXPECT_EQ(ColorAt(pipe, 0.755f, 0.5f), kBlue);
}

TEST(Brush, OfProcreateIsInAnArchive)
{
    const lc::Picture set = Show(MakeArchive({{"brushset.plist", "list"},
                                              {"one/QuickLook/Thumbnail.png", MakePng(kRed)},
                                              {"two/QuickLook/Thumbnail.png", MakePng(kGreen)}}));
    EXPECT_EQ(ColorAt(set, 0.245f, 0.5f), kRed);
    EXPECT_EQ(ColorAt(set, 0.755f, 0.5f), kGreen);
    const lc::Picture one = Show(MakeArchive({{"Brush.archive", "list"},
                                              {"Reset/QuickLook/Thumbnail.png", MakePng(kRed)},
                                              {"QuickLook/Thumbnail.png", MakePng(kGreen)}}));
    EXPECT_EQ(ColorAt(one, 0.5f, 0.5f), kGreen);
}

TEST(Pattern, OfPhotoshopHasColors)
{
    const auto makeChannel = [](const std::string& pixels) {
        return Large(1u) + WithLength(Large(8u) + std::string(16, '\0') + Large(uint16_t{8}) + "\0"s + pixels);
    };
    const std::string pixels = Large(0) + Large(0) + Large(1) + Large(2) + Large(3u) + makeChannel("\xff\0"s) +
                               makeChannel("\0\0"s) + makeChannel("\0\xff"s);
    const std::string pattern = Large(1u) + Large(3u) + Large(uint16_t{1}) + Large(uint16_t{2}) + Large(1u) + "\0\0"s +
                                "\2id" + Large(3u) + WithLength(pixels);
    const lc::Picture picture = Show("8BPT" + Large(uint16_t{1}) + Large(1u) + pattern);
    EXPECT_EQ(ColorAt(picture, 0.2f, 0), kRed);
    EXPECT_EQ(ColorAt(picture, 0.8f, 0), kBlue);
}

// --- Colours --------------------------------------------------------------------------------------------------------

TEST(Colors, AreBesideEachOther)
{
    const auto makeColor = [](const std::string& model, const std::vector<float>& numbers) {
        std::string content = Large(uint16_t{1}) + "\0\0"s + model;
        for (const float number : numbers)
        {
            content += Large(number);
        }
        return Large(uint16_t{1}) + WithLength(content + "\0\2"s);
    };
    // What is in a group can be a part of it.
    const std::string group = Large(uint16_t{0xc001}) + WithLength(Large(uint16_t{1}) + "\0\0"s);
    const std::string adobe = "ASEF\0\1\0\0"s + Large(5u) + group + makeColor("RGB ", {1, 0, 0}) +
                              makeColor("CMYK", {1, 0, 1, 0}) + makeColor("LAB ", {1, 0, 0}) + makeColor("Gray", {0});
    const std::string gimp = "GIMP Palette\nName: four\n#\n255 0 0 red\n  0 255   0\tgreen\n255 255 255\n0 0 0\n";
    const std::string photoshop = Large(uint16_t{1}) + Large(uint16_t{4}) + "\0\0\xff\xff\0\0\0\0\0\0"s +
                                  "\0\1\x55\x55\xff\xff\xff\xff\0\0"s + "\0\2\xff\xff\xff\xff\xff\xff\xff\xff"s +
                                  "\0\x08\x27\x10\0\0\0\0\0\0"s;
    std::string table = "\xff\0\0"s + "\0\xff\0"s + "\xff\xff\xff"s;
    table.resize(768);
    for (const auto& [file, name] : std::vector<std::pair<std::string, const wchar_t*>>{
             {adobe, nullptr}, {gimp, nullptr}, {photoshop, L"four.aco"}, {table + "\0\4\0\0"s, L"four.act"}})
    {
        const lc::Picture picture = Show(file, name);
        EXPECT_EQ(ColorAt(picture, 0.2f, 0.2f), kRed) << file.substr(0, 4);
        EXPECT_EQ(ColorAt(picture, 0.8f, 0.2f), kGreen) << file.substr(0, 4);
        EXPECT_EQ(ColorAt(picture, 0.2f, 0.8f), kWhite) << file.substr(0, 4);
        EXPECT_EQ(ColorAt(picture, 0.8f, 0.8f), kBlack) << file.substr(0, 4);
    }
    const std::string swatches = R"([{"name": "one", "swatches": [{"hue": 0, "saturation": 1, "brightness": 1}, null,)"
                                 R"({"hue": 0.6666667, "saturation": 1, "brightness": 1}]}])";
    const lc::Picture procreate = Show(MakeArchive({{"Swatches.json", swatches}}));
    EXPECT_EQ(ColorAt(procreate, 0.2f, 0.5f), kRed);
    EXPECT_EQ(ColorAt(procreate, 0.8f, 0.5f), kBlue);
}

// --- Textures -------------------------------------------------------------------------------------------------------

// A block of 16 pixels with one colour, written like the bits of 5, 6 and 5 for red, green and blue
std::string MakeBlock(uint16_t color)
{
    return Bytes(color) + Bytes(color) + std::string(4, '\0');
}

TEST(GameTexture, OfValveIsAtTheEnd)
{
    const auto makeTexture = [](uint32_t format, uint16_t frames, const std::string& pixels) {
        std::string head = "VTF\0"s + Bytes(7u) + Bytes(2u) + Bytes(80u) + Bytes(uint16_t{4}) + Bytes(uint16_t{4});
        head += Bytes(0u) + Bytes(frames);
        head.resize(52);
        head += Bytes(format);
        head.resize(63);
        head += Bytes(uint16_t{1});
        head.resize(80);
        return head + pixels;
    };
    const std::string smaller = MakeBlock(0x001f);
    EXPECT_EQ(ColorAt(Show(makeTexture(13, 1, smaller + MakeBlock(0xf800))), 0.5f, 0.5f), kRed);
    EXPECT_EQ(ColorAt(Show(makeTexture(13, 2, smaller + MakeBlock(0xf800) + smaller)), 0.5f, 0.5f), kRed)
        << "The first picture of a film is shown.";
    std::string pixels;
    for (int i = 0; i < 16; ++i)
    {
        pixels += "\0\xff\0\xff"s;
    }
    EXPECT_EQ(ColorAt(Show(makeTexture(12, 1, pixels)), 0.5f, 0.5f), kGreen);
}

TEST(GameTexture, OfBlizzardCanHaveAPalette)
{
    const auto makeTexture = [](const std::string& kind, const std::string& palette, const std::string& pixels) {
        std::string head = "BLP2" + Bytes(1u) + kind + Bytes(4u) + Bytes(4u);
        std::string places = Bytes(static_cast<uint32_t>(148 + palette.size()));
        places.resize(64);
        std::string lengths = Bytes(static_cast<uint32_t>(pixels.size()));
        lengths.resize(64);
        return head + places + lengths + palette + pixels;
    };
    std::string palette(1024, '\0');
    palette.replace(4, 4, "\xff\0\0\0"s);
    const std::string numbers(16, '\1');
    EXPECT_EQ(ColorAt(Show(makeTexture("\1\0\0\0"s, palette, numbers)), 0.5f, 0.5f), kBlue);
    const lc::Picture sheer = Show(makeTexture("\1\1\0\0"s, palette, numbers + "\x01\0"s));
    EXPECT_EQ(sheer.pixels[3], 255);
    EXPECT_EQ(sheer.pixels[7], 0);
    EXPECT_EQ(ColorAt(Show(makeTexture("\2\0\0\0"s, palette, MakeBlock(0x07e0))), 0.5f, 0.5f), kGreen);
}

TEST(GameTexture, OfBohemiaCanBePacked)
{
    const std::string about = "GGATCGVA" + Bytes(4u) + "\1\2\3\4";
    const auto makeTexture = [&](uint16_t width, const std::string& pixels) {
        return "\x01\xff"s + about + "\0\0"s + Bytes(width) + Bytes(uint16_t{4}) +
               Bytes(static_cast<uint32_t>(pixels.size())).substr(0, 3) + pixels;
    };
    EXPECT_EQ(ColorAt(Show(makeTexture(4, MakeBlock(0xf800))), 0.5f, 0.5f), kRed);
    // Eight bytes as they are, and the end
    const std::string packed = static_cast<char>(17 + 8) + MakeBlock(0xf800) + "\x11\0\0"s;
    EXPECT_EQ(ColorAt(Show(makeTexture(0x8004, packed)), 0.5f, 0.5f), kRed);
}

TEST(Brush, FilesMayBeDamaged)
{
    const std::string adobe = Large(uint16_t{6}) + Large(uint16_t{1}) + "8BIMsamp" +
                              WithLength(WithLength("\4name"s + std::string(10, '\0') + MakeTip(true) + "\0\0"s));
    const std::string swatch = "ASEF\0\1\0\0"s + Large(1u) + Large(uint16_t{1}) +
                               WithLength(Large(uint16_t{1}) + "\0\0RGB "s + std::string(12, '\0') + "\0\2"s);
    for (const std::string& file : {adobe, MakeGimp(2, 1, "GIMP", "\xff\0"s), swatch})
    {
        for (size_t i = 0; i < file.size(); ++i)
        {
            for (const char letter : {'\0', '\x7f', '\xff'})
            {
                std::string damaged = file;
                damaged[i] = letter;
                for (const std::string& each : {damaged, file.substr(0, i)})
                {
                    try
                    {
                        Show(each);
                    }
                    catch (const wil::ResultException&) // It only has to end.
                    {
                    }
                }
            }
        }
    }
}

} // namespace
} // namespace lctest
