// Circuits and boards. The tests write small ones, in the way of every program, and look at the colours of a few
// places.

#include "pch.h"

#include "common/brackets.h"
#include "electronics/gerber_file.h"
#include "image/previews.h"
#include "support/made_files.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

constexpr uint32_t kWhite = 0xffffff;
constexpr uint32_t kGreen = 0x14603a; // of a board
constexpr uint32_t kCopper = 0x2a8551;
constexpr uint32_t kPad = 0xdcb865;

// What fills the drawing, up to a margin of 18 points around it
class Shown
{
public:
    // The size of everything that is drawn, in millimetres
    Shown(const std::string& file, float width, float height, const wchar_t* name = nullptr)
    {
        const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), name);
        THROW_HR_IF_NULL(E_FAIL, reader);
        m_picture = reader->Decode();
        constexpr float kLongest = 900;
        constexpr float kMargin = 18;
        const float longer = std::max(width, height);
        m_scale = (kLongest - 2 * kMargin) / longer;
        m_pixels = static_cast<float>(std::max(m_picture.width, m_picture.height)) / kLongest;
    }

    // In millimetres from the upper left corner
    uint32_t At(float x, float y) const
    {
        constexpr float kMargin = 18;
        const auto column = static_cast<size_t>((x * m_scale + kMargin) * m_pixels);
        const auto row = static_cast<size_t>((y * m_scale + kMargin) * m_pixels);
        const uint8_t* const pixel = &m_picture.pixels[4 * (row * static_cast<size_t>(m_picture.width) + column)];
        return static_cast<uint32_t>(pixel[2] << 16 | pixel[1] << 8 | pixel[0]);
    }

private:
    lc::Picture m_picture;
    float m_scale = 1;
    float m_pixels = 1;
};

