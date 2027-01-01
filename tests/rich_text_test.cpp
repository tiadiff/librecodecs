// Texts in the Rich Text Format, and the shapes that can be in them. Old documents of Office describe shapes in the
// same way, but with numbers instead of names.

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

// A page with 200 by 200 points, and 20 points around the text. The colours 1 to 4 are red, green, blue and yellow.
std::string Write(const std::string& text)
{
    return R"({\rtf1\ansi\ansicpg1252\deff0{\fonttbl{\f0\fswiss Arial;}{\f1\fcharset204 Arial;}}{\colortbl;)"
           R"(\red255\green0\blue0;\red0\green255\blue0;\red0\green0\blue255;\red255\green255\blue0;}{\info{\title x}})"
           R"(\paperw4000\paperh4000\margl400\margr400\margt400\margb400\headery100\footery100 )" +
           text + "}";
}

Page Show(const std::string& text)
{
    return Page(Write(text), 200);
}

// Every line is 10 points high, and has small letters.
std::string Line(const std::string& properties, const std::string& text = "")
{
    return R"(\pard\plain\fs10\sl-200\slmult0)" + properties + " " + text + "\\par\n";
}

std::string Marked(int color, const std::string& text)
{
    return std::format(R"({{\highlight{} {}}})", color, text);
}

std::string ToHex(const std::string& data)
{
    std::string text;
    for (const char byte : data)
    {
        text += std::format("{:02x}", static_cast<uint8_t>(byte));
    }
    return text;
}

TEST(RichText, ParagraphsHaveTheirPlace)
{
    const Page page = Show(Line(R"(\cbpat1\li600\ri800)") + Line(R"(\cbpat2\sb200)") + Line(R"(\cbpat3)") +
                           Line(R"(\cbpat1\shading5000\cfpat3)"));
    EXPECT_EQ(page.At(100, 25), kRed);
    EXPECT_EQ(page.At(45, 25), kWhite) << "It begins 30 points farther to the right.";
    EXPECT_EQ(page.At(145, 25), kWhite);
    EXPECT_EQ(page.At(100, 35), kWhite);
    EXPECT_EQ(page.At(100, 45), kGreen);
    EXPECT_EQ(page.At(100, 55), kBlue);
    EXPECT_EQ(page.At(100, 65), 0x880088u) << "a half of both colours";
    EXPECT_EQ(page.At(100, 75), kWhite);
}

TEST(RichText, LettersCanBeWrittenInSeveralWays)
{
    // How far the colour goes tells how wide the letters are.
    const auto widthOf = [](const std::string& text) {
        const Page page = Show(Line("", Marked(1, text)));
        float y = 30; // It has to be below the letters, but not below the colour.
        while (y > 20 && page.At(20.5f, y) != kRed)
        {
            y -= 0.25f;
        }
        float width = 0;
        while (width < 160 && page.At(20.5f + width, y) == kRed)
        {
            width += 0.25f;
        }
        return width;
    };
    const float word = widthOf("WAW");
    EXPECT_GT(word, 5);
    EXPECT_EQ(widthOf(R"(W\'41W)"), word);
    EXPECT_EQ(widthOf(R"(W\u65?W)"), word) << "The letter behind it is for old programs.";
    EXPECT_EQ(widthOf(R"(W{\uc2 \u65??}W)"), word);
    EXPECT_EQ(widthOf(R"(W{\uc0 \u65 }W)"), word);
    EXPECT_EQ(widthOf("W\nA\r\nW"), word);
    EXPECT_EQ(widthOf(R"(W{\*\new secret{\b x}}AW)"), word) << "It says that not everybody has to know it.";
    EXPECT_EQ(widthOf(R"(W{\v secret}AW)"), word);
    EXPECT_EQ(widthOf(R"(W{\field{\*\fldinst PAGE}{\fldrslt 7}}W)"), widthOf("W1W")) << "It is the first page.";
    EXPECT_EQ(widthOf(R"({\field{\*\fldinst HYPERLINK "x"}{\fldrslt WAW}})"), word);
    EXPECT_NE(widthOf(R"({\f1 \'d8})"), widthOf(R"({\f0 \'d8})")) << "The font says which letters the bytes mean.";
    EXPECT_GT(widthOf(R"({\fs20 WAW})"), 1.8f * word);
}

