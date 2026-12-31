// What programs make for printing and sending, and documents that are shown by the picture or the words beside them.

#include "pch.h"

#include "image/previews.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

#include <format>

namespace lctest
{
namespace
{

using namespace std::string_literals;

// --- Printed into a file --------------------------------------------------------------------------------------------

std::string MakeRectangle(int left, int top, int right, int bottom, const std::string& color)
{
    return std::format(R"(<Path Data="M {0},{1} L {2},{1} {2},{3} {0},{3} Z" Fill="{4}"/>)", left, top, right, bottom,
                       color);
}

// Its pages are 400 wide and 200 high, in units of which an inch has 96.
constexpr float kWidth = 400;

std::string MakePrinted(const std::vector<std::string>& pages, const std::vector<ArchivedFile>& more = {})
{
    const std::string space = R"( xmlns="http://schemas.microsoft.com/xps/2005/06")";
    const auto makeType = [](const std::string& extension, const std::string& kind) {
        return std::format(R"(<Default Extension="{}" ContentType="application/vnd.{}+xml"/>)", extension, kind);
    };
    std::string list;
    std::vector<ArchivedFile> files;
    int number = 0;
    for (const std::string& page : pages)
    {
        const std::string name = std::format("Pages/{}.fpage", ++number);
        list += R"(<PageContent Source="/)" + name + R"("/>)";
        files.push_back(
            {name, "<FixedPage" + space + R"( Width="400" Height="200" xml:lang="en">)" + page + "</FixedPage>"});
    }
    files.insert(
        files.begin(),
        {{"[Content_Types].xml", R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">)" +
                                     makeType("rels", "openxmlformats-package.relationships") +
                                     makeType("fdseq", "ms-package.xps-fixeddocumentsequence") +
                                     makeType("fdoc", "ms-package.xps-fixeddocument") +
                                     makeType("fpage", "ms-package.xps-fixedpage") +
                                     R"(<Default Extension="png" ContentType="image/png"/><Default Extension="xml" )"
                                     R"(ContentType="text/xml"/></Types>)"},
         {"_rels/.rels",
          R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship )"
          R"(Id="r1" Type="http://schemas.microsoft.com/xps/2005/06/fixedrepresentation" )"
          R"(Target="/Sequence.fdseq"/></Relationships>)"},
         {"Sequence.fdseq", "<FixedDocumentSequence" + space +
                                R"(><DocumentReference Source="/Document.fdoc"/></FixedDocumentSequence>)"},
         {"Document.fdoc", "<FixedDocument" + space + ">" + list + "</FixedDocument>"}});
    files.insert(files.end(), more.begin(), more.end());
    return MakeArchive(files);
}

TEST(PrintedFile, TheFirstPageIsSeen)
{
    const Page page(
        MakePrinted({MakeRectangle(0, 0, 100, 200, "#ff0000") + MakeRectangle(300, 50, 400, 150, "#ff0000ff"),
                     MakeRectangle(0, 0, 400, 200, "#00ff00")}),
        kWidth);
    EXPECT_NEAR(page.Height(), 200, 0.5f);
    EXPECT_EQ(page.At(50, 100), kRed);
    EXPECT_EQ(page.At(99, 199), kRed);
    EXPECT_EQ(page.At(200, 100), kWhite) << "The paper is white.";
    EXPECT_EQ(page.At(350, 100), kBlue);
    EXPECT_EQ(page.At(350, 30), kWhite);
}

TEST(PrintedFile, SmallOnesAreSharpAsWell)
{
    const std::string file = MakePrinted({MakeRectangle(0, 0, 200, 200, "#80ff0000")});
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
    ASSERT_TRUE(reader);
    EXPECT_FALSE(reader->HasAlpha());
    const lc::Picture picture = reader->Decode(64);
    ASSERT_EQ(picture.width, 64);
    ASSERT_EQ(picture.height, 32);
    const auto colorAt = [&](size_t x) {
        const uint8_t* const pixel = &picture.pixels[4 * (16 * 64 + x)];
        return std::array{int{pixel[0]}, int{pixel[1]}, int{pixel[2]}, int{pixel[3]}};
    };
    EXPECT_NEAR(colorAt(16)[0], 127, 2) << "half of the paper";
    EXPECT_NEAR(colorAt(16)[2], 255, 1);
    EXPECT_EQ(colorAt(48), (std::array{255, 255, 255, 255}));
}

std::string MakeSheet(const std::string& picture)
{
    return R"(<Page><Resources><GraphicResource role="2d streaming graphics" href="a.w2d"/><ImageResource )"
           R"(role="thumbnail" href=")" +
           picture + R"("/></Resources></Page>)";
}