TEST(Brackets, KnowWhatIsInThem)
{
    const std::string text = R"((one 2 "three \" (four" (five (at 6 -7.5) |file ( |) (five 8)))";
    const lc::Brackets root = lc::Brackets::Parse(text);
    EXPECT_EQ(root.Name(), "one");
    EXPECT_EQ(root.Count(), 2u);
    EXPECT_EQ(root.Number(0), 2);
    EXPECT_EQ(lc::FromQuotes(root[1]), L"three \" (four");
    EXPECT_EQ(root[2], "");
    EXPECT_EQ(root.Items().size(), 2u);
    EXPECT_EQ(root.Find("five").Find("at").Number(1), -7.5);
    EXPECT_EQ(root.Find("five")[0], "file ( ");
    EXPECT_TRUE(root.Find("nothing").Find("at").IsNothing());
    EXPECT_NO_THROW(lc::Brackets::Parse(std::string(100'000, '(')));
    EXPECT_NO_THROW(lc::Brackets::Parse("(a \"b"));
    EXPECT_THROW(lc::Brackets::Parse("no"), wil::ResultException);
}

// A board of 40 x 20 mm that begins at 100, 50
std::string MakeKicadBoard(const std::string& more)
{
    return R"((kicad_pcb (version 20240108)
        (gr_line (start 100 50) (end 140 50) (layer "Edge.Cuts") (stroke (width 0.1)))
        (gr_line (start 140 70) (end 140 50) (layer "Edge.Cuts") (width 0.1))
        (gr_line (start 100 70) (end 140 70) (layer "Edge.Cuts") (width 0.1))
        (gr_line (start 100 70) (end 100 50) (layer "Edge.Cuts") (width 0.1)))" +
           more + ")";
}

TEST(Board, OfKicadHasPartsAndTracks)
{
    const Shown board(MakeKicadBoard(R"(
        (gr_circle (center 135 65) (end 137 65) (layer "Edge.Cuts") (width 0.1))
        (segment (start 105 60) (end 120 60) (width 2) (layer "F.Cu"))
        (segment (start 105 64) (end 120 64) (width 2) (layer "B.Cu"))
        (zone (net 1) (layer "F.Cu") (filled_polygon (layer "F.Cu")
            (pts (xy 122 52) (xy 128 52) (xy 128 56) (xy 122 56))))
        (gr_poly (pts (xy 130 52) (xy 136 52) (xy 136 56) (xy 130 56)) (layer "F.SilkS") (width 0) (fill solid))
        (footprint "part" (layer "F.Cu") (at 105 55 90)
            (pad "1" smd rect (at -3 1 90) (size 2 1) (layers "F.Cu" "F.Mask"))
            (pad "2" thru_hole circle (at 2 0) (size 3 3) (drill 1.5) (layers "*.Cu" "*.Mask"))
            (pad "3" smd rect (at 0 8 90) (size 2 2) (layers "B.Cu" "B.Mask"))))"),
                      40, 20);
    EXPECT_EQ(board.At(2, 18), kGreen);
    EXPECT_EQ(board.At(35, 15), kWhite) << "The smaller edge is a hole.";
    EXPECT_EQ(board.At(10, 10), kCopper);
    EXPECT_EQ(board.At(10, 14), kGreen) << "That is on the other side.";
    EXPECT_EQ(board.At(25, 4), kCopper);
    EXPECT_EQ(board.At(33, 4), 0xf6f6f2u);
    // The part is turned: what was on its left is below it, and what was below it is on its right.
    EXPECT_EQ(board.At(6, 8), kPad);
    EXPECT_EQ(board.At(7.2f, 8), kGreen);
    EXPECT_EQ(board.At(5, 3), kWhite);
    EXPECT_EQ(board.At(6.1f, 3), kPad);
    EXPECT_EQ(board.At(13, 5), kGreen);
}

std::string MakeEagle(const std::string& content)
{
    return R"(<?xml version="1.0"?><!DOCTYPE eagle SYSTEM "eagle.dtd"><eagle version="9.0"><drawing>)" + content +
           "</drawing></eagle>";
}

TEST(Board, OfEagleLooksTheSame)
{
    const Shown board(MakeEagle(R"(<board><plain><wire x1="0" y1="0" x2="40" y2="0" width="0" layer="20"/>
        <wire x1="40" y1="0" x2="40" y2="20" width="0" layer="20"/>
        <wire x1="40" y1="20" x2="0" y2="20" width="0" layer="20"/>
        <wire x1="0" y1="20" x2="0" y2="0" width="0" layer="20"/><hole x="35" y="5" drill="4"/>
        <rectangle x1="30" y1="14" x2="36" y2="18" layer="21"/></plain><libraries><library name="lib"><packages>
        <package name="part"><smd name="1" x="-3" y="-1" dx="2" dy="1" layer="1"/>
        <pad name="2" x="2" y="0" drill="1.5" diameter="3"/></package></packages></library></libraries><elements>
        <element name="R1" library="lib" package="part" value="" x="5" y="15" rot="R90"/></elements><signals>
        <signal name="a"><wire x1="5" y1="10" x2="20" y2="10" width="2" layer="1"/>
        <wire x1="5" y1="6" x2="20" y2="6" width="2" layer="16"/>
        </signal></signals></board>)"),
                      40, 20);
    EXPECT_EQ(board.At(2, 18), kGreen);
    EXPECT_EQ(board.At(35, 15), kWhite);
    EXPECT_EQ(board.At(10, 10), kCopper);
    EXPECT_EQ(board.At(10, 14), kGreen);
    EXPECT_EQ(board.At(33, 4), 0xf6f6f2u);
    EXPECT_EQ(board.At(6, 8), kPad);
    EXPECT_EQ(board.At(7.2f, 8), kGreen);
    EXPECT_EQ(board.At(5, 3), kWhite);
    EXPECT_EQ(board.At(6.1f, 3), kPad);
}

TEST(Circuit, OfKicadHasPartsAndWires)
{
    // The part is one of the library with a square whose middle is at 10, 10. It is turned, so that its pin goes up.
    const Shown circuit(R"((kicad_sch (version 20231120) (lib_symbols (symbol "lib:A"
        (symbol "A_0_1" (rectangle (start -5 5) (end 5 -5) (stroke (width 1)) (fill (type background))))
        (symbol "A_1_1" (pin passive line (at 10 0 180) (length 5) (name "~") (number "1")))
        (symbol "A_2_1" (rectangle (start -9 9) (end 9 -9) (stroke (width 1)) (fill (type outline))))))
        (symbol (lib_id "lib:A") (at 10 10 90) (unit 1) (property "Reference" "A1" (at 10 10 0) (effects (hide yes))))
        (wire (pts (xy 0 20) (xy 40 20)) (stroke (width 1))) (junction (at 20 20) (diameter 0))))",
                        40, 20);
    EXPECT_EQ(circuit.At(8, 8), 0xffffc8u);
    EXPECT_EQ(circuit.At(5, 10), 0x840000u);
    EXPECT_EQ(circuit.At(10, 2.5f), 0x840000u);
    EXPECT_EQ(circuit.At(17.5f, 10), kWhite);
    EXPECT_EQ(circuit.At(30, 20), 0x008a00u);
}