TEST(RichText, TabsAndSidesMoveLetters)
{
    const std::string text = Marked(4, "word");
    EXPECT_EQ(Show(Line(R"(\qc)", text)).At(100, 25), kYellow);
    EXPECT_EQ(Show(Line(R"(\qr)", text)).At(179, 25), kYellow);
    EXPECT_EQ(Show(Line(R"(\li1600\fi-400)", text)).At(81, 25), kYellow);
    const Page page = Show(Line(R"(\tqr\tx2000\tx2600)", R"(\tab )" + text + R"(\tab )" + Marked(1, "b")));
    EXPECT_EQ(page.At(119, 25), kYellow);
    EXPECT_EQ(page.At(125, 25), kWhite);
    EXPECT_TRUE(page.Has(kRed, 150, 20, 152, 30));
}

TEST(RichText, RowsSayWhereTheirCellsAre)
{
    const std::string cell = R"(\pard\plain\fs10\intbl\sl-200\slmult0 \cell )";
    const Page page = Show(R"(\trowd\trgaph0\trleft200\clcbpat1\cellx1000\clcbpat2\cellx2000)" + cell + cell +
                           R"(\row )" + R"(\trowd\trgaph0\trrh400\clmgf\clcbpat3\cellx1000\clmrg\cellx2000)" + cell +
                           cell + R"(\row )" + Line(R"(\cbpat4)"));
    EXPECT_EQ(page.At(25, 25), kWhite);
    EXPECT_EQ(page.At(45, 25), kRed);
    EXPECT_EQ(page.At(95, 25), kGreen);
    EXPECT_EQ(page.At(125, 25), kWhite);
    EXPECT_EQ(page.At(25, 45), kBlue);
    EXPECT_EQ(page.At(110, 45), kBlue) << "Both of them are one.";
    EXPECT_EQ(page.At(100, 55), kYellow);
}

TEST(RichText, TablesCanBeInTables)
{
    const Page page =
        Show(R"(\trowd\trgaph0\clcbpat4\cellx3000\pard\plain\fs10\intbl\itap2\sl-200\slmult0 \nestcell \nestcell )"
             R"({\*\nesttableprops\trowd\trgaph0\clcbpat3\cellx1000\clcbpat1\cellx1600\nestrow})"
             R"({\nonesttables\par}\pard\plain\fs10\intbl\itap1\sl-200\slmult0 \cell\row )" +
             Line(R"(\cbpat2)"));
    EXPECT_EQ(page.At(45, 25), kBlue);
    EXPECT_EQ(page.At(85, 25), kRed);
    EXPECT_EQ(page.At(130, 25), kYellow) << "the cell around it";
    EXPECT_EQ(page.At(45, 35), kYellow) << "the line below it";
    EXPECT_EQ(page.At(45, 45), kGreen);
}

TEST(RichText, OnlyTheFirstPageIsSeen)
{
    const std::string red = Line(R"(\cbpat1)");
    const std::string green = Line(R"(\cbpat2)");
    EXPECT_FALSE(Show(red + R"(\page )" + green).Has(kGreen, 0, 0, 200, 200));
    EXPECT_FALSE(Show(red + R"(\sect\sectd )" + green).Has(kGreen, 0, 0, 200, 200));
    EXPECT_FALSE(Show(red + Line(R"(\pagebb\cbpat2)")).Has(kGreen, 0, 0, 200, 200));
    // This section goes on with two columns, and has other edges.
    const Page page = Show(red + R"(\sect\sectd\sbknone\cols2\colsx400\marglsxn800\margrsxn800 )" + green);
    EXPECT_EQ(page.At(30, 25), kRed);
    EXPECT_EQ(page.At(30, 35), kWhite);
    EXPECT_EQ(page.At(60, 35), kGreen);
    EXPECT_EQ(page.At(95, 35), kWhite);
}

TEST(RichText, SomethingCanBeAboveAndBelowTheText)
{
    const std::string text = Line(R"(\cbpat3)");
    const std::string beside = R"({\header )" + Line(R"(\cbpat1)") + R"(}{\footer )" + Line(R"(\cbpat2)") + "}";
    const Page page = Show(beside + text);
    EXPECT_EQ(page.At(100, 10), kRed);
    EXPECT_EQ(page.At(100, 190), kGreen);
    EXPECT_EQ(page.At(100, 25), kBlue);
    EXPECT_FALSE(Show(R"(\sectd\titlepg )" + beside + text).Has(kRed, 0, 0, 200, 200))
        << "The first page is different.";
    EXPECT_EQ(Show(R"(\sectd\headery100\titlepg {\headerf )" + Line(R"(\cbpat4)") + "}" + beside + text).At(100, 10),
              kYellow);
    // Notes are at the end of the page.
    const Page notes = Show(Line("", R"(word{\super\chftn}{\footnote )" + Line("", Marked(1, "note")) + "}"));
    EXPECT_TRUE(notes.Has(kRed, 20, 160, 60, 180));
    EXPECT_FALSE(notes.Has(kRed, 0, 0, 200, 160));
}

