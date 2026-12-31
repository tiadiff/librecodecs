// Files of Adobe Illustrator, which are made here. They are PDF documents, and Windows draws them.

#include "pch.h"

#include "image/open_picture.h"

#include <gtest/gtest.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <format>
#include <thread>

namespace lctest
{
namespace
{

// Every page has its own drawing, in the language of PDF.
std::string MakeDocument(const std::vector<std::string>& drawings, std::string_view program = "Adobe Illustrator 28.0")
{
    std::string text = "%PDF-1.5\n";
    std::vector<size_t> places;
    const auto add = [&](const std::string& content) {
        places.push_back(text.size());
        text += std::format("{} 0 obj\n{}\nendobj\n", places.size(), content);
    };
    const auto addStream = [&](std::string_view description, std::string_view content) {
        add(std::format("<<{}/Length {}>>\nstream\n{}\nendstream", description, content.size(), content));
    };
    std::string pages;
    for (size_t i = 0; i < drawings.size(); ++i)
    {
        pages += std::format("{} 0 R ", 4 + 2 * i);
    }
    add("<</Type/Catalog/Pages 2 0 R/Metadata 3 0 R>>");
    add(std::format("<</Type/Pages/Count {}/Kids[{}]>>", drawings.size(), pages));
    addStream("/Type/Metadata/Subtype/XML", std::format("<xmp:CreatorTool>{}</xmp:CreatorTool>", program));
    for (const std::string& drawing : drawings)
    {
        add(std::format("<</Type/Page/Parent 2 0 R/MediaBox[0 0 300 200]/Resources<<>>/Contents {} 0 R>>",
                        places.size() + 2));
        addStream("", drawing);
    }
    const size_t table = text.size();
    text += std::format("xref\n0 {}\n0000000000 65535 f \n", places.size() + 1);
    for (const size_t place : places)
    {
        text += std::format("{:010} 00000 n \n", place);
    }
    return text + std::format("trailer\n<</Size {}/Root 1 0 R>>\nstartxref\n{}\n%%EOF\n", places.size() + 1, table);
}

std::unique_ptr<lc::PictureReader> Open(std::string_view file, int maxSize = 0)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(file.data()), static_cast<UINT>(file.size())));
    auto input = lc::InputStream::Create(stream.get());
    const lc::PictureFormat* format = lc::FindPictureFormat(*input);
    THROW_HR_IF_NULL(E_UNEXPECTED, format);
    THROW_HR_IF(E_UNEXPECTED, format->kind != lc::PictureKind::Illustrator);
    return lc::OpenPicture(*format, std::move(input), maxSize);
}

// Red, green and blue at a place, which is given in parts of the size.
uint32_t ColorAt(const lc::Picture& picture, double x, double y)
{
    const auto column = static_cast<size_t>(x * picture.width);
    const auto row = static_cast<size_t>(y * picture.height);
    uint32_t pixel = 0;
    memcpy(&pixel, &picture.pixels[4 * (row * picture.width + column)], sizeof(pixel));
    return pixel & 0xffffff;
}

// A red rectangle on the left and a blue one on the right
constexpr char kFlag[] = "1 0 0 rg 0 0 100 200 re f 0 0 1 rg 200 0 100 200 re f";

TEST(IllustratorPicture, IsLargeEnoughToBeSeen)
{
    const auto reader = Open(MakeDocument({kFlag}));
    EXPECT_EQ(reader->Width(), 2048);
    EXPECT_EQ(reader->Height(), 1365);
    const lc::Picture picture = reader->Decode();
    ASSERT_EQ(picture.width, 2048);
    ASSERT_EQ(picture.height, 1365);
    EXPECT_FALSE(picture.hasAlpha);
    EXPECT_EQ(ColorAt(picture, 0.2, 0.5), 0xff0000u);
    EXPECT_EQ(ColorAt(picture, 0.5, 0.5), 0xffffffu); // paper
    EXPECT_EQ(ColorAt(picture, 0.8, 0.5), 0x0000ffu);

    const lc::Picture thumbnail = reader->Decode(96);
    EXPECT_EQ(thumbnail.width, 96);
    EXPECT_EQ(thumbnail.height, 64);
    EXPECT_EQ(ColorAt(thumbnail, 0.2, 0.5), 0xff0000u);
}