TEST(Circuit, OfEagleHasPartsAndWires)
{
    const Shown circuit(MakeEagle(R"(<schematic><libraries><library name="lib"><symbols><symbol name="A">
        <wire x1="-5" y1="-5" x2="5" y2="-5" width="1" layer="94"/>
        <wire x1="5" y1="-5" x2="5" y2="5" width="1" layer="94"/>
        <wire x1="5" y1="5" x2="-5" y2="5" width="1" layer="94"/>
        <wire x1="-5" y1="5" x2="-5" y2="-5" width="1" layer="94"/>
        <pin name="1" x="10.08" y="0" visible="off" length="middle" rot="R180"/></symbol></symbols><devicesets>
        <deviceset name="A"><gates><gate name="G$1" symbol="A" x="0" y="0"/></gates></deviceset></devicesets></library>
        </libraries><parts><part name="A1" library="lib" deviceset="A" device=""/></parts><sheets><sheet><plain/>
        <instances>
        <instance part="A1" gate="G$1" x="10" y="10" rot="R90"/></instances><nets><net name="a"><segment>
        <wire x1="0" y1="0" x2="40" y2="0" width="1" layer="91"/></segment></net></nets></sheet></sheets>
        </schematic>)"),
                        41, 20.6f);
    EXPECT_EQ(circuit.At(5.5f, 10), 0x840000u);
    EXPECT_EQ(circuit.At(10.5f, 2.5f), 0x840000u) << "The pin goes up.";
    EXPECT_EQ(circuit.At(8, 8), kWhite);
    EXPECT_EQ(circuit.At(30, 20.1f), 0x008a00u);
}

TEST(Layer, IsDrawnWithTools)
{
    const std::string head =
        "G04 a remark*\n%FSLAX24Y24*%\n%MOMM*%\n%AMBOX*0 a square*\n21,1,$1,$1x2,0,0,0*\n1,0,$1/2,0,0*%\n"
        "%ADD10C,2*%\n%ADD11R,4X2*%\n%ADD12BOX,4*%\n%ADD13O,6X2*%\n";
    const std::string body =
        "D10*\nX0Y0D02*\nX400000D01*\nD11*\nX50000Y100000D03*\nD12*\nX150000D03*\nD13*\nX250000D03*\n"
        "G36*\nX300000Y50000D02*\nG01*\nX400000D01*\nY200000D01*\nX300000D01*\nY50000D01*\nG37*\n"
        "%LPC*%\nD10*\nX350000Y100000D03*\nM02*\n";
    // Lines are drawn with their width, so it is 1 mm larger around the first one.
    const Shown layer(head + body, 41.5f, 21, L"board.gtl");
    constexpr uint32_t kInk = 0xb5713a;
    EXPECT_EQ(layer.At(1 + 20, 20), kInk);
    EXPECT_EQ(layer.At(1 + 5, 10), kInk);
    EXPECT_EQ(layer.At(1 + 5, 11.5f), kWhite);
    EXPECT_EQ(layer.At(1 + 15, 6.5f), kInk) << "This one is twice as high as wide.";
    EXPECT_EQ(layer.At(1 + 15, 10), kWhite) << "It has a hole.";
    EXPECT_EQ(layer.At(1 + 27.5f, 10), kInk);
    EXPECT_EQ(layer.At(1 + 35, 5), kInk);
    EXPECT_EQ(layer.At(1 + 35, 10), kWhite) << "Something can be taken away again.";
}

