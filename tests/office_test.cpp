// Documents, tables and presentations. The tests write small ones, in which everything has a colour, so that a pixel
// tells whether it is at the right place. All lengths are points.

#include "pch.h"

#include "common/xml.h"
#include "office/number_format.h"
#include "office/page.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

#include <format>

namespace lctest
{
namespace
{

using namespace std::string_literals;

std::string MakeRelations(const std::vector<std::pair<std::string, std::string>>& relations)
{
    std::string text = "<Relationships>";
    int number = 0;
    for (const auto& [type, file] : relations)
    {
        text += std::format(R"(<Relationship Id="r{}" Type="http://schemas/{}" Target="{}"/>)", ++number, type, file);
    }
    return text + "</Relationships>";
}

// --- Word -----------------------------------------------------------------------------------------------------------

struct Document
{
    std::string body;
    std::string styles;
    std::vector<std::pair<std::string, std::string>> relations; // r1 and r2 are the styles and the lists
    std::vector<ArchivedFile> files;
    std::string setup;
    std::string numbering;
};

// A page with 200 by 200 points, and 20 points around the text
std::string Write(const Document& document)
{
    std::vector<std::pair<std::string, std::string>> relations = {{"styles", "styles.xml"},
                                                                  {"numbering", "numbering.xml"}};
    relations.insert(relations.end(), document.relations.begin(), document.relations.end());
    std::vector<ArchivedFile> files = {
        {"_rels/.rels", MakeRelations({{"officeDocument", "word/document.xml"}})},
        {"word/document.xml",
         "<w:document><w:body>" + document.body + "<w:sectPr>" + document.setup +
             R"(<w:pgSz w:w="4000" w:h="4000"/><w:pgMar w:left="400" w:right="400" w:top="400" w:bottom="400" )"
             R"(w:header="100" w:footer="100"/></w:sectPr></w:body></w:document>)"},
        {"word/styles.xml", "<w:styles>" + document.styles + "</w:styles>"},
        {"word/numbering.xml", "<w:numbering>" + document.numbering + "</w:numbering>"},
        {"word/_rels/document.xml.rels", MakeRelations(relations)}};
    files.insert(files.end(), document.files.begin(), document.files.end());
    return MakeArchive(files);
}

Page Show(const Document& document)
{
    return Page(Write(document), 200);
}

// Every line is 10 points high.
constexpr const char* kLine = R"(<w:spacing w:line="200" w:lineRule="exact"/>)";

std::string MakeParagraph(const std::string& properties, const std::string& runs)
{
    return "<w:p><w:pPr>"s + kLine + properties + "</w:pPr>" + runs + "</w:p>";
}

std::string MakeRun(const std::string& text, const std::string& color)
{
    return R"(<w:r><w:rPr><w:sz w:val="10"/><w:shd w:val="clear" w:fill=")" + color +
           R"("/></w:rPr><w:t xml:space="preserve">)" + text + "</w:t></w:r>";
}

std::string Paper(const std::string& color)
{
    return R"(<w:shd w:val="clear" w:fill=")" + color + R"("/>)";
}

TEST(Office, ParagraphsHaveTheirPlace)
{
    const Page page = Show({
        .body = MakeParagraph(Paper("FF0000") + R"(<w:ind w:left="600" w:right="800"/>)", "") +
                MakeParagraph(R"(<w:pStyle w:val="two"/>)", "") + MakeParagraph(Paper("0000FF"), ""),
        .styles =
            R"(<w:docDefaults><w:pPrDefault><w:pPr><w:spacing w:after="100"/></w:pPr></w:pPrDefault></w:docDefaults>)"
            R"(<w:style w:type="paragraph" w:styleId="one"><w:pPr><w:spacing w:before="200"/>)" +
            Paper("FF0000") +
            R"(</w:pPr></w:style><w:style w:type="paragraph" w:styleId="two"><w:basedOn w:val="one"/><w:pPr>)" +
            Paper("00FF00") + "</w:pPr></w:style>",
    });
    EXPECT_EQ(page.At(100, 25), kRed);
    EXPECT_EQ(page.At(45, 25), kWhite) << "It begins 30 points farther to the right.";
    EXPECT_EQ(page.At(145, 25), kWhite);
    // 5 points after the first one, and 10 before the second one, whose colour comes from the last style
    EXPECT_EQ(page.At(100, 35), kWhite);
    EXPECT_EQ(page.At(100, 43), kWhite);
    EXPECT_EQ(page.At(100, 50), kGreen);
    EXPECT_EQ(page.At(100, 65), kBlue);
}

TEST(Office, LettersGoWhereTheyShould)
{
    const auto show = [](const std::string& properties, const std::string& text, const std::string& more = "") {
        return Show({.body = MakeParagraph(properties, MakeRun(text, "FFFF00")) + more});
    };
    const std::string word = "word";
    EXPECT_EQ(show("", word).At(21, 25), kYellow);
    EXPECT_EQ(show("", word).At(100, 25), kWhite);
    EXPECT_EQ(show(R"(<w:jc w:val="center"/>)", word).At(100, 25), kYellow);
    EXPECT_EQ(show(R"(<w:jc w:val="right"/>)", word).At(179, 25), kYellow);
    EXPECT_EQ(show(R"(<w:bidi/>)", word).At(179, 25), kYellow);
    EXPECT_EQ(show(R"(<w:ind w:left="1600" w:hanging="400"/>)", word).At(81, 25), kYellow);
    // The other lines are not as wide, until each of them fills its place.
    std::string sentence;
    for (int i = 0; i < 40; ++i)
    {
        sentence += "letters ";
    }
    const Page both = show(R"(<w:jc w:val="both"/>)", sentence);
    for (const float y : {25.0f, 35.0f, 45.0f})
    {
        EXPECT_EQ(both.At(179.5f, y), kYellow) << y;
    }
    // A tab ends where the letters behind it have to end.
    const std::string tab = "<w:r><w:tab/></w:r>";
    const Page tabs = Show({.body = MakeParagraph(R"(<w:tabs><w:tab w:val="right" w:pos="2000"/></w:tabs>)",
                                                  MakeRun("a", "FF0000") + tab + MakeRun("letters", "FFFF00"))});
    EXPECT_EQ(tabs.At(119, 25), kYellow);
    EXPECT_EQ(tabs.At(122, 25), kWhite);
    EXPECT_EQ(tabs.At(60, 25), kWhite);
}

TEST(Office, SomeLettersAreNotSeen)
{
    const std::string hidden = R"(<w:r><w:rPr><w:vanish/><w:shd w:fill="FF0000"/></w:rPr><w:t>hidden</w:t></w:r>)";
    const std::string deleted = "<w:del>" + MakeRun("deleted", "FF0000") + "</w:del>";
    const std::string field =
        R"(<w:r><w:fldChar w:fldCharType="begin"/></w:r><w:r><w:instrText> DATE </w:instrText></w:r>)" +
        MakeRun("how it was calculated", "FF0000") + R"(<w:r><w:fldChar w:fldCharType="separate"/></w:r>)" +
        MakeRun("result", "00FF00") + R"(<w:r><w:fldChar w:fldCharType="end"/></w:r>)";
    const Page page = Show({.body = MakeParagraph("", hidden + deleted + field + MakeRun("letters", "FFFF00"))});
    EXPECT_FALSE(page.Has(kRed, 0, 0, 200, 200));
    EXPECT_TRUE(page.Has(kGreen, 20, 20, 180, 30));
    EXPECT_TRUE(page.Has(kYellow, 20, 20, 180, 30));
}

TEST(Office, ListsHaveNumbers)
{
    const auto makeItem = [](const char* level) {
        return MakeParagraph(std::format(R"(<w:numPr><w:ilvl w:val="{}"/><w:numId w:val="1"/></w:numPr>)", level),
                             MakeRun("item", "FFFF00"));
    };
    const std::string level =
        R"(<w:lvl w:ilvl="{0}"><w:start w:val="1"/><w:numFmt w:val="decimal"/><w:lvlText w:val="%1"/><w:pPr>)"
        R"(<w:ind w:left="{1}" w:hanging="400"/></w:pPr><w:rPr><w:sz w:val="10"/><w:shd w:fill="FF0000"/>)"
        R"(</w:rPr></w:lvl>)";
    const Page page = Show({
        .body = makeItem("0") + makeItem("1"),
        .numbering = R"(<w:abstractNum w:abstractNumId="7">)" + std::vformat(level, std::make_format_args("0", "400")) +
                     std::vformat(level, std::make_format_args("1", "1200")) +
                     R"(</w:abstractNum><w:num w:numId="1"><w:abstractNumId w:val="7"/></w:num>)",
    });
    EXPECT_EQ(page.At(20.5f, 25), kRed) << "the number";
    EXPECT_EQ(page.At(41, 25), kYellow) << "and what is behind it";
    EXPECT_EQ(page.At(60.5f, 35), kRed);
    EXPECT_EQ(page.At(81, 35), kYellow);
}

TEST(Office, TablesHaveCells)
{
    const auto makeCell = [](const std::string& properties) {
        return "<w:tc><w:tcPr>" + properties + "</w:tcPr>" + MakeParagraph("", "") + "</w:tc>";
    };
    const std::string row = R"(<w:tr><w:trPr><w:trHeight w:val="400"/></w:trPr>)";
    const std::string table =
        R"(<w:tbl><w:tblPr><w:tblStyle w:val="bands"/><w:tblLook w:val="0020"/></w:tblPr><w:tblGrid>)"
        R"(<w:gridCol w:w="800"/>)"
        R"(<w:gridCol w:w="600"/><w:gridCol w:w="800"/></w:tblGrid>)" +
        row + makeCell(R"(<w:gridSpan w:val="2"/>)") + makeCell(Paper("FF0000")) + "</w:tr>" + row +
        makeCell(R"(<w:vMerge w:val="restart"/>)" + Paper("0000FF")) + makeCell("") + makeCell("") + "</w:tr>" + row +
        makeCell("<w:vMerge/>") + makeCell("") + makeCell("") + "</w:tr></w:tbl>";
    const Page page = Show({
        .body = table,
        .styles = R"(<w:style w:type="table" w:styleId="bands"><w:tblPr><w:tblCellMar><w:left w:w="0"/></w:tblCellMar>)"
                  R"(</w:tblPr>)"
                  R"(<w:tblStylePr w:type="firstRow"><w:tcPr>)" +
                  Paper("00FF00") + R"(</w:tcPr></w:tblStylePr><w:tblStylePr w:type="band2Horz"><w:tcPr>)" +
                  Paper("FFFF00") + "</w:tcPr></w:tblStylePr></w:style>",
    });
    EXPECT_EQ(page.At(30, 30), kGreen);
    EXPECT_EQ(page.At(85, 30), kGreen) << "It covers two columns.";
    EXPECT_EQ(page.At(100, 30), kRed) << "The cell knows better than the style.";
    EXPECT_EQ(page.At(135, 30), kWhite);
    EXPECT_EQ(page.At(30, 50), kBlue);
    EXPECT_EQ(page.At(30, 70), kBlue) << "It goes on in the next row.";
    EXPECT_EQ(page.At(70, 50), kWhite);
    EXPECT_EQ(page.At(70, 70), kYellow);
    EXPECT_EQ(page.At(30, 85), kWhite);
}

std::string MakeDrawing(const std::string& kind, const std::string& place, int width, int height)
{
    constexpr int kUnits = 12'700;
    return std::format(
        R"(<w:r><w:drawing><wp:{0} {1}<wp:extent cx="{2}" cy="{3}"/><a:graphic><a:graphicData><pic:pic><pic:blipFill>)"
        R"(<a:blip r:embed="r3"/></pic:blipFill><pic:spPr/></pic:pic></a:graphicData></a:graphic></wp:{0}>)"
        R"(</w:drawing></w:r>)",
        kind, place, width * kUnits, height * kUnits);
}

TEST(Office, PicturesAreAmongTheLetters)
{
    Document document = {.relations = {{"image", "media/one.png"}}, .files = {{"word/media/one.png", MakePng(kRed)}}};
    document.body = "<w:p>" + MakeDrawing("inline", ">", 40, 30) + "</w:p>" + MakeParagraph(Paper("0000FF"), "");
    const Page inside = Show(document);
    EXPECT_EQ(inside.At(40, 35), kRed);
    EXPECT_EQ(inside.At(65, 35), kWhite);
    EXPECT_EQ(inside.At(100, 55), kBlue) << "The next paragraph is below it.";

    // The letters go around it.
    const std::string place =
        R"(><wp:positionH relativeFrom="page"><wp:align>left</wp:align></wp:positionH><wp:positionV )"
        R"(relativeFrom="paragraph"><wp:posOffset>127000</wp:posOffset></wp:positionV><wp:wrapSquare/>)";
    document.body =
        MakeParagraph("", MakeDrawing("anchor", place, 80, 20) +
                              MakeRun("one two three four five six seven eight nine ten eleven twelve thirteen "
                                      "fourteen fifteen sixteen seventeen eighteen nineteen twenty one two three "
                                      "four five six seven eight nine ten",
                                      "FFFF00"));
    const Page around = Show(document);
    EXPECT_TRUE(around.Has(kYellow, 20, 21, 40, 29)) << "above it";
    EXPECT_EQ(around.At(10, 40), kRed);
    EXPECT_EQ(around.At(70, 40), kRed);
    EXPECT_TRUE(around.Has(kYellow, 80, 31, 100, 49)) << "beside it";
    EXPECT_FALSE(around.Has(kYellow, 20, 31, 79, 49));
    EXPECT_TRUE(around.Has(kYellow, 20, 51, 40, 59)) << "below it";
}

TEST(Office, RecordedDrawingsAreSeen)
{
    // The pictures of Windows are a list of what it has drawn.
    const RECT size = {0, 0, 2000, 1000};
    const wil::unique_hdc recorder(CreateEnhMetaFileW(nullptr, nullptr, &size, nullptr));
    const wil::unique_hbrush brush(CreateSolidBrush(RGB(0, 0, 255)));
    const int width = MulDiv(20, GetDeviceCaps(recorder.get(), HORZRES), GetDeviceCaps(recorder.get(), HORZSIZE));
    const int height = MulDiv(10, GetDeviceCaps(recorder.get(), VERTRES), GetDeviceCaps(recorder.get(), VERTSIZE));
    const RECT half = {0, 0, width / 2, height};
    FillRect(recorder.get(), &half, brush.get());
    HENHMETAFILE drawing = CloseEnhMetaFile(recorder.get());
    std::string file(GetEnhMetaFileBits(drawing, 0, nullptr), '\0');
    GetEnhMetaFileBits(drawing, static_cast<UINT>(file.size()), reinterpret_cast<BYTE*>(file.data()));
    DeleteEnhMetaFile(drawing);
    const std::string old =
        R"(<w:r><w:pict><v:shape style="width:60pt;height:30pt"><v:imagedata r:id="r3"/></v:shape></w:pict></w:r>)";
    const Page page = Show({.body = "<w:p>" + old + "</w:p>",
                            .relations = {{"image", "media/one.emf"}},
                            .files = {{"word/media/one.emf", file}}});
    EXPECT_EQ(page.At(30, 35), kBlue);
    EXPECT_EQ(page.At(70, 35), kWhite) << "Nothing was drawn there.";
}

TEST(Office, ThePageHasEdgesAndColumns)
{
    const std::string part = "<w:hdr>" + MakeParagraph(Paper("FF0000"), "") + "</w:hdr>";
    const std::string lines = [] {
        std::string text;
        for (int i = 0; i < 40; ++i)
        {
            text += MakeParagraph(Paper(i < 16 ? "00FF00" : "0000FF"), "");
        }
        return text;
    }();
    const Page page = Show({
        .body = lines,
        .relations = {{"header", "header.xml"}, {"footer", "header.xml"}},
        .files = {{"word/header.xml", part}},
        .setup = R"(<w:headerReference w:type="default" r:id="r3"/><w:footerReference w:type="default" r:id="r4"/>)"
                 R"(<w:cols w:num="2" w:space="400"/>)",
    });
    EXPECT_EQ(page.At(100, 10), kRed);
    EXPECT_EQ(page.At(100, 190), kRed);
    EXPECT_EQ(page.At(50, 175), kGreen);
    EXPECT_EQ(page.At(100, 100), kWhite) << "between the columns";
    EXPECT_EQ(page.At(150, 25), kBlue);
    EXPECT_EQ(page.At(150, 175), kBlue);

    // What is behind the end of a page is not on it.
    const Page first =
        Show({.body = MakeParagraph("", MakeRun("one", "00FF00") + R"(<w:r><w:br w:type="page"/></w:r>)" +
                                            MakeRun("two", "FF0000"))});
    EXPECT_TRUE(first.Has(kGreen, 20, 20, 180, 180));
    EXPECT_FALSE(first.Has(kRed, 0, 0, 200, 200));
}

TEST(Office, SomeParagraphsHaveAPlaceOfTheirOwn)
{
    const std::string frame =
        R"(<w:framePr w:w="1000" w:wrap="around" w:hAnchor="page" w:vAnchor="page" w:x="2000" w:y="2400"/>)";
    const std::string table =
        R"(<w:tbl><w:tblPr><w:tblpPr w:horzAnchor="page" w:vertAnchor="page" w:tblpX="600" w:tblpY="3000"/>)"
        R"(</w:tblPr><w:tblGrid><w:gridCol w:w="800"/></w:tblGrid><w:tr><w:tc><w:tcPr>)" +
        Paper("0000FF") + "</w:tcPr>" + MakeParagraph("", "") + "</w:tc></w:tr></w:tbl>";
    const Page page =
        Show({.body = MakeParagraph(frame + Paper("FF0000"), "") + table + MakeParagraph(Paper("00FF00"), "")});
    EXPECT_EQ(page.At(125, 125), kRed);
    EXPECT_EQ(page.At(155, 125), kWhite);
    EXPECT_EQ(page.At(50, 155), kBlue);
    EXPECT_EQ(page.At(100, 25), kGreen) << "Everything else begins above.";
}

TEST(Office, NotesAreBelowTheText)
{
    std::string body = MakeParagraph("", MakeRun("text", "FFFF00") + R"(<w:r><w:footnoteReference w:id="4"/></w:r>)");
    for (int i = 0; i < 30; ++i)
    {
        body += MakeParagraph(Paper("00FF00"), "");
    }
    const Page page =
        Show({.body = body,
              .relations = {{"footnotes", "notes.xml"}},
              .files = {{"word/notes.xml", R"(<w:footnotes><w:footnote w:id="4">)" +
                                               MakeParagraph(Paper("FF0000"), "") + "</w:footnote></w:footnotes>"}}});
    EXPECT_EQ(page.At(100, 165), kGreen);
    EXPECT_EQ(page.At(100, 175), kRed);
}

TEST(Office, DocumentsMayBeDamaged)
{
    const std::string file = Write({
        .body = MakeParagraph(R"(<w:pStyle w:val="one"/>)", MakeRun("letters", "FF0000")) + "<w:tbl><w:tr><w:tc>" +
                MakeParagraph("", "") + "</w:tc></w:tr></w:tbl>",
        .styles = R"(<w:style w:type="paragraph" w:styleId="one"><w:basedOn w:val="one"/></w:style>)", // on itself
    });
    EXPECT_TRUE(Page(file, 200).Has(kRed, 20, 20, 180, 30));
    for (size_t i = 0; i < file.size(); i += 97)
    {
        std::string damaged = file;
        damaged[i] = static_cast<char>(~damaged[i]);
        try
        {
            Page(damaged, 200);
        }
        catch (const wil::ResultException&)
        {
            // It only has to end.
        }
    }
}

// --- Excel ----------------------------------------------------------------------------------------------------------

struct Workbook
{
    std::string sheet;
    std::string styles;
    std::string texts;
    std::string sheets = R"(<sheet name="one" sheetId="1" r:id="r1"/>)";
    std::string other = "<worksheet/>";
};

std::string Write(const Workbook& book)
{
    return MakeArchive({{"_rels/.rels", MakeRelations({{"officeDocument", "/xl/workbook.xml"}})},
                        {"xl/workbook.xml", "<workbook><sheets>" + book.sheets + "</sheets></workbook>"},
                        {"xl/_rels/workbook.xml.rels", MakeRelations({{"worksheet", "worksheets/sheet1.xml"},
                                                                      {"styles", "styles.xml"},
                                                                      {"sharedStrings", "texts.xml"},
                                                                      {"worksheet", "worksheets/sheet2.xml"}})},
                        {"xl/worksheets/sheet1.xml", "<worksheet>" + book.sheet + "</worksheet>"},
                        {"xl/worksheets/sheet2.xml", book.other},
                        {"xl/styles.xml", "<styleSheet>" + book.styles + "</styleSheet>"},
                        {"xl/texts.xml", "<sst>" + book.texts + "</sst>"}});
}

// The styles 1 to 4 are red, green, blue and yellow.
std::string MakeStyles()
{
    std::string fills = "<fills><fill/>";
    std::string formats = "<cellXfs><xf/>";
    int number = 0;
    for (const char* const color : {"FFFF0000", "FF00FF00", "FF0000FF", "FFFFFF00"})
    {
        fills +=
            std::format(R"(<fill><patternFill patternType="solid"><fgColor rgb="{}"/></patternFill></fill>)", color);
        formats += std::format(R"(<xf fillId="{}"/>)", ++number);
    }
    return fills + "</fills>" + formats + "</cellXfs>";
}

// Without the letters above and the numbers beside
constexpr const char* kView = R"(<sheetViews><sheetView showGridLines="0" showRowColHeaders="0"/></sheetViews>)";

TEST(Office, CellsHaveTheirPlace)
{
    // 10 digits are 52.5 points wide, and it is so narrow that it is 210 points wide.
    const Page page(
        Write(Workbook{
            .sheet = kView +
                     R"(<cols><col min="1" max="1" width="10"/><col min="2" max="2" width="10" hidden="1"/>)"
                     R"(<col min="3" max="4" width="10"/></cols><sheetData><row r="1" ht="20"><c r="A1" s="1"/>)"
                     R"(<c r="B1" s="2"/><c r="C1" s="3"/></row><row r="3" ht="30"><c r="A3" s="2"/><c r="C3" s="4"/>)"
                     R"(<c r="D3" s="1"/></row></sheetData><mergeCells><mergeCell ref="A3:C3"/></mergeCells>)"s,
            .styles = MakeStyles()}),
        210);
    EXPECT_EQ(page.At(25, 10), kRed);
    EXPECT_EQ(page.At(80, 10), kBlue) << "The column between them is hidden.";
    EXPECT_EQ(page.At(130, 10), kWhite);
    EXPECT_EQ(page.At(25, 27), kWhite) << "The second row has a usual height.";
    EXPECT_EQ(page.At(25, 50), kGreen);
    EXPECT_EQ(page.At(80, 50), kGreen) << "These cells are one.";
    EXPECT_EQ(page.At(130, 50), kRed);
    EXPECT_EQ(page.At(25, 70), kWhite);
}

// There, the lines between the cells would never get to the end of the page.
TEST(Office, RowsAreNeverLessThanNothing)
{
    const Page page(
        Write(Workbook{.sheet = R"(<sheetViews><sheetView showRowColHeaders="0"/></sheetViews><cols>)"
                                R"(<col min="1" max="1" width="10"/><col min="2" max="2" width="-9e9"/></cols>)"
                                R"(<sheetData><row r="1" ht="-1e15"><c r="A1" s="1"/></row><row r="2" ht="20">)"
                                R"(<c r="A2" s="2"/><c r="C2" s="3"/></row></sheetData>)",
                       .styles = MakeStyles()}),
        210);
    EXPECT_EQ(page.At(25, 10), kGreen);
    EXPECT_EQ(page.At(80, 10), kBlue);
}

TEST(Office, TheRightSheetIsSeen)
{
    const std::string red = kView + R"(<sheetData><row r="1"><c r="A1" s="1"/></row></sheetData>)"s;
    const std::string green =
        "<worksheet>"s + kView + R"(<sheetData><row r="1"><c r="A1" s="2"/></row></sheetData></worksheet>)";
    const std::string first = R"(<sheet name="one" sheetId="1" r:id="r1"/>)";
    const std::string second = R"(<sheet name="two" sheetId="2" r:id="r4"/>)";
    const auto colorOf = [&](const std::string& sheets) {
        return Page(Write(Workbook{.sheet = red, .styles = MakeStyles(), .sheets = sheets, .other = green}), 210)
            .At(10, 7);
    };
    EXPECT_EQ(colorOf(first + second), kRed);
    EXPECT_EQ(colorOf(R"(<sheet name="one" sheetId="1" state="hidden" r:id="r1"/>)" + second), kGreen);
    EXPECT_EQ(colorOf(first + second + R"(</sheets><bookViews><workbookView activeTab="1"/></bookViews><sheets>)"),
              kGreen);
    // If there is nothing in one, another one has to do.
    EXPECT_EQ(Page(Write(Workbook{.sheet = "", .styles = MakeStyles(), .sheets = first + second, .other = green}), 210)
                  .At(10, 7),
              kGreen);
}

TEST(Office, NumbersAreAtTheRight)
{
    const std::string style = R"(<fonts><font><sz val="11"/><name val="Arial"/><color rgb="FFFF0000"/></font></fonts>)"
                              R"(<cellXfs><xf/><xf fontId="0"/></cellXfs>)";
    const std::string rows =
        R"(<sheetData><row r="1"><c r="A1"><v>8</v></c></row><row r="2"><c r="A2" t="s"><v>1</v></c></row>)"
        R"(<row r="3"><c r="A3" t="inlineStr"><is><t>M</t></is></c></row></sheetData>)";
    const Page page(Write(Workbook{.sheet = kView + R"(<cols><col min="1" max="1" width="20"/></cols>)"s + rows,
                                   .styles = style,
                                   .texts = "<si><t>no</t></si><si><r><t>M</t></r></si>"}),
                    210);
    const auto hasInk = [&](float left, float right, float top) {
        for (float x = left; x < right; x += 0.25f)
        {
            for (float y = top; y < top + 15; y += 0.25f)
            {
                if (page.At(x, y) != kWhite)
                {
                    return true;
                }
            }
        }
        return false;
    };
    // Every one of the 20 digits is 6 points wide.
    EXPECT_TRUE(hasInk(105, 120, 0)) << "a number";
    EXPECT_FALSE(hasInk(0, 60, 0));
    for (const float top : {15.0f, 30.0f})
    {
        EXPECT_TRUE(hasInk(0, 15, top)) << "letters";
        EXPECT_FALSE(hasInk(40, 120, top));
    }
}

TEST(Office, NumbersHaveAFormat)
{
    const lc::NumberSigns signs;
    const auto write = [&](double number, const char* format) { return lc::WriteNumber(number, format, signs).text; };
    EXPECT_EQ(write(1234.5, "General"), L"1234.5");
    EXPECT_EQ(write(1234.5, "0"), L"1235");
    EXPECT_EQ(write(1234.5, "#,##0.00"), L"1,234.50");
    EXPECT_EQ(write(1234567.891, "#,##0.00"), L"1,234,567.89");
    EXPECT_EQ(write(-5, "0.0"), L"-5.0");
    EXPECT_EQ(write(-5, "0;(0)"), L"(5)");
    EXPECT_EQ(write(0, "0;-0;\"nothing\""), L"nothing");
    EXPECT_EQ(write(0.256, "0%"), L"26%");
    EXPECT_EQ(write(0.256, "0.0%"), L"25.6%");
    EXPECT_EQ(write(7, "000"), L"007");
    EXPECT_EQ(write(0.5, "#.##"), L".5");
    EXPECT_EQ(write(12, "0.##"), L"12.");
    EXPECT_EQ(write(1500000, "0.0,,\"M\""), L"1.5M");
    EXPECT_EQ(write(12345, "0.00E+00"), L"1.23E+04");
    EXPECT_EQ(write(1234, "[$€-407] #,##0"), L"€ 1,234");
    EXPECT_EQ(write(2.75, "# ?/?"), L"2 3/4");
    EXPECT_EQ(write(120, "[>=100]\"many\";\"few\""), L"many");
    EXPECT_EQ(write(5, "[>=100]\"many\";\"few\""), L"few");
    EXPECT_EQ(lc::WriteNumber(-3, "0;[Red]-0", signs).color, 0xffff0000u);
    EXPECT_EQ(lc::WriteNumber(3, "0;[Red]-0", signs).color, 0u);

    // Days since the beginning of 1900, and the time as a part of a day
    EXPECT_EQ(write(45292, "yyyy-mm-dd"), L"2024-01-01");
    EXPECT_EQ(write(1, "d/m/yy"), L"1/1/00");
    EXPECT_EQ(write(61, "yyyy-mm-dd"), L"1900-03-01");
    EXPECT_EQ(write(45292.75, "hh:mm"), L"18:00");
    EXPECT_EQ(write(45292.75, "h:mm AM/PM"), L"6:00 PM");
    EXPECT_EQ(write(0.5 + 1.0 / 86400, "h:mm:ss"), L"12:00:01");
    EXPECT_EQ(write(1.5, "[h]:mm"), L"36:00");
    EXPECT_EQ(lc::WriteNumber(0, "yyyy-mm-dd", signs, true).text, L"1904-01-01");
    EXPECT_EQ(lc::UsualNumberFormat(10), "0.00%");
    EXPECT_TRUE(lc::UsualNumberFormat(99).empty());

    lc::NumberSigns others;
    others.point = L",";
    others.thousands = L".";
    EXPECT_EQ(lc::WriteNumber(1234.5, "#,##0.00", others).text, L"1.234,50");
}

// --- PowerPoint -----------------------------------------------------------------------------------------------------

constexpr const char* kTheme =
    R"(<a:theme><a:themeElements><a:clrScheme><a:dk1><a:srgbClr val="000000"/></a:dk1><a:lt1>)"
    R"(<a:srgbClr val="FFFFFF"/></a:lt1><a:accent1><a:srgbClr val="0000FF"/></a:accent1><a:accent2>)"
    R"(<a:srgbClr val="FF0000"/></a:accent2></a:clrScheme></a:themeElements></a:theme>)";

// Places are given in points, and stored in other units.
std::string Place(int left, int top, int width, int height, const std::string& more = "")
{
    constexpr int kUnits = 12'700;
    return std::format(R"(<a:xfrm{}><a:off x="{}" y="{}"/><a:ext cx="{}" cy="{}"/></a:xfrm>)", more, left * kUnits,
                       top * kUnits, width * kUnits, height * kUnits);
}

std::string MakeShape(const std::string& look, const std::string& kind = "", const std::string& text = "")
{
    return "<p:sp><p:nvSpPr><p:nvPr>" + kind + "</p:nvPr></p:nvSpPr><p:spPr>" + look + "</p:spPr>" + text + "</p:sp>";
}

std::string Fill(const std::string& color)
{
    return color.starts_with("accent") ? R"(<a:solidFill><a:schemeClr val=")" + color + R"("/></a:solidFill>)"
                                       : R"(<a:solidFill><a:srgbClr val=")" + color + R"("/></a:solidFill>)";
}

// A slide with 200 by 100 points
std::string MakeSlides(const std::string& shapes, const std::string& layout = "", const std::string& master = "",
                       const std::vector<ArchivedFile>& more = {},
                       const std::vector<std::pair<std::string, std::string>>& relations = {})
{
    std::vector<std::pair<std::string, std::string>> all = {{"slideLayout", "../layouts/layout.xml"}};
    all.insert(all.end(), relations.begin(), relations.end());
    std::vector<ArchivedFile> files = {
        {"_rels/.rels", MakeRelations({{"officeDocument", "ppt/presentation.xml"}})},
        {"ppt/presentation.xml",
         R"(<p:presentation><p:sldIdLst><p:sldId id="256" r:id="r1"/><p:sldId id="257" r:id="r2"/>)"
         R"(</p:sldIdLst><p:sldSz cx="2540000" cy="1270000"/></p:presentation>)"},
        {"ppt/_rels/presentation.xml.rels",
         MakeRelations({{"slide", "slides/hidden.xml"}, {"slide", "slides/slide.xml"}})},
        {"ppt/slides/hidden.xml", R"(<p:sld show="0"/>)"},
        {"ppt/slides/slide.xml", "<p:sld><p:cSld><p:spTree>" + shapes + "</p:spTree></p:cSld></p:sld>"},
        {"ppt/slides/_rels/slide.xml.rels", MakeRelations(all)},
        {"ppt/layouts/layout.xml", "<p:sldLayout><p:cSld>" + layout + "</p:cSld></p:sldLayout>"},
        {"ppt/layouts/_rels/layout.xml.rels", MakeRelations({{"slideMaster", "../masters/master.xml"}})},
        {"ppt/masters/master.xml", "<p:sldMaster><p:cSld>" + master + "</p:cSld></p:sldMaster>"},
        {"ppt/masters/_rels/master.xml.rels", MakeRelations({{"theme", "../theme.xml"}})},
        {"ppt/theme.xml", kTheme}};
    files.insert(files.end(), more.begin(), more.end());
    return MakeArchive(files);
}

TEST(Office, SlidesHaveShapes)
{
    const std::string shapes =
        MakeShape(Place(10, 10, 40, 20) + Fill("accent1")) +
        MakeShape(Place(60, 10, 40, 40) + R"(<a:prstGeom prst="ellipse"/>)" + Fill("FF0000")) +
        MakeShape(Place(120, 20, 60, 20, R"( rot="5400000")") + Fill("00FF00")) + // upright
        "<p:grpSp><p:grpSpPr>" +
        R"(<a:xfrm><a:off x="0" y="762000"/><a:ext cx="1270000" cy="508000"/><a:chOff x="0" y="0"/>)"
        R"(<a:chExt cx="100" cy="100"/></a:xfrm></p:grpSpPr>)" +
        MakeShape(R"(<a:xfrm><a:off x="50" y="0"/><a:ext cx="50" cy="100"/></a:xfrm>)" + Fill("accent2")) +
        "</p:grpSp>";
    const Page page(MakeSlides(shapes), 200);
    EXPECT_NEAR(page.Height(), 100, 0.2);
    EXPECT_EQ(page.At(30, 20), kBlue);
    EXPECT_EQ(page.At(30, 35), kWhite);
    EXPECT_EQ(page.At(80, 30), kRed);
    EXPECT_EQ(page.At(62, 12), kWhite) << "It is round.";
    EXPECT_EQ(page.At(150, 5), kGreen);
    EXPECT_EQ(page.At(125, 30), kWhite);
    EXPECT_EQ(page.At(75, 80), kRed) << "The right half of a group with 100 by 40 points";
    EXPECT_EQ(page.At(25, 80), kWhite);
}

TEST(Office, SlidesTakeWhatIsMissingFromOthers)
{
    const std::string holder = R"(<p:ph type="body" idx="3"/>)";
    const std::string paper = R"(<p:bg><p:bgPr><a:solidFill><a:srgbClr val="FFFF00"/></a:solidFill></p:bgPr></p:bg>)";
    const std::string file = MakeSlides(
        MakeShape("", holder), "<p:spTree>" + MakeShape(Place(20, 20, 50, 30) + Fill("FF0000"), holder) + "</p:spTree>",
        paper + "<p:spTree>" + MakeShape(Place(150, 60, 40, 30) + Fill("0000FF")) +
            MakeShape(Place(0, 0, 200, 100) + Fill("00FF00"), R"(<p:ph type="title"/>)") + "</p:spTree>");
    const Page page(file, 200);
    EXPECT_EQ(page.At(40, 35), kRed) << "place and colour of the layout";
    EXPECT_EQ(page.At(170, 75), kBlue) << "a shape of the master";
    EXPECT_EQ(page.At(100, 50), kYellow) << "The slide has no title.";
}

TEST(Office, SlidesHaveTablesAndCharts)
{
    const std::string cell = R"(<a:tc><a:txBody><a:p/></a:txBody><a:tcPr>{}</a:tcPr></a:tc>)";
    const auto makeCell = [&](const std::string& color) {
        const std::string fill = Fill(color);
        return std::vformat(cell, std::make_format_args(fill));
    };
    const std::string table =
        R"(<a:tbl><a:tblPr/><a:tblGrid><a:gridCol w="508000"/><a:gridCol w="381000"/></a:tblGrid>)"
        R"(<a:tr h="508000">)" +
        makeCell("FF0000") + makeCell("00FF00") + "</a:tr></a:tbl>";
    const std::string frame =
        "<p:graphicFrame><p:xfrm>{}</p:xfrm><a:graphic><a:graphicData>{}</a:graphicData></a:graphic></p:graphicFrame>";
    const auto makeFrame = [&](const std::string& place, const std::string& content) {
        const std::string inside = place.substr(place.find('>') + 1, place.rfind('<') - place.find('>') - 1);
        return std::vformat(frame, std::make_format_args(inside, content));
    };
    const std::string values = R"(<c:val><c:numRef><c:numCache><c:ptCount val="2"/><c:pt idx="0"><c:v>10</c:v></c:pt>)"
                               R"(<c:pt idx="1"><c:v>5</c:v></c:pt></c:numCache></c:numRef></c:val>)";
    const std::string chart =
        R"(<c:chartSpace><c:chart><c:autoTitleDeleted val="1"/><c:plotArea><c:barChart><c:barDir val="col"/>)"
        R"(<c:ser><c:idx val="0"/>)" +
        values +
        R"(</c:ser><c:gapWidth val="0"/></c:barChart><c:catAx>)"
        R"(<c:delete val="1"/></c:catAx><c:valAx><c:scaling><c:max val="10"/><c:min val="0"/></c:scaling>)"
        R"(<c:delete val="1"/></c:valAx></c:plotArea></c:chart></c:chartSpace>)";
    const Page page(MakeSlides(makeFrame(Place(10, 10, 70, 40), table) +
                                   makeFrame(Place(100, 0, 100, 100), R"(<c:chart r:id="r2"/>)"),
                               "", "", {{"ppt/charts/chart.xml", chart}}, {{"chart", "../charts/chart.xml"}}),
                    200);
    EXPECT_EQ(page.At(30, 30), kRed);
    EXPECT_EQ(page.At(65, 30), kGreen);
    EXPECT_EQ(page.At(85, 30), kWhite);
    // Two columns, of which the second one is half as high
    EXPECT_EQ(page.At(125, 80), kBlue);
    EXPECT_EQ(page.At(125, 25), kBlue);
    EXPECT_EQ(page.At(175, 80), kBlue);
    EXPECT_EQ(page.At(175, 25), kWhite);
}

TEST(Office, OnlyNewPicturesOfOfficeCount)
{
    // Office says that everything is from 1980. Whoever changes a file later does not.
    std::string file = MakeSlides(MakeShape(Place(0, 0, 200, 100) + Fill("0000FF")), "", "",
                                  {{"docProps/thumbnail.jpeg", MakePng(kRed)}});
    const auto setDate = [&](uint16_t date) {
        for (size_t place = file.find("PK\1\2"); place != file.npos; place = file.find("PK\1\2", place + 4))
        {
            file.replace(place + 14, 2, Bytes(date));
        }
    };
    setDate(1 << 5 | 1);
    EXPECT_EQ(Page(file, 200).At(100, 50), kRed);
    setDate(44 << 9 | 5 << 5 | 6);
    EXPECT_EQ(Page(file, 200).At(100, 50), kBlue);
}

TEST(Office, ThingsTurnToTheRight)
{
    const D2D1::Matrix3x2F turn = lc::Rotation(90, {10, 20});
    const D2D1_POINT_2F below = turn.TransformPoint({15, 20});
    EXPECT_NEAR(below.x, 10, 1e-5);
    EXPECT_NEAR(below.y, 25, 1e-5);
    const D2D1_POINT_2F other = lc::Rotation(-45).TransformPoint({10, 10});
    EXPECT_NEAR(other.x, std::sqrt(200.0f), 1e-5);
    EXPECT_NEAR(other.y, 0, 1e-5);
}

// Direct2D would go on with the dashes until the end of the world.
TEST(Office, LinesMayHaveNoEnd)
{
    lc::PrintedPage page(100, 100);
    const auto draw = [&](float y, float side, uint32_t color) {
        const lc::Pen pen = {.color = color, .width = 4, .dashes = lc::Pen::Dashes::Dashes};
        page.DrawLine({-side, y}, {side, y}, pen);
        lc::Outline line;
        line.MoveTo(-side, y + 20);
        line.CurveTo({0, y + 20}, {0, y + 20}, {side, y + 20});
        page.Draw(std::move(line), pen);
    };
    draw(10, 1e8f, 0xffff0000);
    draw(50, 200, 0xff0000ff);
    const lc::Picture picture = page.Decode(100);
    const auto covered = [&](int y) {
        int count = 0;
        for (int x = 0; x < picture.width; ++x)
        {
            count += picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x) + 1] < 128 ? 1 : 0;
        }
        return count;
    };
    EXPECT_EQ(covered(10), 100);
    EXPECT_EQ(covered(30), 100);
    for (const int y : {50, 70})
    {
        EXPECT_NEAR(covered(y), 50, 8) << "This one still has dashes.";
    }
}

TEST(Office, TextsInXmlHaveDescribedLetters)
{
    EXPECT_EQ(lc::FromXml("a &lt;b&gt; &amp; &quot;c&quot; &#65;&#x42; &#x1F600;"), L"a <b> & \"c\" AB \xd83d\xde00");
    EXPECT_EQ(lc::FromXml("one & two; &unknown;"), L"one & two;  ");
    EXPECT_EQ(lc::FromXml("\xc3\xa8"), L"\xe8");
    const lc::Xml root = lc::Xml::Parse("<a><b> one </b><b>two</b><c/></a>");
    EXPECT_EQ(root.Items()[0].Text(), "one");
    EXPECT_EQ(root.Items()[0].WholeText(), " one ");
    EXPECT_EQ(lc::Xml::Parse("<a><b/><b/><b/><b/></a>", 3).Items().size(), 2u) << "after the third element";
}

} // namespace
} // namespace lctest
