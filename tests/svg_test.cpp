// Drawings: how large they become, and what happens when somebody means us no good.

#include "pch.h"

#include "common/guids.h"
#include "image/open_picture.h"
#include "image/thumbnail_provider.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <shlwapi.h>

#include <chrono>

#include <zlib.h>

namespace lctest
{
namespace
{

wil::com_ptr<IStream> ToStream(std::string_view data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    return stream;
}

std::unique_ptr<lc::PictureReader> Open(std::string_view text)
{
    auto input = lc::InputStream::Create(ToStream(text).get());
    const lc::PictureFormat* format = lc::FindPictureFormat(*input);
    THROW_HR_IF_NULL(E_UNEXPECTED, format);
    THROW_HR_IF(E_UNEXPECTED, format->codec != AV_CODEC_ID_SVG);
    return lc::OpenPicture(*format, std::move(input));
}

// Blue, green, red and alpha at a place, which is given in parts of the size.
uint32_t PixelAt(const lc::Picture& picture, double x, double y)
{
    const auto column = static_cast<size_t>(x * picture.width);
    const auto row = static_cast<size_t>(y * picture.height);
    uint32_t pixel = 0;
    memcpy(&pixel, &picture.pixels[4 * (row * picture.width + column)], sizeof(pixel));
    return pixel;
}

constexpr uint32_t kNothing = 0;
constexpr uint32_t kRed = 0xffff0000;
constexpr uint32_t kBlack = 0xff000000;
constexpr uint32_t kWhite = 0xffffffff;

// A red rectangle on the left, half of a blue one on the right, and nothing between them.
constexpr std::string_view kIcon = R"(<?xml version="1.0" encoding="utf-8"?>
<!-- A comment -->
<svg xmlns="http://www.w3.org/2000/svg" width="24" height="16" viewBox="0 0 24 16">
  <rect x="0" y="0" width="8" height="16" fill="#f00"/>
  <g opacity="0.5"><rect x="16" y="0" width="8" height="16" style="fill:blue"/></g>
</svg>)";

TEST(SvgPicture, IsLargeEnoughToBeSeen)
{
    const auto reader = Open(kIcon);
    EXPECT_EQ(reader->Width(), 1024);
    EXPECT_EQ(reader->Height(), 683);
    EXPECT_TRUE(reader->HasAlpha());
    const lc::Picture picture = reader->Decode();
    ASSERT_EQ(picture.width, 1024);
    ASSERT_EQ(picture.height, 683);
    EXPECT_EQ(PixelAt(picture, 0.2, 0.5), kRed);
    EXPECT_EQ(PixelAt(picture, 0.5, 0.5), kNothing);
    EXPECT_EQ(PixelAt(picture, 0.8, 0.5) & 0xffffff, 0x0000ffu);
    EXPECT_NEAR(static_cast<int>(PixelAt(picture, 0.8, 0.5) >> 24), 128, 1);

    const lc::Picture thumbnail = reader->Decode(96);
    EXPECT_EQ(thumbnail.width, 96);
    EXPECT_EQ(thumbnail.height, 64);
    EXPECT_EQ(PixelAt(thumbnail, 0.2, 0.5), kRed);
}

TEST(SvgPicture, MayBeCompressed)
{
    std::string compressed(1000, '\0');
    z_stream stream{};
    ASSERT_EQ(deflateInit2(&stream, 9, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY), Z_OK);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(kIcon.data()));
    stream.avail_in = static_cast<uInt>(kIcon.size());
    stream.next_out = reinterpret_cast<Bytef*>(compressed.data());
    stream.avail_out = static_cast<uInt>(compressed.size());
    ASSERT_EQ(deflate(&stream, Z_FINISH), Z_STREAM_END);
    compressed.resize(stream.total_out);
    deflateEnd(&stream);
    EXPECT_EQ(Open(compressed)->Decode().pixels, Open(kIcon)->Decode().pixels);
    EXPECT_THROW(Open(std::string_view(compressed).substr(0, 100)), wil::ResultException);
}

// As Adobe Illustrator writes them
TEST(SvgPicture, UnderstandsAbbreviations)
{
    constexpr std::string_view kText = R"(<?xml version="1.0"?>
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd" [
  <!ENTITY ns "http://www.w3.org/2000/svg">
  <!ENTITY st0 'fill:#F00;'>
  <!ENTITY st1 "fill:none;">
]>
<svg xmlns="&ns;" width="10" height="10"><title>&lt;&st0;&amp;</title>
<rect width="5" height="10" style="&st0;"/><rect x="5" width="5" height="10" style="&st1;"/></svg>)";
    const lc::Picture picture = Open(kText)->Decode();
    EXPECT_EQ(PixelAt(picture, 0.2, 0.5), kRed);
    EXPECT_EQ(PixelAt(picture, 0.8, 0.5), kNothing);
}

TEST(SvgPicture, HasText)
{
    const lc::Picture picture =
        Open(R"(<svg width="100" height="20"><text x="5" y="15" font-family="Nobody has this">Hello</text></svg>)")
            ->Decode();
    size_t dark = 0;
    for (size_t i = 3; i < picture.pixels.size(); i += 4)
    {
        dark += picture.pixels[i] > 200;
    }
    EXPECT_GT(dark, picture.pixels.size() / 4 / 100);
    EXPECT_LT(dark, picture.pixels.size() / 4 / 5);
}