// What a tool does stays the same when another one is taken, and it does it only at the places that are written.
TEST(Layer, RemembersWhatToDo)
{
    const std::string head = std::string(60, ' ') + "\n%MOMM*%\n%ADD10C,2*%\n%ADD11C,6*%\n%FSLAX24Y24*%\n";
    std::string remarks;
    for (int i = 0; i < 100; ++i)
    {
        remarks += "G04 many words about how it was made*\n";
    }
    const std::string body = "D02*\nD10*\nX100000Y100000*\nX300000D01*\nD11*\nG01*\nX500000Y100000D02*\nD10*\n"
                             "X500000D03*\nD11*\nG01*\n%LPC*%\nG01*\nX200000Y100000D03*\nX9000000D03*\n%LPD*%\nM02*\n";
    const Shown layer(remarks + head + body, 42, 2, L"board.gto");
    EXPECT_NE(layer.At(1, 1), kWhite) << "Nothing goes there from the beginning, which is far away.";
    EXPECT_NE(layer.At(5, 1), kWhite);
    EXPECT_EQ(layer.At(11, 1), kWhite) << "This is taken away again.";
    EXPECT_NE(layer.At(19, 1), kWhite);
    EXPECT_EQ(layer.At(30, 1), kWhite);
    EXPECT_NE(layer.At(41, 1), kWhite);
    EXPECT_EQ(layer.At(38, 1), kWhite) << "The larger tool has done nothing there.";
}

TEST(Layer, LinesCanBeRound)
{
    for (const std::string& arc :
         {"G75*\nX200000Y0D02*\nG03*\nX200000Y0I-100000J0D01*\n"s, // a circle that comes back to its beginning
          "G74*\nX200000Y0D02*\nG03*\nX100000Y100000I100000J0D01*\nX0Y0I0J100000D01*\nX100000Y-100000I100000J0D01*\n"
          "X200000Y0I0J100000D01*\n"s})
    {
        const Shown layer("%FSLAX24Y24*%\n%MOMM*%\n%ADD10C,2*%\nD10*\n" + arc + "M02*\n", 22, 22);
        EXPECT_EQ(layer.At(11, 1), 0u);
        EXPECT_EQ(layer.At(1, 11), 0u);
        EXPECT_EQ(layer.At(18.07f, 18.07f), 0u);
        EXPECT_EQ(layer.At(11, 11), kWhite);
        EXPECT_EQ(layer.At(2.5f, 2.5f), kWhite);
    }
}

TEST(Layer, CanBeRepeated)
{
    const Shown layer("%FSTAX24Y24*%\n%MOIN*%\n%ADD10C,0.1*%\nD10*\n%SRX3Y1I0.5J0*%\nX0Y0D03*\n%SRX1Y1*%\nM02*\n",
                      1.1f * 25.4f, 0.1f * 25.4f);
    for (const float x : {0.05f, 0.55f, 1.05f})
    {
        EXPECT_EQ(layer.At(x * 25.4f, 1.27f), 0u);
    }
    EXPECT_EQ(layer.At(0.3f * 25.4f, 1.27f), kWhite);
}

