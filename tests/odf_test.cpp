// Texts, tables, presentations and drawings in the format of LibreOffice. The tests write small ones, in which
// everything has a colour, so that a pixel tells whether it is at the right place. All lengths are points.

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

struct Document
{
    std::string body;
    std::string automatic; // styles that a program makes for single things
    std::string named;     // and those that people see
    std::string shared;    // for what is the same on every page
    std::string master;    // what is in there
    std::string layout;    // more about the paper
    std::string settings;
    std::vector<ArchivedFile> files;
};

// A page with 200 by 200 points, and 20 points around the text
std::string Write(const std::string& kind, const Document& document)
{
    std::vector<ArchivedFile> files = {
        {"mimetype", "application/vnd.oasis.opendocument." + kind},
        {"content.xml", "<office:document-content><office:automatic-styles>" + document.automatic +
                            "</office:automatic-styles><office:body><office:" + kind + ">" + document.body +
                            "</office:" + kind + "></office:body></office:document-content>"},
        {"styles.xml",
         "<office:document-styles><office:styles>" + document.named +
             R"(</office:styles><office:automatic-styles><style:page-layout style:name="paper">)"
             R"(<style:page-layout-properties fo:page-width="200pt" fo:page-height="200pt" fo:margin="20pt"/>)" +
             document.layout + "</style:page-layout>" + document.shared +
             R"(</office:automatic-styles><office:master-styles><style:master-page style:name="Standard" )"
             R"(style:page-layout-name="paper" draw:style-name="behind">)" +
             document.master + "</style:master-page></office:master-styles></office:document-styles>"},
        {"settings.xml", "<office:document-settings>" + document.settings + "</office:document-settings>"},
        {"META-INF/manifest.xml", "<manifest:manifest/>"},
    };
    files.insert(files.end(), document.files.begin(), document.files.end());
    return MakeArchive(files);
}

Page ShowText(const Document& document)
{
    return Page(Write("text", document), 200);
}

std::string MakeStyle(const std::string& family, const std::string& name, const std::string& properties,
                      const std::string& about = "")
{
    return std::format(R"(<style:style style:family="{}" style:name="{}" {}>{}</style:style>)", family, name, about,
                       properties);
}

// Every line is 10 points high.
std::string MakeParagraphStyle(const std::string& name, const std::string& attributes, const std::string& more = "",
                               const std::string& about = "")
{
    return MakeStyle("paragraph", name,
                     R"(<style:paragraph-properties fo:line-height="10pt" )" + attributes + ">" + more +
                         R"(</style:paragraph-properties><style:text-properties fo:font-size="5pt"/>)",
                     about);
}

std::string MakeLetterStyle(const std::string& name, const std::string& attributes)
{
    return MakeStyle("text", name, "<style:text-properties " + attributes + "/>");
}

std::string MakeParagraph(const std::string& style, const std::string& text = "")
{
    return std::format(R"(<text:p text:style-name="{}">{}</text:p>)", style, text);
}

std::string MakeSpan(const std::string& style, const std::string& text)
{
    return std::format(R"(<text:span text:style-name="{}">{}</text:span>)", style, text);
}