// Autodesk stores models like this, and a page that only says so.
TEST(PrintedFile, ModelsHaveAPicture)
{
    const std::string folder = "dwf/sections/com.autodesk.dwf.eModel_1/";
    const std::string remark = MakeRectangle(0, 0, 400, 200, "#ff0000");
    const Page model(MakePrinted({remark}, {{folder + "descriptor.xml", MakeSheet("/" + folder + "one.png")},
                                            {folder + "one.png", MakePng(kGreen)}}),
                     1);
    EXPECT_EQ(model.At(0.5f, 0.5f), kGreen);
    const std::string plot = "dwf/sections/com.autodesk.dwf.ePlot_1/";
    const Page sheet(MakePrinted({remark}, {{plot + "descriptor.xml", MakeSheet("/" + plot + "one.png")},
                                            {plot + "one.png", MakePng(kGreen)}}),
                     kWidth);
    EXPECT_EQ(sheet.At(200, 100), kRed);
}

TEST(PrintedFile, OlderSheetsHaveAPictureAsWell)
{
    // The archive has its version in front, and names as Windows writes them. The places count from the beginning.
    const std::string version = "(DWF V06.00)";
    const std::string sheet = "com.autodesk.dwf.ePlot_1\\";
    std::string archive =
        MakeArchive({{"manifest.xml", "<Manifest/>"},
                     {"com.autodesk.dwf.ePlotGlobal\\descriptor.xml", "<Global><Resources/></Global>"},
                     {sheet + "descriptor.xml", MakeSheet(sheet + "one.png")},
                     {sheet + "one.png", MakePng(kBlue)}});
    const auto moveNumber = [&](size_t place) {
        uint32_t number = 0;
        memcpy(&number, &archive[place], sizeof(number));
        archive.replace(place, sizeof(number), Bytes(static_cast<uint32_t>(number + version.size())));
    };
    for (size_t place = archive.find("PK\1\2"); place != archive.npos; place = archive.find("PK\1\2", place + 1))
    {
        moveNumber(place + 42);
    }
    moveNumber(archive.find("PK\5\6") + 16);
    EXPECT_EQ(Page(version + archive, 1).At(0.5f, 0.5f), kBlue);
}

// --- Hancom Office --------------------------------------------------------------------------------------------------

// Those of a real page are larger than this one.
std::string MakeLargePng(uint32_t color)
{
    return MakePng(color) + std::string(2000, '\0');
}

std::string Wide(const std::wstring& text)
{
    return {reinterpret_cast<const char*>(text.data()), 2 * text.size()};
}

constexpr float kA4 = 595.3f;
constexpr uint32_t kBlack = 0;

TEST(PrintedFile, HancomStoresAPicture)
{
    const std::string words = "Hello\r\nWorld";
    const Page old(
        MakeStorage(
            {{"FileHeader", "HWP Document File"}, {"PrvText", Wide(L"Hello")}, {"PrvImage", MakeLargePng(kRed)}}),
        1);
    EXPECT_EQ(old.At(0.5f, 0.5f), kRed);
    const Page recent(MakeArchive({{"mimetype", "application/hwp+zip"},
                                   {"Preview/PrvText.txt", words},
                                   {"Preview/PrvImage.png", MakeLargePng(kGreen)}}),
                      1);
    EXPECT_EQ(recent.At(0.5f, 0.5f), kGreen);
}

TEST(PrintedFile, WithoutAPictureThereAreWords)
{
    const auto expectWords = [](const std::string& file) {
        const Page page(file, kA4);
        EXPECT_NEAR(page.Height(), 841.9f, 1.0f);
        EXPECT_TRUE(page.Has(kBlack, 60, 60, 120, 85)) << "the first line";
        EXPECT_FALSE(page.Has(kBlack, 300, 60, 500, 110));
        EXPECT_FALSE(page.Has(kBlack, 60, 130, 500, 300));
    };
    expectWords(MakeStorage({{"PrvText", Wide(L"HHHHHH\r\nHHHHHH")}}));
    expectWords(MakeStorage({{"PrvText", Wide(L"HHHHHH")}, {"PrvImage", MakePng(kRed)}}));
    expectWords(MakeArchive({{"Preview/PrvText.txt", "HHHHHH\r\nHHHHHH"}}));
    // With neither of both, there is nothing to see.
    const auto open = [](const std::string& file) { Page(file, 1); };
    EXPECT_THROW(open(MakeStorage({{"PrvText", Wide(L" \r\n")}})), wil::ResultException);
    EXPECT_THROW(open(MakeArchive({{"Preview/PrvText.txt", " "}})), wil::ResultException);
}

} // namespace
} // namespace lctest