TEST(Drill, MakesHoles)
{
    constexpr uint32_t kHole = 0x303030;
    for (
        const std::string& file :
        {"M48\n;a remark\nMETRIC,TZ\nT1C2.000\nT2C1.000\n%\nT1\nX0.0Y0.0\nX20.0Y10.0\nT2\nX5.0Y5.0G85X10.0Y5.0\nM30\n"s,
         "M48\nMETRIC,LZ\nT1C2.000\nT2C1.000\n%\nT1\nX000Y000\nX02Y01\nT2\nX005Y005G85X01Y005\nM30\n"s})
    {
        const Shown holes(file, 22, 12);
        EXPECT_EQ(holes.At(1, 11), kHole) << file;
        EXPECT_EQ(holes.At(21, 1), kHole) << file;
        EXPECT_EQ(holes.At(8.5f, 6), kHole) << file;
        EXPECT_EQ(holes.At(15, 6), kWhite) << file;
    }
    const Shown tiny("M48\nMETRIC,TZ\nT1C0.050\n%\nT1\nX0.0Y0.0\nX200.0Y0.0\nX100.0Y100.0\nM30\n", 200.05f, 100.05f);
    EXPECT_EQ(tiny.At(100, 0.02f), kHole) << "Even the smallest one can be seen.";
    const auto isDrill = [](const std::string& text) {
        return lc::IsDrillFile({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    };
    EXPECT_TRUE(isDrill("; a remark\r\nG05\r\nM48\r\n"));
    EXPECT_FALSE(isDrill("%\nG21\nM3\n"));
    EXPECT_FALSE(isDrill(";"));
}

TEST(Drill, ReadsAllegroAndRepeatedHoles)
{
    constexpr uint32_t kHole = 0x303030;
    const std::string note =
        ";LEADER: 12\r\n;T01 Holesize 1. = 20.000000 Tolerance = +0/-0 PLATED MILS Quantity = 6\r\n";
    const std::string file =
        note + "%\r\nG90\r\nT01\r\nX000000Y000000\r\nR02X001000\r\nY001000\r\nR02X-001000\r\nM30\r\n";
    const Shown holes(file, 5.588f, 3.048f);
    for (const float x : {0.254f, 2.794f, 5.334f})
    {
        EXPECT_EQ(holes.At(x, 0.254f), kHole);
        EXPECT_EQ(holes.At(x, 2.794f), kHole);
        EXPECT_EQ(holes.At(x, 1.524f), kWhite) << "no line from one hole to the next";
    }
    const std::string metric = "M48\nMETRIC,TZ\nT1C2.0\n%\nT1\nX0.0Y0.0\nR2Y10.0\nX10.0\nR2Y-10.0\n";
    const Shown conventional(metric, 12, 22);
    EXPECT_EQ(conventional.At(1, 11), kHole);
    EXPECT_EQ(conventional.At(11, 11), kHole);
    EXPECT_EQ(conventional.At(11, 1), kHole);
    EXPECT_EQ(conventional.At(6, 11), kWhite);
    EXPECT_ANY_THROW(Shown(metric + "R99999999X0.1\n", 12, 22));
    const std::string milling = ";LEADER: 12\n;T01 ordinary remark\n%\nG90\nT01\nG01X1Y1\n";
    EXPECT_FALSE(lc::IsDrillFile({reinterpret_cast<const uint8_t*>(milling.data()), milling.size()}));
}

TEST(Board, FilesMayBeDamaged)
{
    const std::string kicad = MakeKicadBoard(R"((footprint "a" (at 105 55 90) (pad "1" smd rect (at 0 0) (size 2 1)
        (layers "F.Cu" "F.Mask")) (fp_text reference "R1" (at 0 0) (layer "F.SilkS") (effects (font (size 1 1)))))
        (gr_arc (start 110 60) (mid 112 62) (end 114 60) (layer "F.SilkS") (width 1)))");
    const std::string gerber =
        "%FSLAX24Y24*%%MOMM*%%AMA*4,1,3,0,0,$1,0,$1,$1,0,0,$2*%%ADD10A,2X3*%D10*X0Y0D03*G02X5000Y0I2500J0D01*M02*";
    const std::string drill = "M48\nMETRIC,TZ,00.000\nT1C2.0\n%\nT1\nG00X1.0Y2.0\nM15\nG01X3.0Y4.0\nM30\n";
    for (const std::string& file : {kicad, gerber, drill})
    {
        for (size_t i = 0; i < file.size(); i += file.size() / 60 + 1)
        {
            for (const char letter : {')', '"', '*', '9'})
            {
                std::string damaged = file;
                damaged[i] = letter;
                for (const std::string& each : {damaged, file.substr(0, i)})
                {
                    try
                    {
                        if (const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(each).get())))
                        {
                            reader->Decode(64);
                        }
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