const std::string kMarkers = MakeLetterStyle("red", R"(fo:background-color="#ff0000")") +
                             MakeLetterStyle("green", R"(fo:background-color="#00ff00")") +
                             MakeLetterStyle("blue", R"(fo:background-color="#0000ff")") +
                             MakeLetterStyle("yellow", R"(fo:background-color="#ffff00")");
const std::string kPlain = MakeParagraphStyle("plain", "");

TEST(OpenDocument, ParagraphsHaveTheirPlace)
{
    const Page page = ShowText({
        .body = MakeParagraph("one") + MakeParagraph("two") + MakeParagraph("three"),
        .automatic = MakeParagraphStyle(
                         "one", R"(fo:background-color="#ff0000" fo:margin-left="30pt" fo:margin-right="1.4111cm")") +
                     MakeStyle("paragraph", "two", "", R"(style:parent-style-name="named")") +
                     MakeParagraphStyle("three", R"(fo:background-color="#0000ff" fo:margin-bottom="0pt")"),
        .named = R"(<style:default-style style:family="paragraph"><style:paragraph-properties fo:margin-bottom="5pt"/>)"
                 R"(</style:default-style>)" +
                 MakeParagraphStyle("named", R"(fo:background-color="#00ff00" fo:margin-top="10pt")"),
    });
    EXPECT_EQ(page.At(100, 25), kRed);
    EXPECT_EQ(page.At(45, 25), kWhite) << "It begins 30 points farther to the right.";
    EXPECT_EQ(page.At(145, 25), kWhite);
    // 5 points after the first one, and 10 before the second one
    EXPECT_EQ(page.At(100, 35), kWhite);
    EXPECT_EQ(page.At(100, 50), kGreen);
    EXPECT_EQ(page.At(100, 65), kBlue);
}

TEST(OpenDocument, LettersGoWhereTheyShould)
{
    const auto show = [](const std::string& attributes, const std::string& text, const std::string& more = "") {
        return ShowText(
            {.body = MakeParagraph("one", text),
             .automatic = MakeParagraphStyle("one", attributes, more) + kMarkers +
                          MakeLetterStyle("hidden", R"(text:display="none" fo:background-color="#ff0000")")});
    };
    const std::string word = MakeSpan("yellow", "word");
    EXPECT_EQ(show("", word).At(21, 25), kYellow);
    EXPECT_EQ(show("", word).At(100, 25), kWhite);
    EXPECT_EQ(show(R"(fo:text-align="center")", word).At(100, 25), kYellow);
    EXPECT_EQ(show(R"(fo:text-align="end")", word).At(179, 25), kYellow);
    EXPECT_EQ(show(R"(fo:margin-left="60pt")", word).At(81, 25), kYellow);
    // Tabs are measured from where the letters begin.
    const std::string tabs =
        R"(<style:tab-stops><style:tab-stop style:position="100pt" style:type="right"/></style:tab-stops>)";
    const Page tabbed = show(R"(fo:margin-left="10pt")", MakeSpan("red", "a") + "<text:tab/>" + word, tabs);
    EXPECT_EQ(tabbed.At(31, 25), kRed);
    EXPECT_EQ(tabbed.At(129, 25), kYellow);
    EXPECT_EQ(tabbed.At(132, 25), kWhite);
    // Several spaces are only one, unless there is an element for them.
    const Page spaces = show("", MakeSpan("red", "a    \n   a") + "<text:s text:c=\"40\"/>" + word);
    EXPECT_FALSE(spaces.Has(kRed, 30, 20, 180, 30));
    EXPECT_EQ(spaces.At(25, 25), kRed);
    EXPECT_TRUE(spaces.Has(kYellow, 70, 20, 180, 30));
    // Not everything in a paragraph is seen.
    const Page some =
        show("", MakeSpan("hidden", "word") + "<office:annotation>" + MakeParagraph("one", MakeSpan("red", "note")) +
                     "</office:annotation>" + word + "<text:date>today</text:date>");
    EXPECT_FALSE(some.Has(kRed, 0, 0, 200, 200));
    EXPECT_EQ(some.At(21, 25), kYellow);
}

TEST(OpenDocument, ListsHaveNumbers)
{
    const auto makeLevel = [](int level, int left) {
        return std::format(
            R"(<text:list-level-style-number text:level="{}" text:style-name="red" style:num-format="1" )"
            R"(style:num-suffix="."><style:list-level-properties )"
            R"(text:list-level-position-and-space-mode="label-alignment"><style:list-level-label-alignment )"
            R"(text:label-followed-by="listtab" fo:text-indent="-20pt" fo:margin-left="{}pt"/>)"
            R"(</style:list-level-properties></text:list-level-style-number>)",
            level, left);
    };
    const std::string item = MakeParagraph("plain", MakeSpan("yellow", "item"));
    const Page page = ShowText({
        .body = R"(<text:list text:style-name="list"><text:list-item>)" + item + item + "<text:list><text:list-item>" +
                item + "</text:list-item></text:list></text:list-item></text:list>",
        .automatic = kPlain + kMarkers + R"(<text:list-style style:name="list">)" + makeLevel(1, 20) +
                     makeLevel(2, 60) + "</text:list-style>",
    });
    EXPECT_EQ(page.At(20.5f, 25), kRed) << "the number";
    EXPECT_EQ(page.At(41, 25), kYellow) << "and what is behind it";
    EXPECT_EQ(page.At(20.5f, 35), kWhite) << "The second paragraph of an item has none.";
    EXPECT_EQ(page.At(41, 35), kYellow);
    EXPECT_EQ(page.At(60.5f, 45), kRed);
    EXPECT_EQ(page.At(81, 45), kYellow);
}

TEST(OpenDocument, TablesHaveCells)
{
    const auto makeCell = [](const std::string& style, const std::string& about = "") {
        return std::format(R"(<table:table-cell table:style-name="{}" {}>)", style, about) + MakeParagraph("plain") +
               "</table:table-cell>";
    };
    const auto makeCellStyle = [](const std::string& color) {
        return MakeStyle("table-cell", color,
                         std::format(R"(<style:table-cell-properties fo:background-color="{}"/>)", color));
    };
    const auto makeColumn = [](const std::string& name, int width) {
        return MakeStyle("table-column", name,
                         std::format(R"(<style:table-column-properties style:column-width="{}pt"/>)", width));
    };
    const std::string row = R"(<table:table-row table:style-name="high">)";
    const std::string end = "</table:table-row>";
    const std::string covered = "<table:covered-table-cell/>";
    const Page page = ShowText({
        .body = R"(<table:table table:style-name="table"><table:table-column table:style-name="wide"/>)"
                R"(<table:table-column table:style-name="narrow"/><table:table-column table:style-name="wide"/>)" +
                row + makeCell("#00ff00", R"(table:number-columns-spanned="2")") + covered + makeCell("#ff0000") + end +
                row + makeCell("#0000ff", R"(table:number-rows-spanned="2")") + makeCell("none") + makeCell("none") +
                end + row + covered + makeCell("#ffff00") + makeCell("none") + end + "</table:table>",
        .automatic = kPlain + makeColumn("wide", 40) + makeColumn("narrow", 30) + makeCellStyle("#ff0000") +
                     makeCellStyle("#00ff00") + makeCellStyle("#0000ff") + makeCellStyle("#ffff00") +
                     MakeStyle("table-row", "high", R"(<style:table-row-properties style:min-row-height="20pt"/>)"),
    });
    EXPECT_EQ(page.At(30, 30), kGreen);
    EXPECT_EQ(page.At(85, 30), kGreen) << "It covers two columns.";
    EXPECT_EQ(page.At(100, 30), kRed);
    EXPECT_EQ(page.At(135, 30), kWhite);
    EXPECT_EQ(page.At(30, 50), kBlue);
    EXPECT_EQ(page.At(30, 70), kBlue) << "It goes on in the next row.";
    EXPECT_EQ(page.At(70, 50), kWhite);
    EXPECT_EQ(page.At(70, 70), kYellow);
    EXPECT_EQ(page.At(30, 85), kWhite);
}

TEST(OpenDocument, ThePageHasAnEnd)
{
    const std::string red = MakeParagraph("one", MakeSpan("red", "first"));
    const std::string yellow = MakeSpan("yellow", "second");
    const auto show = [&](const std::string& body) {
        return ShowText({.body = body,
                         .automatic = MakeParagraphStyle("one", "") + kMarkers +
                                      MakeParagraphStyle("break", R"(fo:break-before="page")") +
                                      MakeParagraphStyle("other", "", "", R"(style:master-page-name="Other")")});
    };
    const auto expectOnlyFirst = [](const Page& page, const char* what) {
        EXPECT_TRUE(page.Has(kRed, 20, 20, 180, 30)) << what;
        EXPECT_FALSE(page.Has(kYellow, 0, 0, 200, 200)) << what;
    };
    EXPECT_TRUE(show(red + MakeParagraph("one", yellow)).Has(kYellow, 20, 30, 180, 40));
    expectOnlyFirst(show(red + "<text:soft-page-break/>" + MakeParagraph("one", yellow)), "where the program broke it");
    expectOnlyFirst(show(MakeParagraph("one", MakeSpan("red", "first") + "<text:soft-page-break/>" + yellow)),
                    "in a paragraph");
    expectOnlyFirst(show(red + MakeParagraph("break", yellow)), "a new page");
    expectOnlyFirst(show(red + MakeParagraph("other", yellow)), "another kind of page");
    EXPECT_TRUE(show(MakeParagraph("break", yellow)).Has(kYellow, 20, 20, 180, 30))
        << "Nothing is on the first one yet.";
}

TEST(OpenDocument, EveryPageHasTheSameEdges)
{
    const std::string space =
        R"(<style:header-footer-properties fo:min-height="15pt" fo:margin-bottom="5pt" fo:margin-top="5pt"/>)";
    const Page page = ShowText({
        .body = MakeParagraph("one"),
        .automatic = MakeParagraphStyle("one", R"(fo:background-color="#0000ff")"),
        // The same name means something else there.
        .shared = MakeParagraphStyle("one", R"(fo:background-color="#ff0000")") +
                  MakeParagraphStyle("two", R"(fo:background-color="#00ff00")"),
        .master = "<style:header>" + MakeParagraph("one") + "</style:header><style:footer>" + MakeParagraph("two") +
                  MakeParagraph("two") + "</style:footer>",
        .layout = "<style:header-style>" + space + "</style:header-style><style:footer-style>" + space +
                  "</style:footer-style>",
    });
    EXPECT_EQ(page.At(100, 25), kRed);
    EXPECT_EQ(page.At(100, 35), kWhite) << "It has 15 points of space, and 5 more below.";
    EXPECT_EQ(page.At(100, 45), kBlue);
    EXPECT_EQ(page.At(100, 155), kWhite);
    EXPECT_EQ(page.At(100, 165), kGreen) << "The footer goes up as far as it needs.";
    EXPECT_EQ(page.At(100, 178), kGreen);
    EXPECT_EQ(page.At(100, 185), kWhite);
}

// --- Shapes ---------------------------------------------------------------------------------------------------------

std::string MakeFill(const std::string& name, const std::string& color, const std::string& more = "")
{
    return MakeStyle(
        "graphic", name,
        std::format(R"(<style:graphic-properties draw:fill="solid" draw:fill-color="{}" draw:stroke="none" {}/>)",
                    color, more));
}

std::string MakePlace(float x, float y, float width, float height)
{
    return std::format(R"(svg:x="{}pt" svg:y="{}pt" svg:width="{}pt" svg:height="{}pt")", x, y, width, height);
}

const std::string kFills = MakeFill("red", "#ff0000") + MakeFill("green", "#00ff00") + MakeFill("blue", "#0000ff") +
                           MakeFill("yellow", "#ffff00");

TEST(OpenDocument, PicturesHaveAPlace)
{
    const auto show = [](const std::string& style, const std::string& about, float y = 30) {
        return ShowText(
            {.body = MakeParagraph("free", std::format(R"(<draw:frame draw:style-name="frame" {} )", about) +
                                               MakePlace(10, y, 40, 30) +
                                               R"(><draw:image xlink:href="Pictures/one.png"/></draw:frame>)") +
                     MakeParagraph("line"),
             .automatic = MakeStyle("paragraph", "free", R"(<style:text-properties fo:font-size="5pt"/>)") +
                          MakeParagraphStyle("line", R"(fo:background-color="#0000ff")") +
                          MakeStyle("graphic", "frame", "<style:graphic-properties " + style + "/>"),
             .files = {{"Pictures/one.png", MakePng(kRed)}}});
    };
    const Page inside = show("", R"(text:anchor-type="as-char")", -30); // above the line
    EXPECT_EQ(inside.At(40, 35), kRed);
    EXPECT_EQ(inside.At(65, 35), kWhite);
    EXPECT_EQ(inside.At(100, 55), kBlue) << "The next paragraph is below it.";
    const Page onPage = show(R"(style:wrap="run-through" style:horizontal-pos="from-left" style:horizontal-rel="page" )"
                             R"(style:vertical-pos="from-top" style:vertical-rel="page")",
                             R"(text:anchor-type="page")");
    EXPECT_EQ(onPage.At(12, 32), kRed);
    EXPECT_EQ(onPage.At(48, 58), kRed);
    EXPECT_EQ(onPage.At(52, 45), kWhite);
    EXPECT_EQ(onPage.At(100, 32), kBlue);
    const Page right = show(R"(style:wrap="none" style:horizontal-pos="right" style:horizontal-rel="paragraph" )"
                            R"(style:vertical-pos="top" style:vertical-rel="paragraph")",
                            R"(text:anchor-type="paragraph")");
    EXPECT_EQ(right.At(178, 25), kRed);
    EXPECT_EQ(right.At(138, 25), kWhite);
    EXPECT_EQ(right.At(100, 40), kWhite) << "No text can be beside it.";
    EXPECT_EQ(right.At(100, 60), kBlue);
}

Page ShowDrawing(const std::string& shapes, const std::string& styles = "")
{
    return Page(Write("drawing", {.body = R"(<draw:page draw:master-page-name="Standard">)" + shapes + "</draw:page>",
                                  .automatic = kFills + styles}),
                200);
}

TEST(OpenDocument, ShapesHaveAnyOutline)
{
    // A square from 50 to 150, in which everything has the same outline: a triangle with the corner above
    const std::string place = R"(draw:style-name="red" )" + MakePlace(50, 50, 100, 100);
    const std::string box = R"( svg:viewBox="0 0 10 10" )";
    for (const std::string& shape : {
             "<draw:polygon " + place + box + R"(draw:points="0,10 5,0 10,10"/>)",
             "<draw:path " + place + box + R"(svg:d="M0 10l5-10L10 10z"/>)",
             "<draw:custom-shape " + place +
                 R"(><draw:enhanced-geometry svg:viewBox="0 0 10 10" draw:modifiers="5" )"
                 R"(draw:enhanced-path="M left bottom L ?f1 top right bottom Z N">)"s
                 R"(<draw:equation draw:name="f0" draw:formula="$0 *2"/>)"
                 R"=(<draw:equation draw:name="f1" draw:formula="if(?f0 -9,(right-left)/2,0)"/>)="
                 "</draw:enhanced-geometry></draw:custom-shape>",
         })
    {
        const Page page = ShowDrawing(shape);
        EXPECT_EQ(page.At(100, 60), kRed) << shape;
        EXPECT_EQ(page.At(55, 146), kRed) << shape;
        EXPECT_EQ(page.At(145, 146), kRed) << shape;
        EXPECT_EQ(page.At(60, 60), kWhite) << shape;
        EXPECT_EQ(page.At(140, 60), kWhite) << shape;
    }
    // And a circle
    const std::string circles[] = {
        "<draw:ellipse " + place + "/>",
        "<draw:path " + place + box + R"(svg:d="M0 5A5 5 0 0 1 10 5A5 5 0 0 1 0 5Z"/>)",
        "<draw:path " + place + box + R"(svg:d="M0 5C0 2.24 2.24 0 5 0S10 2.24 10 5 7.76 10 5 10 0 7.76 0 5Z"/>)",
        "<draw:custom-shape " + place +
            R"(><draw:enhanced-geometry draw:enhanced-path="U 10800 10800 10800 10800 0 360 Z N"/>)"
            "</draw:custom-shape>",
        "<draw:custom-shape " + place +
            R"(><draw:enhanced-geometry draw:enhanced-path="M 0 10800 Y 10800 0 X 21600 10800 )"
            R"(Y 10800 21600 X 0 10800 Z N"/>)"
            "</draw:custom-shape>",
    };
    for (const std::string& shape : circles)
    {
        const Page page = ShowDrawing(shape);
        EXPECT_EQ(page.At(100, 100), kRed) << shape;
        EXPECT_EQ(page.At(68, 68), kRed) << shape;
        EXPECT_EQ(page.At(132, 132), kRed) << shape;
        EXPECT_EQ(page.At(62, 62), kWhite) << shape;
        EXPECT_EQ(page.At(138, 62), kWhite) << shape;
        EXPECT_EQ(page.At(62, 138), kWhite) << shape;
    }
    // Nobody has the time to go around that often.
    const Page endless = ShowDrawing("<draw:ellipse " + place +
                                     R"(draw:kind="cut" draw:start-angle="0" draw:end-angle="100000000000"/>)");
    EXPECT_EQ(endless.At(40, 100), kWhite);
}

TEST(OpenDocument, ShapesCanBeTurned)
{
    // A quarter around its corner, which goes to the left, and then to its place
    const std::string turned = R"(<draw:rect draw:style-name="red" svg:width="80pt" svg:height="20pt" )"
                               R"=(draw:transform="rotate (1.5707963) translate (40pt 120pt)"/>)=";
    const Page page =
        ShowDrawing("<draw:g>" + turned + R"(<draw:rect draw:style-name="blue" )" + MakePlace(100, 20, 30, 30) +
                        R"(/></draw:g><draw:rect draw:style-name="sheer" )" + MakePlace(100, 100, 30, 30) + "/>",
                    MakeFill("sheer", "#ff0000", R"(draw:opacity="0%")"));
    EXPECT_EQ(page.At(50, 80), kRed);
    EXPECT_EQ(page.At(42, 42), kRed);
    EXPECT_EQ(page.At(58, 118), kRed);
    EXPECT_EQ(page.At(80, 110), kWhite);
    EXPECT_EQ(page.At(35, 110), kWhite);
    EXPECT_EQ(page.At(115, 35), kBlue);
    EXPECT_EQ(page.At(115, 115), kWhite);
}

TEST(OpenDocument, AreasHaveColorsThatChange)
{
    const std::string gradient = R"(<draw:gradient draw:name="down" draw:style="linear" draw:start-color="#ff0000" )"
                                 R"(draw:end-color="#0000ff" draw:angle="0"/>)";
    const std::string style =
        MakeStyle("graphic", "fading",
                  R"(<style:graphic-properties draw:fill="gradient" draw:fill-gradient-name="down" )"
                  R"(draw:stroke="none"/>)");
    const Page page(
        Write("drawing",
              {.body = R"(<draw:page draw:master-page-name="Standard"><draw:rect draw:style-name="fading" )" +
                       MakePlace(50, 50, 100, 100) + "/></draw:page>",
               .automatic = style,
               .named = gradient}),
        200);
    EXPECT_EQ(page.At(100, 51), kRed);
    EXPECT_EQ(page.At(100, 149), kBlue);
    EXPECT_EQ(page.At(52, 100), page.At(148, 100));
}

// --- Tables and presentations ---------------------------------------------------------------------------------------

TEST(OpenDocument, SheetsHaveCells)
{
    const auto makeCell = [](const std::string& style, const std::string& about = "", const std::string& text = "") {
        return std::format(R"(<table:table-cell table:style-name="{}" {}>)", style, about) +
               (text.empty() ? "" : "<text:p>" + text + "</text:p>") + "</table:table-cell>";
    };
    const auto makeLook = [](const std::string& name, const std::string& attributes) {
        return MakeStyle("table-cell", name, "<style:table-cell-properties " + attributes + "/>");
    };
    const std::string row = R"(<table:table-row table:style-name="high">)";
    const std::string columns = R"(<table:table-column table:style-name="wide" table:number-columns-repeated="3"/>)";
    const std::string first =
        R"(<table:table table:name="First">)" + columns + row + makeCell("green") + "</table:table-row></table:table>";
    const std::string second =
        R"(<table:table table:name="Second">)" + columns + row + makeCell("red") +
        makeCell("none", R"(table:number-columns-repeated="1")") + makeCell("blue") +
        R"(</table:table-row><table:table-row table:style-name="high" table:number-rows-repeated="2">)" +
        makeCell("yellow") + "</table:table-row></table:table>";
    const std::string styles =
        MakeStyle("table-column", "wide", R"(<style:table-column-properties style:column-width="50pt"/>)") +
        MakeStyle("table-row", "high", R"(<style:table-row-properties style:row-height="20pt"/>)") +
        makeLook("red", R"(fo:background-color="#ff0000")") + makeLook("green", R"(fo:background-color="#00ff00")") +
        makeLook("blue", R"(fo:background-color="#0000ff")") + makeLook("yellow", R"(fo:background-color="#ffff00")");
    const auto makeSettings = [](const std::string& active) {
        return R"(<config:config-item config:name="ActiveTable">)" + active + "</config:config-item>" +
               R"(<config:config-item config:name="HasColumnRowHeaders">false</config:config-item>)";
    };
    constexpr float kSheetWidth = 210;
    const Page page(
        Write("spreadsheet", {.body = first + second, .automatic = styles, .settings = makeSettings("Second")}),
        kSheetWidth);
    EXPECT_EQ(page.At(25, 10), kRed);
    EXPECT_EQ(page.At(125, 10), kBlue);
    EXPECT_NE(page.At(75, 10), kBlue);
    EXPECT_EQ(page.At(25, 30), kYellow);
    EXPECT_EQ(page.At(25, 50), kYellow) << "The same row counts twice.";
    EXPECT_NE(page.At(25, 70), kYellow);
    const Page other(
        Write("spreadsheet", {.body = first + second, .automatic = styles, .settings = makeSettings("First")}),
        kSheetWidth);
    EXPECT_EQ(other.At(25, 10), kGreen);
}

TEST(OpenDocument, SlidesHaveAMaster)
{
    const auto makeBox = [](const std::string& style, float x, float y, const std::string& about = "") {
        return std::format(R"(<draw:rect draw:style-name="{}" {} )", style, about) + MakePlace(x, y, 40, 40) + "/>";
    };
    const std::string slide =
        MakeStyle("drawing-page", "slide", R"(<style:drawing-page-properties presentation:display-footer="true"/>)");
    const Document document = {
        .body = R"(<draw:page draw:style-name="slide" draw:master-page-name="Standard">)" + makeBox("red", 20, 20) +
                makeBox("red", 80, 80, R"(presentation:class="title" presentation:placeholder="true")") +
                "</draw:page>" + R"(<draw:page draw:master-page-name="Standard">)" + makeBox("red", 80, 20) +
                "</draw:page>",
        .automatic = kFills + slide,
        .shared = kFills + MakeStyle("drawing-page", "behind",
                                     R"(<style:drawing-page-properties draw:fill="solid" draw:fill-color="#ffff00"/>)"),
        .master = makeBox("blue", 20, 140) + makeBox("green", 80, 140, R"(presentation:class="footer")") +
                  makeBox("green", 140, 140, R"(presentation:class="page-number")") +
                  makeBox("green", 140, 20, R"(presentation:class="title")"),
    };
    const Page page(Write("presentation", document), 200);
    EXPECT_EQ(page.At(10, 10), kYellow) << "the paper of the master";
    EXPECT_EQ(page.At(40, 40), kRed);
    EXPECT_EQ(page.At(100, 40), kYellow) << "This is on the next slide.";
    EXPECT_EQ(page.At(100, 100), kYellow) << "Nobody has written a title.";
    EXPECT_EQ(page.At(40, 160), kBlue);
    EXPECT_EQ(page.At(100, 160), kGreen);
    EXPECT_EQ(page.At(160, 160), kYellow) << "This slide has no number.";
    EXPECT_EQ(page.At(160, 40), kYellow) << "In a master, it only shows where a title would be.";
}

TEST(OpenDocument, ChartsAreDocumentsInDocuments)
{
    const std::string row = "<table:table-row>";
    const auto makeNumber = [](int number) {
        return std::format(R"(<table:table-cell office:value-type="float" office:value="{}"/>)", number);
    };
    const std::string name = "<table:table-cell><text:p>name</text:p></table:table-cell>";
    const std::string chart =
        "<office:document-content><office:automatic-styles>" +
        MakeStyle("chart", "one", R"(<style:graphic-properties draw:fill-color="#ff0000"/>)") +
        MakeStyle("chart", "two", R"(<style:graphic-properties draw:fill-color="#0000ff"/>)") +
        MakeStyle("chart", "axis",
                  R"(<style:chart-properties chart:display-label="false" chart:minimum="0" chart:maximum="4"/>)") +
        R"(</office:automatic-styles><office:body><office:chart><chart:chart chart:class="chart:bar"><chart:plot-area>)"
        R"(<chart:axis chart:dimension="x" chart:style-name="axis"/>)"
        R"(<chart:axis chart:dimension="y" chart:style-name="axis"/>)"
        R"(<chart:series chart:style-name="one" chart:values-cell-range-address="local-table.$C$2:.$C$2"/>)"
        R"(<chart:series chart:style-name="two" chart:values-cell-range-address="local-table.$B$2:.$B$2"/>)"
        "</chart:plot-area>"
        R"(<table:table table:name="local-table"><table:table-header-rows>)" +
        row + name + name + name + "</table:table-row></table:table-header-rows><table:table-rows>" + row + name +
        makeNumber(1) + makeNumber(4) +
        "</table:table-row></table:table-rows></table:table></chart:chart></office:chart></office:body>" +
        "</office:document-content>";
    const Page page(Write("drawing", {.body = R"(<draw:page draw:master-page-name="Standard"><draw:frame )" +
                                              MakePlace(0, 0, 200, 200) +
                                              R"(><draw:object xlink:href="./Object 1"/></draw:frame></draw:page>)",
                                      .files = {{"Object 1/content.xml", chart}}}),
                    200);
    EXPECT_TRUE(page.Has(kRed, 40, 40, 100, 60)) << "It is as high as possible.";
    EXPECT_TRUE(page.Has(kBlue, 100, 150, 180, 170));
    EXPECT_FALSE(page.Has(kBlue, 0, 0, 200, 120)) << "This one only has a quarter of it.";
}

// --- The picture in the document ------------------------------------------------------------------------------------

// Says when all files in an archive, or only one of them, have been changed.
void SetTime(std::string& archive, uint16_t date, const std::string& only = "")
{
    for (size_t place = archive.find("PK\1\2"); place != archive.npos; place = archive.find("PK\1\2", place + 1))
    {
        if (only.empty() || archive.compare(place + 46, only.size(), only) == 0)
        {
            archive.replace(place + 14, sizeof(date), Bytes(date));
        }
    }
}

TEST(OpenDocument, OnlyNewPicturesCount)
{
    constexpr uint16_t kDay = 46 << 9 | 12 << 5 | 31; // the last one of 2026
    std::string file =
        Write("text", {.body = MakeParagraph("one"),
                       .automatic = MakeParagraphStyle("one", R"(fo:background-color="#ff0000")"),
                       .files = {{"Thumbnails/thumbnail.png", MakePng(std::vector<uint32_t>(100, kBlue))}}});
    const auto colorOf = [](const std::string& data, int size) {
        const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(data).get()), nullptr, size);
        THROW_HR_IF_NULL(E_FAIL, reader);
        const lc::Picture picture = reader->Decode(size);
        const uint8_t* const pixel =
            &picture.pixels[size_t{4} * (picture.height / 8 * picture.width + picture.width / 2)];
        return static_cast<uint32_t>(pixel[2] << 16 | pixel[1] << 8 | pixel[0]);
    };
    SetTime(file, kDay);
    EXPECT_EQ(colorOf(file, 100), kBlue);
    EXPECT_EQ(colorOf(file, 200), kRed) << "It would be too small.";
    SetTime(file, kDay + 1, "content.xml");
    EXPECT_EQ(colorOf(file, 100), kRed) << "Somebody has changed the text after that.";
}

// --- Other ways to write the same -----------------------------------------------------------------------------------

TEST(OpenDocument, EverythingCanBeInASingleText)
{
    const std::string picture =
        "<draw:image><office:binary-data>" + EncodeBase64(MakePng(kRed)) + "</office:binary-data></draw:image>";
    const Page page(
        R"(<?xml version="1.0" encoding="UTF-8"?>)"
        R"(<office:document office:mimetype="application/vnd.oasis.opendocument.text">)"
        R"(<office:automatic-styles><style:page-layout style:name="paper"><style:page-layout-properties )"
        R"(fo:page-width="200pt" fo:page-height="200pt" fo:margin="20pt"/></style:page-layout>)" +
            MakeParagraphStyle("line", R"(fo:background-color="#0000ff")") +
            R"(</office:automatic-styles><office:master-styles><style:master-page style:name="Standard" )"
            R"(style:page-layout-name="paper"/></office:master-styles><office:body><office:text>)" +
            MakeParagraph("line") +
            MakeParagraph("", R"(<draw:frame text:anchor-type="as-char" svg:width="40pt" svg:height="30pt">)" +
                                  picture + "</draw:frame>") +
            "</office:text></office:body></office:document>",
        200);
    EXPECT_EQ(page.At(100, 25), kBlue);
    EXPECT_EQ(page.At(40, 45), kRed);
}

TEST(OpenDocument, TheFirstVersionHasOtherNames)
{
    // In OpenOffice.org 1, a style had only one group for everything, and nothing had a frame around it.
    const auto makeStyle = [](const std::string& family, const std::string& name, const std::string& attributes) {
        return MakeStyle(family, name, "<style:properties " + attributes + "/>");
    };
    const std::string content =
        R"(<office:document-content office:class="text"><office:automatic-styles>)" +
        makeStyle("paragraph", "line", R"(fo:line-height="10pt" fo:font-size="5pt" fo:background-color="#ff0000")") +
        makeStyle("text", "yellow", R"(fo:background-color="#ffff00" style:text-crossing-out="none")") +
        makeStyle("graphics", "box", R"(draw:fill="solid" draw:fill-color="#0000ff" draw:stroke="none")") +
        R"(<text:list-style style:name="list"><text:list-level-style-number text:level="1" text:style-name="yellow" )"
        R"(style:num-format="1"><style:properties text:space-before="0.5inch" text:min-label-width="20pt"/>)"
        "</text:list-level-style-number></text:list-style></office:automatic-styles><office:body>" +
        MakeParagraph("line") + R"(<text:ordered-list text:style-name="list"><text:list-item>)" +
        MakeParagraph("line") + "</text:list-item></text:ordered-list>" +
        MakeParagraph("", R"(<draw:text-box draw:style-name="box" text:anchor-type="as-char" svg:width="0.5inch" )"
                          R"(svg:height="30pt"/>)") +
        "</office:body></office:document-content>";
    const Page page(
        MakeArchive({
            {"content.xml", content},
            {"styles.xml", R"(<office:document-styles><office:automatic-styles><style:page-master style:name="paper">)"
                           R"(<style:properties fo:page-width="200pt" fo:page-height="200pt" fo:margin="20pt"/>)"
                           R"(</style:page-master></office:automatic-styles><office:master-styles><style:master-page )"
                           R"(style:name="Standard" style:page-master-name="paper"/></office:master-styles>)"
                           "</office:document-styles>"},
            {"META-INF/manifest.xml", "<manifest:manifest/>"},
        }),
        200);
    EXPECT_EQ(page.At(100, 25), kRed);
    EXPECT_EQ(page.At(40, 35), kWhite) << "Half an inch is free, and then comes the number.";
    EXPECT_EQ(page.At(70, 35), kYellow);
    EXPECT_EQ(page.At(100, 35), kRed);
    EXPECT_EQ(page.At(40, 60), kBlue);
    EXPECT_EQ(page.At(60, 60), kWhite);
}

TEST(OpenDocument, DocumentsMayBeDamaged)
{
    const std::string text =
        Write("text", {.body = MakeParagraph("one", MakeSpan("red", "word")) +
                               R"(<table:table><table:table-column/><table:table-row>)" +
                               R"(<table:table-cell table:number-columns-spanned="3">)" + MakeParagraph("one") +
                               "</table:table-cell></table:table-row></table:table>",
                       .automatic = MakeParagraphStyle("one", R"(fo:background-color="#ff0000")") + kMarkers});
    const std::string drawing = Write(
        "drawing",
        {.body = R"(<draw:page draw:master-page-name="Standard"><draw:custom-shape draw:style-name="red" )" +
                 MakePlace(50, 50, 100, 100) +
                 R"(><draw:enhanced-geometry svg:viewBox="0 0 10 10" draw:enhanced-path="M 0 ?f0 L ?f0 ?f1 Z N">)" +
                 R"(<draw:equation draw:name="f0" draw:formula="?f1 +1"/>)" +
                 R"=(<draw:equation draw:name="f1" draw:formula="?f0 /($0 -2)"/>)=" +
                 "</draw:enhanced-geometry></draw:custom-shape></draw:page>",
         .automatic = kFills});
    EXPECT_NO_THROW(Page(drawing, 200)) << "The formulas need each other.";
    const std::string lost = R"(<draw:frame text:anchor-type="as-char" svg:width="40pt" svg:height="30pt">)"
                             R"(<draw:image xlink:href="Pictures/one.png"/></draw:frame>)";
    const Page page = ShowText({.body = lost, .files = {{"Pictures/one.png", MakePng(kRed)}}});
    EXPECT_EQ(page.At(40, 35), kRed) << "It is like a letter, but there is no paragraph around it.";
    for (const std::string& whole : {text, drawing})
    {
        for (size_t place = whole.find("content.xml"); place + 1 < whole.size(); place += 41)
        {
            std::string damaged = whole;
            damaged[place] = static_cast<char>(damaged[place] ^ 0x15);
            try
            {
                Page(damaged, 200);
            }
            catch (const wil::ResultException&) // It must only not do anything worse.
            {
            }
        }
    }
}

} // namespace
} // namespace lctest
