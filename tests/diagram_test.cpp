// Drawings of Visio. The tests write small ones with a few shapes that have a colour. All lengths are inches, and
// everything is measured from below, as Visio does.

#include "pch.h"

#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

#include <format>

namespace lctest
{
namespace
{

using namespace std::string_literals;

using Cells = std::vector<std::pair<std::string, std::string>>;

std::string MakeCells(const Cells& cells)
{
    std::string text;
    for (const auto& [name, value] : cells)
    {
        text += std::format(R"(<Cell N="{}" V="{}"/>)", name, value);
    }
    return text;
}

struct Row
{
    std::string kind;
    Cells cells;
};

std::string MakeGeometry(const std::vector<Row>& rows, const Cells& cells = {})
{
    std::string text = R"(<Section N="Geometry" IX="0">)" + MakeCells(cells);
    int number = 0;
    for (const Row& row : rows)
    {
        text += std::format(R"(<Row T="{}" IX="{}">{}</Row>)", row.kind, ++number, MakeCells(row.cells));
    }
    return text + "</Section>";
}

Row Step(const std::string& kind, double x, double y)
{
    return {kind, {{"X", std::format("{}", x)}, {"Y", std::format("{}", y)}}};
}

const std::string kRectangle = MakeGeometry({Step("RelMoveTo", 0, 0), Step("RelLineTo", 1, 0), Step("RelLineTo", 1, 1),
                                             Step("RelLineTo", 0, 1), Step("RelLineTo", 0, 0)});

struct Place
{
    double x = 0; // of its middle
    double y = 0;
    double width = 1;
    double height = 1;
};

Cells ToCells(const Place& place)
{
    const auto write = [](double number) { return std::format("{}", number); };
    return {{"PinX", write(place.x)},
            {"PinY", write(place.y)},
            {"Width", write(place.width)},
            {"Height", write(place.height)},
            {"LocPinX", write(place.width / 2)},
            {"LocPinY", write(place.height / 2)}};
}

// The number may come with other attributes behind it.
std::string MakeShape(const std::string& number, const Place& place, const Cells& cells, const std::string& more)
{
    return std::format(R"(<Shape ID="{}" Type="Shape">)", number) + MakeCells(ToCells(place)) + MakeCells(cells) +
           more + "</Shape>";
}

std::string MakeBox(const Place& place, const std::string& color, const Cells& cells = {})
{
    Cells all = {{"FillForegnd", color}, {"LinePattern", "0"}};
    all.insert(all.end(), cells.begin(), cells.end());
    return MakeShape("1", place, all, kRectangle);
}

struct Drawing
{
    std::string shapes;
    std::string masters; // of the only one, which has the number 7
    std::string styles;
    std::string sheet;  // more about the page
    std::string behind; // shapes on another page
    std::string theme;
};

std::string MakeList(const std::vector<std::pair<std::string, std::string>>& files)
{
    std::string text = "<Relationships>";
    int number = 0;
    for (const auto& [kind, name] : files)
    {
        text += std::format(R"(<Relationship Id="r{}" Type="http://schemas/{}" Target="{}"/>)", ++number, kind, name);
    }
    return text + "</Relationships>";
}

// A page with 10 by 10 inches. A line around it that nobody sees says how large the picture is: they end where their
// shapes do, and there is a bit of space around all of them.
constexpr double kSize = 10;
constexpr double kMargin = kSize / 30;

std::string Write(const Drawing& drawing)
{
    const auto makePage = [](const std::string& about, const std::string& cells, const std::string& relation) {
        return std::format(R"(<Page {}><PageSheet>)", about) +
               MakeCells({{"PageWidth", std::format("{}", kSize)}, {"PageHeight", std::format("{}", kSize)}}) + cells +
               R"(</PageSheet><Rel r:id=")" + relation + R"("/></Page>)";
    };
    const auto makeShapes = [](const std::string& name, const std::string& shapes) {
        return "<" + name + "><Shapes>" + shapes + "</Shapes></" + name + ">";
    };
    const std::string frame = MakeBox({kSize / 2, kSize / 2, kSize, kSize}, "#ffffff");
    return MakeArchive({
        {"visio/document.xml", "<VisioDocument><StyleSheets>" + drawing.styles + "</StyleSheets></VisioDocument>"},
        {"visio/_rels/document.xml.rels",
         MakeList({{"pages", "pages/pages.xml"}, {"masters", "masters/masters.xml"}, {"theme", "theme/theme1.xml"}})},
        {"visio/pages/pages.xml", "<Pages>" + makePage(R"(ID="4" Background="1")", "", "r2") +
                                      makePage(R"(ID="0" BackPage="4")", drawing.sheet, "r1") + "</Pages>"},
        {"visio/pages/_rels/pages.xml.rels", MakeList({{"page", "page1.xml"}, {"page", "page2.xml"}})},
        {"visio/pages/page1.xml", makeShapes("PageContents", drawing.shapes)},
        {"visio/pages/page2.xml", makeShapes("PageContents", frame + drawing.behind)},
        {"visio/masters/masters.xml", R"(<Masters><Master ID="7"><Rel r:id="r1"/></Master></Masters>)"},
        {"visio/masters/_rels/masters.xml.rels", MakeList({{"master", "master1.xml"}})},
        {"visio/masters/master1.xml", makeShapes("MasterContents", drawing.masters)},
        {"visio/theme/theme1.xml", drawing.theme},
    });
}

class Sheet
{
public:
    explicit Sheet(const Drawing& drawing) : m_page(Write(drawing), static_cast<float>(kSize + 2 * kMargin)) {}

    uint32_t At(double x, double y) const
    {
        return m_page.At(static_cast<float>(x + kMargin), static_cast<float>(kSize - y + kMargin));
    }
    bool Has(uint32_t color) const
    {
        return m_page.Has(color, 0, 0, static_cast<float>(kSize), static_cast<float>(kSize));
    }

private:
    Page m_page;
};

const std::string kRedColor = "#ff0000";
const std::string kGreenColor = "#00ff00";
const std::string kBlueColor = "#0000ff";
const std::string kYellowColor = "#ffff00";

TEST(Diagram, ShapesHaveTheirPlace)
{
    const std::string quarterTurn = "1.5707963";
    // One that is turned around a corner, with another one in it
    const std::string group = R"(<Shape ID="5" Type="Group">)" +
                              MakeCells({{"PinX", "8"},
                                         {"PinY", "2"},
                                         {"Width", "2"},
                                         {"Height", "1"},
                                         {"LocPinX", "0"},
                                         {"LocPinY", "0"},
                                         {"Angle", quarterTurn}}) +
                              "<Shapes>" + MakeBox({1.5, 0.5}, kYellowColor) + "</Shapes></Shape>";
    const Sheet sheet({
        .shapes =
            MakeBox({2, 8, 2, 1}, kRedColor) + MakeBox({5, 8, 2, 0.5}, kGreenColor, {{"Angle", quarterTurn}}) + group,
    });
    EXPECT_EQ(sheet.At(2, 8), kRed);
    EXPECT_EQ(sheet.At(1.1, 7.6), kRed);
    EXPECT_EQ(sheet.At(2, 8.7), kWhite);
    EXPECT_EQ(sheet.At(5, 8.9), kGreen) << "It is turned around its middle.";
    EXPECT_EQ(sheet.At(5.9, 8), kWhite);
    // It goes up from the corner of the group, and a bit to the left.
    EXPECT_EQ(sheet.At(7.5, 3.5), kYellow);
    EXPECT_EQ(sheet.At(7.5, 2.5), kWhite);
    EXPECT_EQ(sheet.At(8.5, 3.5), kWhite);
}

TEST(Diagram, ShapesTakeWhatIsMissingFromTheirMaster)
{
    const std::string part = std::format(R"(<Shape ID="9">{}{}</Shape>)", MakeCells(ToCells({1, 1})),
                                         MakeCells({{"FillForegnd", kBlueColor}, {"LinePattern", "0"}}) + kRectangle);
    const auto use = [](double x, double y, const std::string& more) {
        return std::format(R"(<Shape ID="1" Master="7"><Cell N="PinX" V="{}"/><Cell N="PinY" V="{}"/>{}</Shape>)", x, y,
                           more);
    };
    const std::string parts = R"(<Shapes><Shape ID="2" MasterShape="9"/></Shapes>)";
    const Drawing drawing = {
        .shapes = use(3, 8, "") +
                  use(6, 8, MakeCells({{"FillForegnd", kGreenColor}, {"Width", "0.5"}, {"LocPinX", "0.25"}})) +
                  use(3, 3, MakeGeometry({{"RelLineTo", {}}, {"RelLineTo", {{"X", "0.5"}}}})) +
                  use(6, 3, MakeCells({{"DisplayMode", "1"}}) + parts) + use(9, 3, parts),
        .masters = MakeShape("6", {0, 0, 2, 2}, {{"FillForegnd", kRedColor}, {"LinePattern", "0"}},
                             kRectangle + "<Shapes>" + part + "</Shapes>"),
    };
    const Sheet sheet(drawing);
    EXPECT_EQ(sheet.At(3, 8), kRed);
    EXPECT_EQ(sheet.At(3.9, 8.9), kRed);
    EXPECT_EQ(sheet.At(6, 8), kGreen) << "The shape knows better.";
    EXPECT_EQ(sheet.At(6.5, 8), kWhite);
    // One of its corners is somewhere else.
    EXPECT_EQ(sheet.At(2.2, 3.5), kRed);
    EXPECT_EQ(sheet.At(3.8, 2.3), kWhite);
    // Of a group, only the parts that are mentioned are there.
    EXPECT_EQ(sheet.At(6, 3), kBlue);
    EXPECT_EQ(sheet.At(6.8, 3.8), kRed);
    EXPECT_EQ(sheet.At(9, 3), kRed) << "Usually, the group is above them.";
}

TEST(Diagram, CurvesAreRound)
{
    const auto show = [](const std::vector<Row>& rows, const Cells& cells = {}) {
        Cells all = {{"FillForegnd", kRedColor}, {"LinePattern", "0"}};
        all.insert(all.end(), cells.begin(), cells.end());
        return Sheet({.shapes = MakeShape("1", {5, 5, 4, 4}, all, MakeGeometry(rows))});
    };
    // The corners of a square are outside, and everything else is not.
    const auto expectRound = [](const Sheet& sheet, const char* what) {
        EXPECT_EQ(sheet.At(5, 5), kRed) << what;
        EXPECT_EQ(sheet.At(3.1, 5), kRed) << what;
        EXPECT_EQ(sheet.At(5, 6.9), kRed) << what;
        EXPECT_EQ(sheet.At(3.2, 6.8), kWhite) << what;
        EXPECT_EQ(sheet.At(6.8, 3.2), kWhite) << what;
    };
    expectRound(show({{"Ellipse", {{"X", "2"}, {"Y", "2"}, {"A", "4"}, {"B", "2"}, {"C", "2"}, {"D", "4"}}}}),
                "ellipse");
    // Two halves, whose bow is as long as half of the straight line
    const auto arc = [](double y) { return Row{"ArcTo", {{"X", "2"}, {"Y", std::format("{}", y)}, {"A", "2"}}}; };
    expectRound(show({Step("MoveTo", 2, 0), arc(4), arc(0)}), "arcs");
    const auto elliptical = [](double x, double y, double throughX) {
        return Row{"EllipticalArcTo",
                   {{"X", std::format("{}", x)},
                    {"Y", std::format("{}", y)},
                    {"A", std::format("{}", throughX)},
                    {"B", "2"},
                    {"C", "0"},
                    {"D", "1"}}};
    };
    expectRound(show({Step("MoveTo", 2, 0), elliptical(2, 4, 4), elliptical(2, 0, 0)}), "elliptical arcs");
    expectRound(show({Step("RelMoveTo", 0, 0), Step("RelLineTo", 1, 0), Step("RelLineTo", 1, 1),
                      Step("RelLineTo", 0, 1), Step("RelLineTo", 0, 0)},
                     {{"Rounding", "2"}}),
                "round corners");
    // A curve of the third degree, whose ends attract it as well: it begins below, and is attracted by both upper
    // corners.
    const Sheet spline = show({Step("RelMoveTo", 0, 0),
                               {"NURBSTo",
                                {{"X", "4"},
                                 {"Y", "0"},
                                 {"A", "0"},
                                 {"B", "1"},
                                 {"C", "0"},
                                 {"D", "1"},
                                 {"E", "NURBS(1, 3, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1)"}}}});
    EXPECT_EQ(spline.At(5, 5.8), kRed);
    EXPECT_EQ(spline.At(5, 6.2), kWhite) << "It only goes three quarters of the way.";
    EXPECT_EQ(spline.At(3.1, 6.5), kWhite);
}

// A theme with two variations, whose styles are: white areas, and those with the colour of the shape
constexpr const char* kTheme =
    R"(<theme><themeElements><clrScheme><dk1><srgbClr val="000000"/></dk1><lt1><srgbClr val="FFFFFF"/></lt1>)"
    R"(<accent1><srgbClr val="0000FF"/></accent1><extLst><ext><schemeID schemeEnum="40"/></ext><ext>)"
    R"(<variationClrSchemeLst><variationClrScheme><varColor1><srgbClr val="00FF00"/></varColor1></variationClrScheme>)"
    R"(<variationClrScheme><varColor1><srgbClr val="FFFF00"/></varColor1></variationClrScheme></variationClrSchemeLst>)"
    R"(</ext></extLst></clrScheme><fmtScheme><fillStyleLst><solidFill><srgbClr val="FFFFFF"/></solidFill><solidFill>)"
    R"(<schemeClr val="phClr"/></solidFill></fillStyleLst><lnStyleLst><ln w="6350"><noFill/></ln></lnStyleLst>)"
    R"(</fmtScheme><extLst><ext><variationStyleSchemeLst><variationStyleScheme><varStyle fillIdx="2" lineIdx="1"/>)"
    R"(</variationStyleScheme></variationStyleSchemeLst></ext></extLst></themeElements></theme>)";

TEST(Diagram, ColorsComeFromManyPlaces)
{
    // Everything that says nothing looks like the first style. The second one is based on it.
    const std::string styles = R"(<StyleSheet ID="0">)" + MakeCells({{"FillForegnd", "2"}, {"LinePattern", "0"}}) +
                               R"(</StyleSheet><StyleSheet ID="3" FillStyle="0">)" +
                               MakeCells({{"FillForegnd", "Themed"}}) + "</StyleSheet>";
    const auto makeShape = [](double x, const std::string& about, const Cells& cells) {
        return "<Shape " + about + ">" + MakeCells(ToCells({x, 5})) + MakeCells(cells) + kRectangle + "</Shape>";
    };
    const std::string shapes = makeShape(2, R"(FillStyle="3" LineStyle="0")", {}) +
                               makeShape(4, R"(FillStyle="3" LineStyle="0")", {{"FillForegnd", "4"}}) +
                               makeShape(6, R"(FillStyle="3" LineStyle="0")", {{"QuickStyleFillColor", "2"}}) +
                               makeShape(8, R"(FillStyle="3" LineStyle="0")", {{"QuickStyleFillMatrix", "1"}});
    const Sheet without({.shapes = shapes, .styles = styles, .theme = kTheme});
    EXPECT_EQ(without.At(2, 5), kRed) << "The page has no theme.";
    EXPECT_EQ(without.At(4, 5), kBlue) << "one of the usual colours";
    EXPECT_EQ(without.At(6, 5), kRed);

    const std::string number = MakeCells({{"ColorSchemeIndex", "40"}});
    const Sheet with({.shapes = shapes, .styles = styles, .sheet = number, .theme = kTheme});
    EXPECT_EQ(with.At(2, 5), kGreen);
    EXPECT_EQ(with.At(4, 5), kBlue) << "The shape does not leave it to the theme.";
    EXPECT_EQ(with.At(6, 5), kBlue) << "the first accent";
    EXPECT_EQ(with.At(8, 5), kWhite) << "Here, the areas are white.";
    const Sheet varied({.shapes = shapes,
                        .styles = styles,
                        .sheet = number + MakeCells({{"VariationColorIndex", "1"}}),
                        .theme = kTheme});
    EXPECT_EQ(varied.At(2, 5), kYellow);
}

TEST(Diagram, TextsHaveAPlaceOfTheirOwn)
{
    // The colour behind the letters tells where they are.
    const std::string size = R"(<Section N="Character"><Row IX="0"><Cell N="Size" V="0.5"/></Row></Section>)";
    const auto makeText = [&](double x, const Cells& cells, const std::string& more = "") {
        Cells all = {{"TextBkgnd", kYellowColor}, {"LinePattern", "0"}, {"FillPattern", "0"}};
        all.insert(all.end(), cells.begin(), cells.end());
        return MakeShape("1", {x, 5, 3, 3}, all, size + more + "<Text><cp IX=\"0\"/>ABC</Text>");
    };
    const std::string left = R"(<Section N="Paragraph"><Row IX="0"><Cell N="HorzAlign" V="0"/></Row></Section>)";
    const Sheet usual({.shapes = makeText(2, {})});
    EXPECT_TRUE(usual.Has(kYellow));
    EXPECT_EQ(usual.At(2, 5.2), kYellow) << "It is in the middle.";
    EXPECT_EQ(usual.At(2, 6.3), kWhite);
    const Sheet above({.shapes = makeText(2, {{"VerticalAlign", "0"}})});
    EXPECT_EQ(above.At(2, 5), kWhite);
    EXPECT_TRUE(above.Has(kYellow));
    const Sheet moved({.shapes = makeText(2, {{"TxtPinX", "6"}, {"TxtPinY", "4"}})});
    EXPECT_EQ(moved.At(2, 5), kWhite);
    EXPECT_EQ(moved.At(6.5, 7.6), kYellow);
    const Sheet hidden({.shapes = makeText(2, {{"HideText", "1"}}) + makeText(8, {}, left)});
    EXPECT_EQ(hidden.At(2, 5.2), kWhite);
}

TEST(Diagram, SomeShapesAreOnOtherPagesOrLayers)
{
    const std::string layers = R"(<Section N="Layer"><Row IX="0"><Cell N="Visible" V="1"/></Row><Row IX="1">)"
                               R"(<Cell N="Visible" V="0"/></Row></Section>)";
    const Sheet sheet({
        .shapes = MakeBox({2, 5}, kRedColor, {{"LayerMember", "0"}}) +
                  MakeBox({4, 5}, kRedColor, {{"LayerMember", "1"}}) +
                  MakeBox({6, 5}, kRedColor, {{"LayerMember", "1;0"}}) + MakeBox({8, 5}, kRedColor),
        .sheet = layers,
        .behind = MakeBox({8, 5, 2, 2}, kGreenColor),
    });
    EXPECT_EQ(sheet.At(2, 5), kRed);
    EXPECT_EQ(sheet.At(4, 5), kWhite);
    EXPECT_EQ(sheet.At(6, 5), kRed) << "One of both is enough.";
    EXPECT_EQ(sheet.At(8, 5), kRed);
    EXPECT_EQ(sheet.At(8.8, 5.8), kGreen) << "The other page is behind this one.";
}

TEST(Diagram, ThePictureEndsWithTheShapes)
{
    std::string file = Write({.shapes = MakeBox({9, 9, 1, 0.5}, kRedColor)});
    // Without the frame that is usually there
    const std::string frame = R"(Background="1")";
    file.replace(file.find(frame), frame.size(), R"(Background="2")");
    const std::string behind = R"(BackPage="4")";
    file.replace(file.find(behind), behind.size(), R"(BackPage="9")");
    const std::string first = R"(<Page ID="4")";
    file.replace(file.find(first), first.size(), R"(<Xage ID="4")");
    const float width = 1 + 2 / 30.0f;
    const Page page(file, width);
    EXPECT_NEAR(page.Height(), 0.5f + 2 / 30.0f, 0.01f);
    EXPECT_EQ(page.At(width / 2, page.Height() / 2), kRed);
    EXPECT_EQ(page.At(0.02f, 0.02f), kWhite);
}

TEST(Diagram, DocumentsMayBeDamaged)
{
    const std::string file = Write({.shapes = MakeBox({5, 5}, kRedColor), .theme = kTheme});
    EXPECT_NO_THROW(Page(file, 10));
    for (size_t place = file.find("visio/pages/page1.xml"); place + 1 < file.size(); place += 97)
    {
        std::string damaged = file;
        damaged[place] = static_cast<char>(damaged[place] ^ 0x15);
        try
        {
            Page(damaged, 10);
        }
        catch (const wil::ResultException&) // It must only not do anything worse.
        {
        }
    }
}

} // namespace
} // namespace lctest
