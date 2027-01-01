// Tables that Excel has stored in the format that opens faster (.xlsb). The tests write small ones, in which every cell
// has a colour, so that a pixel tells whether it is at the right place. All lengths are points.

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

// Its kind and its length have 7 bits in every byte, as long as there are more.
std::string MakeRecord(uint32_t kind, const std::string& content = "")
{
    std::string record;
    for (size_t number : {size_t{kind}, content.size()})
    {
        do
        {
            record += static_cast<char>((number & 127) | (number > 127 ? 128 : 0));
            number >>= 7;
        } while (number > 0);
    }
    return record + content;
}

template <typename... Number>
std::string Join(Number... numbers)
{
    return (Bytes(numbers) + ...);
}

std::string MakeText(const std::wstring& text)
{
    return Bytes(static_cast<uint32_t>(text.size())) +
           std::string(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t));
}

std::string MakeRow(int row, float height, bool isHidden = false)
{
    return MakeRecord(0, Join(row, 0, static_cast<uint16_t>(height * 20), uint8_t{0}, uint8_t(isHidden ? 0x10 : 0)));
}

std::string MakeCell(uint32_t kind, int column, int look, const std::string& value = "")
{
    return MakeRecord(kind, Join(column, look) + value);
}

// 10 digits are 52.5 points wide.
std::string MakeColumns(int first, int last, bool isHidden = false)
{
    return MakeRecord(60, Join(first, last, 10 * 256, 0, uint16_t(isHidden ? 1 : 0)));
}

std::string MakeColor(uint32_t color)
{
    constexpr uint8_t kOwn = 2 << 1;
    return Join(kOwn, uint8_t{0}, int16_t{0}, uint8_t(color >> 16), uint8_t(color >> 8), uint8_t(color), uint8_t{255});
}

struct Workbook
{
    std::string sheet;
    std::string other;
    std::string texts;
    int active = 0;
    bool isFirstHidden = false;
    std::vector<ArchivedFile> files;
};