TEST(IllustratorPicture, CanBeWhite)
{
    const lc::Picture picture = Open(MakeDocument({"1 1 1 rg 50 50 200 100 re f"}))->Decode();
    EXPECT_EQ(ColorAt(picture, 0.5, 0.5), 0xffffffu);
    EXPECT_EQ(ColorAt(picture, 0.05, 0.5), 0x404040u) << "nobody could see it";

    // The paper of these is there already.
    const lc::Picture whole = Open(MakeDocument({"1 1 1 rg 0 0 300 200 re f"}))->Decode();
    EXPECT_EQ(ColorAt(whole, 0.05, 0.5), 0xffffffu);
}

TEST(IllustratorPicture, MayHaveEmptyPages)
{
    const lc::Picture picture = Open(MakeDocument({"", "", kFlag}))->Decode();
    EXPECT_EQ(ColorAt(picture, 0.2, 0.5), 0xff0000u);
    const lc::Picture empty = Open(MakeDocument({"", ""}))->Decode();
    EXPECT_EQ(ColorAt(empty, 0.2, 0.5), 0xffffffu);
}

TEST(IllustratorPicture, IsNoOrdinaryDocument)
{
    try
    {
        Open(MakeDocument({kFlag}, "A program for letters"));
        FAIL();
    }
    catch (const wil::ResultException& error)
    {
        EXPECT_EQ(error.GetErrorCode(), WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
    }
}

// Explorer does not have to be a program for documents to show what they look like.
TEST(Document, ShowsItsFirstPageInAThumbnail)
{
    const std::string file = MakeDocument({kFlag, "0 1 0 rg 0 0 300 200 re f"}, "A program for letters");
    const lc::Picture page = Open(file, 96)->Decode(96);
    EXPECT_EQ(page.width, 96);
    EXPECT_EQ(page.height, 64);
    EXPECT_EQ(ColorAt(page, 0.2, 0.5), 0xff0000u);
    EXPECT_EQ(ColorAt(page, 0.5, 0.5), 0xffffffu);
    EXPECT_EQ(ColorAt(page, 0.8, 0.5), 0x0000ffu);

    // Documents always have white paper, even when somebody has left the first page empty.
    const lc::Picture empty = Open(MakeDocument({"", kFlag}, "A program for letters"), 96)->Decode(96);
    EXPECT_EQ(ColorAt(empty, 0.2, 0.5), 0xffffffu);
}

// For a thumbnail, Windows draws a page only once. It has to look as if somebody had opened the picture first.
TEST(IllustratorPicture, HasOneThumbnail)
{
    const std::vector<std::string> documents[] = {{kFlag}, {"1 1 1 rg 50 50 200 100 re f"}, {"", "", kFlag}, {"", ""}};
    for (const std::vector<std::string>& pages : documents)
    {
        const std::string file = MakeDocument(pages);
        for (const int size : {32, 96, 256, 1024})
        {
            const lc::Picture direct = Open(file, size)->Decode(size);
            const lc::Picture later = Open(file)->Decode(size);
            EXPECT_EQ(direct.width, later.width) << size;
            EXPECT_EQ(direct.height, later.height) << size;
            EXPECT_EQ(direct.pixels, later.pixels) << size;
            EXPECT_EQ(Open(file, size)->Decode(64).pixels, Open(file)->Decode(64).pixels) << "asked for something else";
        }
    }
}

// Windows does a part of the work on other threads, and must not need this one for it.
TEST(IllustratorPicture, OpensOnThreadsWithWindows)
{
    uint32_t color = 0;
    std::thread([&] {
        const auto apartment = wil::CoInitializeEx(COINIT_APARTMENTTHREADED);
        color = ColorAt(Open(MakeDocument({kFlag}))->Decode(256), 0.2, 0.5);
    }).join();
    EXPECT_EQ(color, 0xff0000u);
}

TEST(IllustratorPicture, SurvivesDamage)
{
    const std::string whole = MakeDocument({kFlag, kFlag});
    std::vector<std::string> variants;
    for (size_t length = 0; length < whole.size(); length += whole.size() / 20)
    {
        variants.push_back(whole.substr(0, length));
    }
    for (size_t place = 0; place < whole.size(); place += whole.size() / 60)
    {
        variants.push_back(whole);
        variants.back()[place] ^= 0x15;
    }
    for (const std::string& variant : variants)
    {
        try
        {
            Open(variant)->Decode(64);
        }
        catch (const wil::ResultException&)
        {
            // It must not crash or wait forever.
        }
    }
}

} // namespace
} // namespace lctest