TEST(RichText, FramesHaveAPlaceOfTheirOwn)
{
    const Page page = Show(Line(R"(\phpg\pvpg\posx2000\posy2000\absw1000\absh-600\cbpat1)") + Line(R"(\cbpat2)"));
    EXPECT_EQ(page.At(105, 105), kRed);
    EXPECT_EQ(page.At(145, 105), kRed);
    EXPECT_EQ(page.At(95, 105), kWhite);
    EXPECT_EQ(page.At(100, 25), kGreen) << "The text does not know about it.";
}

TEST(RichText, PicturesAreBetweenTheLetters)
{
    const std::string picture = ToHex(MakePng({kRed, kBlue}));
    const Page page = Show(R"(\pard\plain {\*\shppict{\pict\pngblip\picwgoal1000\pichgoal400 )" + picture +
                           R"(}}{\nonshppict{\pict\pngblip\picwgoal1000\pichgoal400 )" + picture + R"(}}\par )");
    EXPECT_EQ(page.At(25, 30), kRed);
    EXPECT_EQ(page.At(65, 30), kBlue);
    EXPECT_EQ(page.At(75, 30), kWhite) << "The second one is for other programs.";
    // Only its right half
    const Page half =
        Show(R"(\pard\plain {\pict\pngblip\picwgoal1000\pichgoal400\piccropl500 )" + picture + R"(}\par )");
    EXPECT_EQ(half.At(40, 30), kBlue);
    EXPECT_EQ(half.At(50, 30), kWhite);
}

// --- Shapes ---------------------------------------------------------------------------------------------------------

// Without a line around it
std::string MakeShape(const std::string& values, const std::string& inside = "",
                      const std::string& place = R"(\shpleft400\shptop400\shpright1400\shpbottom1400)")
{
    return R"({\shp{\*\shpinst)" + place + R"(\shpbxpage\shpbypage\shpwr3{\sp{\sn fLine}{\sv 0}})" + values + inside +
           R"(}{\shprslt\par old}})";
}

std::string Value(const std::string& name, const std::string& value)
{
    return R"({\sp{\sn )" + name + R"(}{\sv )" + value + "}}";
}

// In shapes, colours are numbers with the red part at the end.
const std::string kFillRed = Value("fillColor", "255");

Page ShowShape(const std::string& shape)
{
    return Show(Line("", shape + "text"));
}

TEST(RichText, ShapesHaveOutlines)
{
    const Page square = ShowShape(MakeShape(Value("shapeType", "1") + kFillRed));
    EXPECT_EQ(square.At(22, 22), kRed);
    EXPECT_EQ(square.At(68, 68), kRed);
    EXPECT_EQ(square.At(75, 45), kWhite);
    const Page ellipse = ShowShape(MakeShape(Value("shapeType", "3") + kFillRed));
    EXPECT_EQ(ellipse.At(24, 24), kWhite);
    EXPECT_EQ(ellipse.At(45, 22), kRed);
    // A square on one of its corners is higher than its place.
    const Page turned = ShowShape(MakeShape(Value("shapeType", "1") + Value("rotation", "2949120") + kFillRed));
    EXPECT_EQ(turned.At(24, 24), kWhite);
    EXPECT_EQ(turned.At(45, 14), kRed);
    // Its numbers are places in a square with 21600 units. The tip begins in the middle, and the shaft is thin.
    const std::string arrow = Value("shapeType", "13") + Value("adjustValue", "10800") + Value("adjust2Value", "8640");
    const Page right = ShowShape(MakeShape(arrow + kFillRed));
    EXPECT_EQ(right.At(22, 45), kRed);
    EXPECT_EQ(right.At(22, 37), kWhite);
    EXPECT_EQ(right.At(47, 24), kRed);
    EXPECT_EQ(right.At(68, 24), kWhite);
    EXPECT_EQ(ShowShape(MakeShape(arrow + kFillRed + Value("fFlipH", "1"))).At(43, 24), kRed);
    // What somebody has drawn: a triangle, whose corners are in a square with 100 units
    const std::string drawn = Value("geoRight", "100") + Value("geoBottom", "100") +
                              Value("pVerticies", "8;3;(0,0);(100,0);(0,100)") +
                              Value("pSegmentInfo", "2;5;16384;1;1;24577;32768");
    const Page triangle = ShowShape(MakeShape(Value("shapeType", "0") + drawn + kFillRed));
    EXPECT_EQ(triangle.At(30, 30), kRed);
    EXPECT_EQ(triangle.At(60, 60), kWhite);
}