// The looks 1 to 4 are red, green, blue and yellow, and 5 has red letters.
std::string Write(const Workbook& book)
{
    const auto makeSheet = [](int state, int number, const wchar_t* id) {
        return MakeRecord(156, Join(state, number) + MakeText(id) + MakeText(L"name"));
    };
    std::string styles = MakeRecord(43, Join(uint16_t{220}, uint16_t{0}, uint16_t{400}, uint16_t{0}, 0) + MakeColor(0) +
                                            "\0"s + MakeText(L"Calibri")) +
                         MakeRecord(43, Join(uint16_t{280}, uint16_t{0}, uint16_t{700}, uint16_t{0}, 0) +
                                            MakeColor(kRed) + "\0"s + MakeText(L"Arial")) +
                         MakeRecord(45, Join(0) + MakeColor(0) + MakeColor(kWhite));
    std::string looks = MakeRecord(617) + MakeRecord(47, std::string(16, '\0'));
    uint16_t paper = 0;
    for (const uint32_t color : {kRed, kGreen, kBlue, kYellow})
    {
        styles += MakeRecord(45, Join(1) + MakeColor(color) + MakeColor(kWhite));
        looks += MakeRecord(47, Join(0, uint16_t{0}, ++paper, 0, 0));
    }
    looks += MakeRecord(47, Join(0, uint16_t{1}, uint16_t{0}, 0, 0)) + MakeRecord(618);
    const auto relate = [](int number, const std::string& type, const std::string& file) {
        return std::format(R"(<Relationship Id="r{}" Type="http://schemas/{}" Target="{}"/>)", number, type, file);
    };
    const std::string view = MakeRecord(137, Join(uint16_t{0})); // without the letters above and the numbers beside
    std::vector<ArchivedFile> files = {
        {"_rels/.rels", "<Relationships>" + relate(1, "officeDocument", "xl/workbook.bin") + "</Relationships>"},
        {"xl/workbook.bin", MakeRecord(158, std::string(24, '\0') + Bytes(book.active)) +
                                makeSheet(book.isFirstHidden ? 1 : 0, 1, L"r1") + makeSheet(0, 2, L"r2")},
        {"xl/_rels/workbook.bin.rels", "<Relationships>" + relate(1, "worksheet", "one.bin") +
                                           relate(2, "worksheet", "two.bin") + relate(3, "styles", "styles.bin") +
                                           relate(4, "sharedStrings", "texts.bin") + "</Relationships>"},
        {"xl/one.bin", view + book.sheet},
        {"xl/two.bin", view + book.other},
        {"xl/styles.bin", styles + looks},
        {"xl/texts.bin", book.texts},
    };
    files.insert(files.end(), book.files.begin(), book.files.end());
    return MakeArchive(files);
}

TEST(BinaryWorkbook, CellsHaveTheirPlace)
{
    // It is so narrow that it is 210 points wide.
    const std::string sheet = MakeColumns(0, 0) + MakeColumns(1, 1, true) + MakeColumns(2, 3) + MakeRow(0, 20) +
                              MakeCell(1, 0, 1) + MakeCell(1, 1, 2) + MakeCell(1, 2, 3) + MakeRow(1, 40, true) +
                              MakeCell(1, 0, 3) + MakeRow(2, 30) + MakeCell(1, 0, 2) + MakeCell(1, 2, 4) +
                              MakeRecord(12, Bytes(1)) + // beside the last one
                              MakeRecord(176, Join(2, 2, 0, 2));
    const Page page(Write({.sheet = sheet}), 210);
    EXPECT_EQ(page.At(25, 10), kRed);
    EXPECT_EQ(page.At(80, 10), kBlue) << "The column between them is hidden.";
    EXPECT_EQ(page.At(130, 10), kWhite);
    EXPECT_EQ(page.At(25, 35), kGreen) << "And so is a row.";
    EXPECT_EQ(page.At(80, 35), kGreen) << "These cells are one.";
    EXPECT_EQ(page.At(130, 35), kRed);
    EXPECT_EQ(page.At(25, 55), kWhite);
}

TEST(BinaryWorkbook, TheRightSheetIsSeen)
{
    const std::string red = MakeRow(0, 20) + MakeCell(1, 0, 1);
    const std::string green = MakeRow(0, 20) + MakeCell(1, 0, 2);
    const auto colorOf = [](const Workbook& book) { return Page(Write(book), 210).At(10, 7); };
    EXPECT_EQ(colorOf({.sheet = red, .other = green}), kRed);
    EXPECT_EQ(colorOf({.sheet = red, .other = green, .active = 1}), kGreen);
    EXPECT_EQ(colorOf({.sheet = red, .other = green, .isFirstHidden = true}), kGreen);
    EXPECT_EQ(colorOf({.other = green}), kGreen) << "If there is nothing in one, another one has to do.";
}

TEST(BinaryWorkbook, CellsHaveNumbersAndTexts)
{
    // A list of texts, and one of them has letters with another font.
    const std::string texts = MakeRecord(19, "\0"s + MakeText(L"no")) +
                              MakeRecord(19, "\1"s + MakeText(L"iiM") + Join(1, uint16_t{2}, uint16_t{1}));
    struct Case
    {
        std::string cell;
        float left;
        float right;
    };
    const uint32_t hundredths = 800 << 2 | 3; // 8
    for (const auto& [cell, left, right] : std::vector<Case>{
             {MakeCell(5, 0, 5, Bytes(8.0)), 35, 53},
             {MakeCell(9, 0, 5, Bytes(8.0)), 35, 53}, // from a formula
             {MakeCell(2, 0, 5, Bytes(hundredths)), 35, 53},
             {MakeCell(6, 0, 5, MakeText(L"M")), 0, 18},
             {MakeCell(8, 0, 5, MakeText(L"M")), 0, 18},
             {MakeCell(7, 0, 0, Bytes(1)), 5, 26},
             {MakeCell(62, 0, 0, "\1"s + MakeText(L"iiM") + Join(1, uint16_t{2}, uint16_t{1})), 5, 26},
             {MakeCell(3, 0, 5, Bytes(uint8_t{0x2a})), 5, 48}, // #N/A
         })
    {
        const Page page(Write({.sheet = MakeColumns(0, 3) + MakeRow(0, 20) + cell, .texts = texts}), 210);
        EXPECT_TRUE(page.Has(kRed, left, 0, right, 20)) << static_cast<int>(cell[0]);
        EXPECT_FALSE(page.Has(kRed, 0, 0, left, 20)) << static_cast<int>(cell[0]);
        EXPECT_FALSE(page.Has(kRed, right, 0, 210, 20)) << static_cast<int>(cell[0]);
    }
}

TEST(BinaryWorkbook, DrawingsAreAboveTheCells)
{
    // Some programs mention the same drawing twice.
    const std::string drawing = MakeRecord(550, MakeText(L"r1"));
    std::vector<ArchivedFile> files = {
        {"xl/_rels/one.bin.rels",
         R"(<Relationships><Relationship Id="r1" Type="http://schemas/drawing" Target="drawing.xml"/></Relationships>)"},
        {"xl/drawing.xml",
         R"(<xdr:wsDr><xdr:absoluteAnchor><xdr:pos x="254000" y="127000"/><xdr:ext cx="508000" cy="254000"/><xdr:sp>)"
         R"(<xdr:spPr><a:prstGeom prst="rect"/><a:solidFill><a:srgbClr val="FF0000"/></a:solidFill></xdr:spPr>)"
         "</xdr:sp></xdr:absoluteAnchor></xdr:wsDr>"},
    };
    const Page page(Write({.sheet = MakeRow(0, 20) + MakeCell(1, 0, 3) + drawing + drawing, .files = files}), 210);
    EXPECT_EQ(page.At(10, 5), kBlue);
    EXPECT_EQ(page.At(22, 12), kRed);
    EXPECT_EQ(page.At(58, 28), kRed);
    EXPECT_EQ(page.At(62, 28), kWhite);
}

TEST(BinaryWorkbook, TablesMayBeDamaged)
{
    const std::string file =
        Write({.sheet = MakeRow(0, 20) + MakeCell(7, 0, 5, Bytes(0)) + MakeCell(5, 1, 1, Bytes(8.0)),
               .texts = MakeRecord(19, "\0"s + MakeText(L"text"))});
    for (size_t i = 0; i < file.size(); i += 7)
    {
        std::string damaged = file;
        damaged[i] = static_cast<char>(~damaged[i]);
        try
        {
            Page(damaged, 210);
        }
        catch (const wil::ResultException&) // It only has to end.
        {
        }
    }
}

} // namespace
} // namespace lctest