// A drawing can contain pictures. If it only says where they are, that may be on another computer, which would hear of
// everybody who looks at the folder.
TEST(SvgPicture, OpensNoOtherFiles)
{
    const std::string path = MediaPath("picture.png").string();
    const auto draw = [](const std::string& address) {
        const std::string text =
            "<svg width=\"10\" height=\"10\"><image width=\"10\" height=\"10\" href=\"" + address + "\"/></svg>";
        return PixelAt(Open(text)->Decode(), 0.5, 0.5);
    };
    EXPECT_EQ(draw(path), kNothing);
    // One black pixel
    EXPECT_EQ(draw("data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptVAAAACklEQVR4nGNgAAAAAgABSK+"
                   "kcQAAAABJRU5ErkJggg=="),
              kBlack);
}

// Every group contains the one before several times. That is a small file, but nobody could ever finish drawing it.
TEST(SvgPicture, GivesUpWhenItIsTooMuch)
{
    std::string bomb = "<svg width=\"10\" height=\"10\"><g id=\"a0\"><rect width=\"1\" height=\"1\"/></g>";
    for (int i = 1; i < 30; ++i)
    {
        const std::string before = "<use href=\"#a" + std::to_string(i - 1) + "\"/>";
        bomb += "<g id=\"a" + std::to_string(i) + "\">" + before + before + before + before + "</g>";
    }
    bomb += "</svg>";
    const auto start = std::chrono::steady_clock::now();
    EXPECT_ANY_THROW(Open(bomb)->Decode());
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(20));

    const auto nest = [](int depth) {
        std::string text = "<svg width=\"10\" height=\"10\">";
        for (int i = 0; i < depth; ++i)
        {
            text += "<g>";
        }
        for (int i = 0; i < depth; ++i)
        {
            text += "</g>";
        }
        return text + "</svg>";
    };
    EXPECT_NO_THROW(Open(nest(100))->Decode());
    EXPECT_THROW(Open(nest(1000)), wil::ResultException);
    EXPECT_THROW(Open(nest(1'000'000)), wil::ResultException);

    // A text of 200 KB that would become one of 10 GB
    std::string repeated = "<!DOCTYPE svg [<!ENTITY a \"" + std::string(100'000, ' ') + "\">]><svg>";
    for (int i = 0; i < 100'000; ++i)
    {
        repeated += "&a;";
    }
    EXPECT_THROW(Open(repeated + "</svg>"), wil::ResultException);
}

// Curves and dashes are divided into pieces. With numbers that make no sense, there would be no end to that.
TEST(SvgPicture, DoesNotFollowLinesForEver)
{
    const auto draw = [](std::string_view content) {
        const auto start = std::chrono::steady_clock::now();
        const std::string text = "<svg width=\"10\" height=\"10\">" + std::string(content) + "</svg>";
        const lc::Picture picture = Open(text)->Decode();
        EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(10)) << content;
        return PixelAt(picture, 0.5, 0.5);
    };
    EXPECT_EQ(draw(R"(<rect x="-1e9" y="-1e9" width="2e9" height="2e9" fill="red"/>)"), kRed);
    EXPECT_EQ(draw(R"(<path d="M-1e30 5H1e30" stroke="red" stroke-width="4"/>)"), kRed);
    EXPECT_EQ(draw(R"(<path d="M0 5H10" stroke="red" stroke-width="4" stroke-dasharray="1e-9"/>)"), kRed);
    EXPECT_EQ(draw(R"(<path d="M0 5H10" stroke="red" stroke-width="4" stroke-dasharray="4 2"/>)"), kNothing);
    draw(R"(<path d="M0 0C1e38 1e38-1e38 0 10 10" stroke="red" stroke-dasharray="1"/>)");
    draw(R"-(<path d="M0 0C1e38 1e38-1e38 0 10 10" transform="scale(1e30)"/>)-");
    draw(R"(<circle r="1e38" stroke="red" stroke-width="1e38" stroke-miterlimit="1e38"/>)");
    draw(R"(<text x="1e30" font-size="1e30" stroke="red">Hello</text>)");
    draw(R"(<g opacity=".5"><rect x="1e30" width="10" height="10"/></g>)");
}

// Most drawings are black, and nobody would see them in the dark design of Windows.
TEST(SvgPicture, HasABackgroundInExplorer)
{
    const auto thumbnail = [](const char* color) {
        const std::string text =
            std::string("<svg width=\"10\" height=\"10\"><rect width=\"5\" height=\"10\" fill=\"") + color +
            "\"/></svg>";
        return lc::CreateThumbnail(ToStream(text).get(), L"drawing.svg", 256);
    };
    const lc::Picture black = thumbnail("black");
    EXPECT_FALSE(black.hasAlpha);
    EXPECT_EQ(PixelAt(black, 0.2, 0.5), kBlack);
    EXPECT_EQ(PixelAt(black, 0.8, 0.5), kWhite);
    const lc::Picture white = thumbnail("white");
    EXPECT_FALSE(white.hasAlpha);
    EXPECT_EQ(PixelAt(white, 0.2, 0.5), kWhite);
    EXPECT_NE(PixelAt(white, 0.8, 0.5), kWhite);
    const lc::Picture red = thumbnail("red");
    EXPECT_TRUE(red.hasAlpha);
    EXPECT_EQ(PixelAt(red, 0.8, 0.5), kNothing);
}

TEST(SvgPicture, IsNotEveryText)
{
    EXPECT_THROW(Open("<?xml version=\"1.0\"?><html></html>"), wil::ResultException);
    EXPECT_THROW(Open("<svg width=\"10\""), wil::ResultException);
    EXPECT_THROW(Open("<svg/>"), wil::ResultException) << "it has no size";
}

} // namespace
} // namespace lctest