TEST(RichText, ShapesHaveColours)
{
    const std::string both =
        Value("shapeType", "1") + Value("fillType", "7") + kFillRed + Value("fillBackColor", "16711680");
    // At first, the second colour is at the top. It can also be at the other end, or in the middle.
    const Page usual = ShowShape(MakeShape(both));
    EXPECT_EQ(usual.At(45, 20.5f), kBlue);
    EXPECT_EQ(usual.At(45, 69.5f), kRed);
    const Page other = ShowShape(MakeShape(both + Value("fillFocus", "100")));
    EXPECT_EQ(other.At(45, 20.5f), kRed);
    EXPECT_EQ(other.At(45, 69.5f), kBlue);
    const Page middle = ShowShape(MakeShape(both + Value("fillFocus", "50")));
    EXPECT_EQ(middle.At(45, 20.5f), kRed);
    EXPECT_EQ(middle.At(45, 45), kBlue);
    EXPECT_EQ(middle.At(45, 69.5f), kRed);
    const Page across = ShowShape(MakeShape(both + Value("fillAngle", "-5898240")));
    EXPECT_EQ(across.At(20.5f, 45), kRed);
    EXPECT_EQ(across.At(69.5f, 45), kBlue);

    EXPECT_FALSE(ShowShape(MakeShape(both + Value("fFilled", "0"))).Has(kRed, 0, 0, 200, 200));
    EXPECT_FALSE(ShowShape(MakeShape(both + Value("fHidden", "1"))).Has(kRed, 0, 0, 200, 200));
    // 16716033 is a part of the first colour, which is half as bright.
    const Page dark = ShowShape(
        MakeShape(Value("shapeType", "1") + kFillRed + Value("fillBackColor", "276824560") + Value("fillType", "7")));
    EXPECT_EQ(dark.At(45, 20.5f), 0x880000u);
    const std::string picture = R"({\pict\pngblip )" + ToHex(MakePng({kGreen, kYellow})) + "}";
    const Page painted = ShowShape(MakeShape(Value("shapeType", "75") + Value("pib", picture)));
    EXPECT_EQ(painted.At(25, 45), kGreen);
    EXPECT_EQ(painted.At(65, 45), kYellow);
}

TEST(RichText, ShapesHaveTextsAndParts)
{
    const std::string text = R"({\shptxt )" + Line("", Marked(2, "word")) + "}";
    const std::string noSpace = Value("dxTextLeft", "0") + Value("dyTextTop", "0");
    const std::string box = Value("shapeType", "202") + Value("fillColor", "65535") + noSpace;
    const Page above = ShowShape(MakeShape(box, text));
    EXPECT_EQ(above.At(20.5f, 25), kGreen);
    EXPECT_EQ(above.At(45, 45), kYellow);
    const Page below = ShowShape(MakeShape(box + Value("anchorText", "2") + Value("dyTextBottom", "0"), text));
    EXPECT_EQ(below.At(20.5f, 65), kGreen);

    // Two squares in a group, whose places mean something else there
    const auto makePart = [](int left, const std::string& color) {
        return R"({\shp{\*\shpinst)" + Value("fLine", "0") + Value("shapeType", "1") + Value("fillColor", color) +
               Value("relLeft", std::to_string(left)) + Value("relTop", "0") +
               Value("relRight", std::to_string(left + 10)) + Value("relBottom", "10") + "}}";
    };
    const Page group = ShowShape(MakeShape(Value("groupLeft", "0") + Value("groupTop", "0") +
                                               Value("groupRight", "20") + Value("groupBottom", "10"),
                                           makePart(0, "255") + makePart(10, "16711680")));
    EXPECT_EQ(group.At(25, 45), kRed);
    EXPECT_EQ(group.At(65, 45), kBlue);
}

TEST(RichText, BrokenTextsAreNoProblem)
{
    const std::string file = Write(Line(R"(\cbpat1)", "word"));
    EXPECT_EQ(Page(file.substr(0, file.size() - 1), 200).At(100, 25), kRed) << "Its end is missing.";
    EXPECT_EQ(Show(Line(R"(\cbpat1)") + R"({\pict\pngblip 0123456789abcdef0123456789})" + Line("")).At(100, 25), kRed);
    EXPECT_EQ(Show(Line(R"(\cbpat1)") + R"(\cell\row\nestrow }}})").At(100, 25), kRed);
    EXPECT_THROW(Show(""), wil::ResultException) << "There is nothing to see.";
    EXPECT_THROW(Page(Write(std::string(100'000, '{')), 200), wil::ResultException);
}

} // namespace
} // namespace lctest
