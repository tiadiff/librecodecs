// Documents, tables and presentations of Office 97 to 2003. The tests write small ones, which consist of records with
// numbers instead of names. All lengths are points.

#include "pch.h"

#include "image/storage_file.h"
#include "office/sheet.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

std::string Shorts(std::initializer_list<int> numbers)
{
    std::string data;
    for (const int number : numbers)
    {
        data += Bytes(static_cast<uint16_t>(number));
    }
    return data;
}

std::string Longs(std::initializer_list<uint32_t> numbers)
{
    std::string data;
    for (const uint32_t number : numbers)
    {
        data += Bytes(number);
    }
    return data;
}

std::string Wide(const std::wstring& text)
{
    return {reinterpret_cast<const char*>(text.data()), 2 * text.size()};
}

TEST(OldOffice, FilesAreInOtherFiles)
{
    const std::string large(10'000, 'x');
    const std::string storage = MakeStorage({{"One", "first"}, {"Two", large}});
    const auto open = [](const std::string& data) {
        return lc::StorageFile({reinterpret_cast<const uint8_t*>(data.data()), data.size()});
    };
    const lc::StorageFile file = open(storage);
    EXPECT_EQ(file.Names().size(), 2u);
    EXPECT_TRUE(file.Has(L"ONE")) << "Capital letters make no difference.";
    EXPECT_FALSE(file.Has(L"Three"));
    const std::vector<uint8_t> first = file.Read(L"One");
    EXPECT_EQ(std::string(first.begin(), first.end()), "first");
    EXPECT_EQ(file.Read(L"Two").size(), large.size());
    EXPECT_TRUE(file.Read(L"Three").empty());
    EXPECT_THROW(open("something else"), wil::ResultException);
}

// --- Drawings -------------------------------------------------------------------------------------------------------

constexpr bool kIsContainer = true;

std::string Record(uint16_t kind, const std::string& data, bool isContainer = false, int instance = 0)
{
    const auto about = static_cast<uint16_t>(instance << 4 | (isContainer ? 15 : 0));
    return Bytes(about) + Bytes(kind) + Bytes(static_cast<uint32_t>(data.size())) + data;
}

using Values = std::vector<std::pair<int, uint32_t>>;

// What a shape says about itself. The colours are written like 0xbbggrr.
constexpr int kFillColor = 0x181;
constexpr int kFillSwitches = 0x1bf;
constexpr int kLineSwitches = 0x1ff;
const std::pair<int, uint32_t> kNoLine = {kLineSwitches, 0x80000};

std::string MakeShape(int number, int kind, const Values& values, const std::string& more)
{
    std::string look;
    for (const auto& [value, amount] : values)
    {
        look += Bytes(static_cast<uint16_t>(value)) + Bytes(amount);
    }
    return Record(0xf004,
                  Record(0xf00a, Longs({static_cast<uint32_t>(number), 0xa00}), false, kind) +
                      Record(0xf00b, look, false, static_cast<int>(values.size())) + more,
                  kIsContainer);
}

// All shapes of a slide or a table. The first one stands for all of them.
std::string MakeDrawing(const std::string& shapes, const std::string& paper = "")
{
    const std::string first = Record(0xf009, Longs({0, 0, 0, 0})) + Record(0xf00a, Longs({1, 5}));
    return Record(0xf002, Record(0xf003, Record(0xf004, first, kIsContainer) + shapes, kIsContainer) + paper,
                  kIsContainer);
}

// --- Excel ----------------------------------------------------------------------------------------------------------

std::string Entry(uint16_t kind, const std::string& data = "")
{
    return Bytes(kind) + Bytes(static_cast<uint16_t>(data.size())) + data;
}

constexpr int kNew = 0x600;
constexpr int kOld = 0x500; // Excel 5 and 95
constexpr uint16_t kBegin = 0x809;
constexpr uint16_t kEnd = 0x0a;

struct Table
{
    std::string content;
    int kind = 0x10; // a table, or a chart with the number 0x20
    bool isHidden = false;
};

// The looks 1 to 4 are red, green, blue and yellow. The letters are Arial with 10 points.
std::string MakeWorkbook(const std::vector<Table>& tables, int version = kNew, const std::string& more = "")
{
    const auto begin = [&](int kind) { return Entry(kBegin, Shorts({version, kind, 0, 0}) + std::string(8, '\0')); };
    const std::string flags = version == kNew ? "\0"s : "";
    std::string book = begin(5) + more;
    book += Entry(0x31, Shorts({200, 0, 0x7fff, 400, 0}) + "\0\0\0\0\x05"s + flags + "Arial");
    for (int look = 0; look < 5; ++look)
    {
        const int color = look == 0 ? 64 : 9 + look;
        book += version == kNew
                    ? Entry(0xe0, Shorts({0, 0, 0}) + std::string(8, '\0') + Longs({look == 0 ? 0u : 1u << 26}) +
                                      Shorts({color | 65 << 7}))
                    : Entry(0xe0, Shorts({0, 0, 0}) + "\0\0"s +
                                      Longs({static_cast<uint32_t>(color | 65 << 7 | (look == 0 ? 0 : 1 << 16)), 0}));
    }
    const std::string name = "\x01"s + flags + "T";
    const size_t entry = 4 + 6 + name.size();
    size_t place = book.size() + entry * tables.size() + 4;
    std::string sheets;
    for (const Table& table : tables)
    {
        book += Entry(0x85, Longs({static_cast<uint32_t>(place)}) + std::string(1, table.isHidden ? '\1' : '\0') +
                                std::string(1, table.kind == 0x20 ? '\2' : '\0') + name);
        // Without lines and titles
        const std::string sheet = begin(table.kind) + Entry(0x23e, std::string(18, '\0')) + table.content + Entry(kEnd);
        place += sheet.size();
        sheets += sheet;
    }
    return MakeStorage({{version == kNew ? "Workbook" : "Book", book + Entry(kEnd) + sheets}});
}

std::string MakeRow(int row, int height)
{
    return Entry(0x208, Shorts({row, 0, 10, height * 20, 0, 0, 0, 0}));
}

std::string MakeCell(int row, int column, int look)
{
    return Entry(0x201, Shorts({row, column, look}));
}

// The page is wider than these tables, so it has 210 points.
constexpr float kSheetWidth = 210;

float WidthOfColumn()
{
    lc::Typesetter typesetter;
    return lc::WidthOfColumn(10, {.font = L"Arial", .size = 10}, typesetter);
}

const std::string kColumns = Entry(0x7d, Shorts({0, 9, 2560, 0, 0, 0}));

TEST(OldOffice, CellsOfTablesHaveTheirPlace)
{
    const float column = WidthOfColumn();
    const std::string cells = kColumns + Entry(0x7d, Shorts({1, 1, 2560, 0, 1, 0})) + MakeRow(0, 20) + MakeRow(1, 30) +
                              MakeCell(0, 0, 1) + MakeCell(0, 1, 2) + MakeCell(0, 2, 3) + MakeCell(1, 0, 4);
    for (const int version : {kNew, kOld})
    {
        const Page page(MakeWorkbook({{cells}}, version), kSheetWidth);
        EXPECT_EQ(page.At(column / 2, 10), kRed) << version;
        EXPECT_EQ(page.At(column * 1.5f, 10), kBlue) << "The column between them is hidden.";
        EXPECT_EQ(page.At(column / 2, 40), kYellow);
        EXPECT_EQ(page.At(column / 2, 55), kWhite);
    }
    const Page merged(MakeWorkbook({{cells + Entry(0xe5, Shorts({1, 1, 1, 0, 2}))}}), kSheetWidth);
    EXPECT_EQ(merged.At(column * 1.5f, 40), kYellow);
    // Several cells in one record
    const Page several(MakeWorkbook({{kColumns + MakeRow(0, 20) + Entry(0xbe, Shorts({0, 0, 1, 2, 3, 2}))}}),
                       kSheetWidth);
    EXPECT_EQ(several.At(column / 2, 10), kRed);
    EXPECT_EQ(several.At(column * 2.5f, 10), kBlue);
}

TEST(OldOffice, TheRightTableIsSeen)
{
    const Table red{kColumns + MakeRow(0, 20) + MakeCell(0, 0, 1)};
    const Table green{kColumns + MakeRow(0, 20) + MakeCell(0, 0, 2)};
    const auto colorOf = [](const std::string& book) { return Page(book, kSheetWidth).At(10, 10); };
    EXPECT_EQ(colorOf(MakeWorkbook({red, green})), kRed);
    EXPECT_EQ(colorOf(MakeWorkbook({{red.content, 0x10, true}, green})), kGreen);
    EXPECT_EQ(colorOf(MakeWorkbook({{""}, green})), kGreen) << "There is nothing in the first one.";
    const std::string second = Entry(0x3d, Shorts({0, 0, 0, 0, 0, 1, 0, 0, 0}));
    EXPECT_EQ(colorOf(MakeWorkbook({red, green}, kNew, second)), kGreen) << "It was seen when somebody stored it.";
    EXPECT_THROW(colorOf(MakeWorkbook({red}, kNew, Entry(0x2f, Shorts({0, 1, 2})))), wil::ResultException)
        << "It has a password.";
}

TEST(OldOffice, TextsAndNumbersAreInCells)
{
    // The list has two texts. The second one goes on in the next record, where its letters have two bytes.
    const std::string texts = Longs({2, 2}) + Shorts({1}) + "\0M"s + Shorts({4}) + "\0MM"s;
    const std::string more = Entry(0xfc, texts) + Entry(0x3c, "\1"s + Wide(L"MM"));
    const std::string cells =
        kColumns + MakeRow(0, 20) + MakeRow(1, 20) + MakeRow(2, 20) + Entry(0xfd, Shorts({0, 0, 0}) + Longs({1})) +
        Entry(0x203, Shorts({1, 0, 0}) + Bytes(1.0)) + Entry(0x204, Shorts({2, 0, 0, 1}) + "\0M"s);
    const Page page(MakeWorkbook({{cells}}, kNew, more), kSheetWidth);
    const auto widthOf = [&](float top) {
        float first = 0;
        float last = 0;
        for (float x = 0; x < 60; x += 0.25f)
        {
            for (float y = top; y < top + 20; y += 0.5f)
            {
                if (page.At(x, y) != kWhite)
                {
                    first = first == 0 ? x : first;
                    last = x;
                }
            }
        }
        return std::pair(first, last);
    };
    EXPECT_NEAR(widthOf(0).second, 4 * 8.33f, 3) << "four letters";
    EXPECT_NEAR(widthOf(40).second, 8.33f, 2) << "one";
    EXPECT_GT(widthOf(20).first, 30) << "Numbers are at the right.";
}

std::string Anchor(int column, int row, int lastColumn, int lastRow)
{
    return Record(0xf010, Shorts({0, column, 0, row, 0, lastColumn, 0, lastRow, 0}));
}

TEST(OldOffice, TablesHaveShapesAndCharts)
{
    const float column = WidthOfColumn();
    std::string rows = kColumns;
    for (int row = 0; row < 10; ++row)
    {
        rows += MakeRow(row, 10);
    }
    // A red square with letters, whose text is in the next record
    const std::string inside = Anchor(1, 1, 2, 3) + Record(0xf00d, "");
    const std::string shape = MakeShape(1025, 1, {{kFillColor, 0xff}, kNoLine}, inside);
    const std::string text = Entry(0x1b6, Shorts({2 << 1 | 2 << 4, 0, 0, 0, 0, 1, 16, 0, 0})) + Entry(0x3c, "\0M"s) +
                             Entry(0x3c, Shorts({0, 0, 0, 0, 1, 0, 0, 0}));
    const Page page(MakeWorkbook({{rows + Entry(0xec, MakeDrawing(shape)) + text}}), kSheetWidth);
    EXPECT_EQ(page.At(column * 1.1f, 12), kRed);
    EXPECT_EQ(page.At(column * 0.9f, 12), kWhite);
    EXPECT_NE(page.At(column * 1.5f, 20), kWhite);
    EXPECT_TRUE(page.Has(0, column * 1.4f, 15, column * 1.6f, 25)) << "the letter in its middle";

    // Two columns, whose values are in the cells A1 and A2. The second one is half as high.
    const std::string values =
        Entry(0x203, Shorts({0, 0, 0}) + Bytes(10.0)) + Entry(0x203, Shorts({1, 0, 0}) + Bytes(5.0));
    const std::string source = "\1\2"s + Shorts({0, 0, 11}) + "\x3b"s + Shorts({0, 0, 1, 0, 0});
    const auto place = [](uint16_t kind, const std::string& data, const std::string& content) {
        return Entry(kind, data) + Entry(0x1033) + content + Entry(0x1034);
    };
    const std::string blue = Entry(0x100a, Longs({0xff0000, 0}) + Shorts({1, 0, 0, 0}));
    const std::string series =
        place(0x1003, Shorts({1, 1, 2, 2, 1, 0}),
              Entry(0x1051, source) + place(0x1006, Shorts({0xffff, 0, 0, 0}), blue) + Entry(0x1045, Shorts({0})));
    const std::string axis = place(0x101d, Shorts({1, 0, 0, 0, 0, 0, 0, 0, 0}),
                                   Entry(0x101f, Bytes(0.0) + Bytes(10.0) + std::string(24, '\0') + Shorts({0})) +
                                       Entry(0x101e, std::string(30, '\0')));
    const std::string group = place(0x1014, std::string(20, '\0'), Entry(0x1017, Shorts({0, 0, 0})));
    const std::string frame = place(0x1032, Shorts({0, 0}), Entry(0x100a, Longs({0xffffff, 0}) + Shorts({1, 0, 0, 0})));
    const std::string content = place(0x1002, Longs({0, 0, 0, 0}), frame + series + axis + group);
    const std::string chart = Entry(kBegin, Shorts({kNew, 0x20, 0, 0}) + std::string(8, '\0')) + content + Entry(kEnd);
    const std::string host = MakeShape(1026, 201, {}, Anchor(1, 2, 3, 10));
    const std::string references = Entry(0x17, Shorts({1, 0, 0, 0}));
    const Page drawn(MakeWorkbook({{rows + values + Entry(0xec, MakeDrawing(host)) + chart}}, kNew, references),
                     kSheetWidth);
    EXPECT_EQ(drawn.At(column * 1.5f, 85), kBlue);
    EXPECT_EQ(drawn.At(column * 1.5f, 40), kBlue);
    EXPECT_EQ(drawn.At(column * 2.5f, 85), kBlue);
    EXPECT_EQ(drawn.At(column * 2.5f, 40), kWhite);
}

// --- PowerPoint -----------------------------------------------------------------------------------------------------

struct Slides
{
    std::string slide;           // its shapes
    std::string master;          // those of the one behind it
    std::string masterRecords;   // others, such as its styles
    std::string texts;           // of the places on the slide
    std::string paper;           // the shape that is the background of the master
    int switches = 7;            // The slide takes everything from its master.
    std::string later;           // the shapes of the slide after somebody has changed it
    uint32_t token = 0xe391c05f; // whether there is a password
};

// A slide with 200 by 100 points. The colours 2 to 5 of the master are red, green, blue and yellow.
std::string Write(const Slides& slides)
{
    constexpr uint32_t kMaster = 0x80000000;
    const auto makePaper = [](const std::string& shapes, const std::string& paper) {
        return Record(0x40c, MakeDrawing(shapes, paper), kIsContainer);
    };
    const auto makeSlide = [&](const std::string& shapes) {
        const std::string about = Longs({0, 0, 0, kMaster, 0}) + Shorts({slides.switches, 0});
        return Record(0x3ee, Record(0x3ef, about) + makePaper(shapes, ""), kIsContainer);
    };
    const std::string paper = slides.paper.empty() ? MakeShape(1025, 1, {{kFillColor, 0x08000000}}, "") : slides.paper;
    const std::string colors = Longs({0xffffff, 0, 0xff, 0xff00, 0xff0000, 0xffff, 0, 0});
    const std::string master = Record(0x3f8,
                                      Record(0x3ef, std::string(24, '\0')) + Record(0x7f0, colors, false, 1) +
                                          slides.masterRecords + makePaper(slides.master, paper),
                                      kIsContainer);
    std::string font = Wide(L"Arial");
    font.resize(68);
    const auto makeList = [&](int kind, uint32_t object, uint32_t name, const std::string& texts) {
        return Record(0xff0, Record(0x3f3, Longs({object, 0, 0, name, 0})) + texts, kIsContainer, kind);
    };
    const std::string document =
        Record(0x3e8,
               Record(0x3e9, Longs({1600, 800}) + std::string(32, '\0')) +
                   Record(0x3f2, Record(0x7d5, Record(0xfb7, font), kIsContainer), kIsContainer) +
                   makeList(1, 2, kMaster, "") + makeList(0, 3, 256, slides.texts),
               kIsContainer);

    // Everything has a number, and a list says where it is.
    std::string file = document;
    const auto add = [&](const std::string& object) {
        const auto place = static_cast<uint32_t>(file.size());
        file += object;
        return place;
    };
    const uint32_t masterPlace = add(master);
    const uint32_t slidePlace = add(makeSlide(slides.slide));
    const uint32_t list = add(Record(0x1772, Longs({3u << 20 | 1, 0, masterPlace, slidePlace})));
    uint32_t change = add(Record(0xff5, Longs({0, 0, 0, list, 1, 4, 0})));
    if (!slides.later.empty())
    {
        const uint32_t newPlace = add(makeSlide(slides.later));
        const uint32_t newList = add(Record(0x1772, Longs({1u << 20 | 3, newPlace})));
        change = add(Record(0xff5, Longs({0, 0, change, newList, 1, 4, 0})));
    }
    return MakeStorage(
        {{"PowerPoint Document", file}, {"Current User", Record(0xff6, Longs({20, slides.token, change, 0, 0}))}});
}

Page Show(const Slides& slides)
{
    return Page(Write(slides), 200);
}

// Of a shape on a slide, in points
std::string Place(int left, int top, int width, int height)
{
    return Record(0xf010, Shorts({top * 8, left * 8, (left + width) * 8, (top + height) * 8}));
}

std::string Holder(int kind)
{
    return Record(0xf011, Record(0xbc3, Longs({0}) + std::string(1, static_cast<char>(kind)) + std::string(3, '\0')),
                  kIsContainer);
}

// Letters with 10 points and one colour, or one of the master if there is none
std::string MakeText(const std::string& letters, uint32_t color)
{
    const auto length = static_cast<uint32_t>(letters.size() + 1);
    const std::string style = Longs({length}) + Shorts({0}) + Longs({0}) + Longs({length, 0x60000}) + Shorts({10}) +
                              Longs({0xfe000000 | color});
    return Record(0xf9f, Longs({4})) + Record(0xfa8, letters) + Record(0xfa1, style);
}

TEST(OldOffice, SlidesHaveShapesAndAMaster)
{
    const std::string square = MakeShape(2050, 1, {{kFillColor, 0xff}, kNoLine}, Place(10, 10, 30, 30));
    const std::string behind = MakeShape(3074, 1, {{kFillColor, 0x08000003}, kNoLine}, Place(50, 10, 30, 30));
    const Page page = Show({.slide = square, .master = behind});
    EXPECT_FLOAT_EQ(page.Height(), 100);
    EXPECT_EQ(page.At(25, 25), kRed);
    EXPECT_EQ(page.At(65, 25), kGreen) << "a colour of the master";
    EXPECT_EQ(page.At(90, 90), kWhite);
    EXPECT_EQ(Show({.slide = square, .master = behind, .switches = 6}).At(65, 25), kWhite) << "It does not want them.";
    const std::string blue = MakeShape(3073, 1, {{kFillColor, 0x08000004}}, "");
    EXPECT_EQ(Show({.slide = square, .paper = blue}).At(90, 90), kBlue);
    // Whatever was changed later counts.
    const std::string other = MakeShape(2050, 1, {{kFillColor, 0xff00}, kNoLine}, Place(10, 10, 30, 30));
    EXPECT_EQ(Show({.slide = square, .later = other}).At(25, 25), kGreen);
    EXPECT_THROW(Show({.slide = square, .token = 0xf3d1c4df}), wil::ResultException) << "It has a password.";
}

TEST(OldOffice, GroupsOfShapesCanBeTurned)
{
    // Two squares beside each other, which are turned by 90 degrees
    const auto makePart = [](int number, uint32_t color, uint32_t left) {
        return MakeShape(number, 1, {{kFillColor, color}, kNoLine}, Record(0xf00f, Longs({left, 0, left + 10, 10})));
    };
    const auto makeGroup = [&](uint32_t turn) {
        const std::string first = Record(0xf009, Longs({0, 0, 20, 10})) + Place(20, 20, 40, 40);
        return Record(0xf003,
                      MakeShape(2051, 0, {{4, turn}}, first) + makePart(2052, 0xff, 0) + makePart(2053, 0xff0000, 10),
                      kIsContainer);
    };
    const Page page = Show({.slide = makeGroup(0)});
    EXPECT_EQ(page.At(30, 40), kRed);
    EXPECT_EQ(page.At(50, 40), kBlue);
    const Page turned = Show({.slide = makeGroup(90 << 16)});
    EXPECT_EQ(turned.At(40, 30), kRed);
    EXPECT_EQ(turned.At(40, 50), kBlue);
}

TEST(OldOffice, SlidesHaveTexts)
{
    const Values none = {{kFillSwitches, 0x100000}, kNoLine};
    const std::string box =
        MakeShape(2050, 202, none, Place(10, 10, 100, 30) + Record(0xf00d, MakeText("text", 0xff), kIsContainer));
    const Page page = Show({.slide = box});
    EXPECT_TRUE(page.Has(kRed, 17, 13, 40, 26));
    EXPECT_FALSE(page.Has(kRed, 45, 10, 200, 100));

    // The text of a place is in a list. How it looks, and where it is, says the master.
    const std::string style =
        Shorts({1}) + Longs({0x800}) + Shorts({2}) + Longs({0x60000}) + Shorts({10}) + Longs({0x05000000});
    const std::string texts = Record(0xf9f, Longs({0})) + Record(0xfa0, Wide(L"MMM"));
    const std::string reference = Record(0xf00d, Record(0xf9e, Longs({0})), kIsContainer);
    const std::string title = MakeShape(2051, 1, {{0x301, 3075}}, Place(10, 50, 100, 30) + Holder(13) + reference);
    const std::string filled = MakeShape(3075, 1, {{kFillColor, 0xff0000}, {kFillSwitches, 0x100010}, kNoLine},
                                         Place(10, 50, 100, 30) + Holder(1));
    const Page placed = Show({.slide = title, .master = filled, .masterRecords = Record(0xfa3, style), .texts = texts});
    EXPECT_EQ(placed.At(15, 75), kBlue) << "the paper of the place in the master";
    EXPECT_TRUE(placed.Has(kYellow, 75, 50, 105, 80)) << "It is at the right.";
    EXPECT_FALSE(placed.Has(kYellow, 10, 50, 60, 80));
    EXPECT_FALSE(Show({.slide = box, .master = filled}).Has(kBlue, 0, 0, 200, 100)) << "Only the slide has it.";
}

// --- Word -----------------------------------------------------------------------------------------------------------

struct Run // from one letter to another one, with what is different there
{
    size_t length = 0;
    std::string changes;
};

// A page with 200 by 200 points, and 20 points around the text, whose letters have one byte
std::string WriteDocument(const std::string& text, const std::vector<Run>& letters, const std::vector<Run>& paragraphs)
{
    constexpr uint32_t kText = 0x600;
    constexpr uint32_t kPage = 0x200;
    std::string file(kText, '\0');
    const auto put = [&](std::string& data, size_t place, const std::string& what) {
        data.replace(place, what.size(), what);
    };
    file += text;
    file.resize((file.size() / kPage + 1) * kPage);

    // Pages with 512 bytes tell from where to where something looks the same. How it looks is at their end.
    const auto addPage = [&](const std::vector<Run>& runs, bool isForParagraphs) {
        std::string page(kPage, '\0');
        size_t begin = kText;
        size_t end = kPage - 2;
        const size_t entry = isForParagraphs ? 13 : 1;
        for (size_t i = 0; i < runs.size(); ++i)
        {
            put(page, 4 * i, Bytes(static_cast<uint32_t>(begin)));
            begin += runs[i].length;
            put(page, 4 * i + 4, Bytes(static_cast<uint32_t>(begin)));
            std::string look = isForParagraphs ? Shorts({0}) + runs[i].changes : runs[i].changes;
            look += isForParagraphs && look.size() % 2 == 0 ? "\0"s : "";
            const size_t count = isForParagraphs ? (look.size() + 1) / 2 : look.size();
            look = std::string(1, static_cast<char>(count)) + look;
            end = (end - look.size()) / 2 * 2;
            put(page, end, look);
            put(page, 4 * (runs.size() + 1) + entry * i, std::string(1, static_cast<char>(end / 2)));
        }
        page[kPage - 1] = static_cast<char>(runs.size());
        const auto number = static_cast<uint32_t>(file.size() / kPage);
        file += page;
        return Longs({kText, static_cast<uint32_t>(kText + text.size()), number});
    };
    const std::string letterPages = addPage(letters, false);
    const std::string paragraphPages = addPage(paragraphs, true);
    const std::string setup = Shorts({0xb01f, 4000, 0xb020, 4000, 0xb021, 400, 0xb022, 400, 0x9023, 400, 0x9024, 400});
    const auto setupPlace = static_cast<uint32_t>(file.size());
    file += Shorts({static_cast<int>(setup.size())}) + setup;

    std::string table = "\0"s;
    const auto addPart = [&](size_t index, const std::string& data) {
        put(file, 0x9a + 8 * index, Longs({static_cast<uint32_t>(table.size()), static_cast<uint32_t>(data.size())}));
        table += data;
    };
    const auto length = static_cast<uint32_t>(text.size());
    addPart(6, Longs({0, length}) + Shorts({0}) + Longs({setupPlace}) + Shorts({0}) + Longs({0}));
    addPart(12, letterPages);
    addPart(13, paragraphPages);
    addPart(33, "\2"s + Longs({16, 0, length}) + Shorts({0}) + Longs({0x40000000 | kText * 2}) + Shorts({0}));
    put(file, 0, Shorts({0xa5ec, 0xc1}));
    put(file, 0x4c, Longs({length}));
    file.resize(std::max<size_t>(file.size(), 0x1000));
    return MakeStorage({{"WordDocument", file}, {"0Table", table}});
}

// Every line is 10 points high.
const std::string kLine = Shorts({0x6412, -200, 0});

std::string Paper(uint32_t color)
{
    return Shorts({0xc64d}) + "\x0a"s + Longs({0, color}) + Shorts({0});
}

TEST(OldOffice, ParagraphsOfDocumentsHaveTheirPlace)
{
    const std::string text = "\r\r\rword word\r";
    const std::string left = Shorts({0x840f, 600});
    const std::string right = Shorts({0x840e, 800});
    const std::string before = Shorts({0xa413, 200});
    const std::string yellow = Shorts({0x2a0c}) + "\7"s; // the colour behind letters
    const std::string tiny = Shorts({0x4a43, 10});
    const Page page(WriteDocument(text, {{3, tiny}, {4, tiny + yellow}, {text.size() - 7, tiny}},
                                  {{1, kLine + Paper(0xff) + left + right},
                                   {1, kLine + Paper(0xff00) + before},
                                   {1, kLine + Paper(0xff0000)},
                                   {text.size() - 3, kLine}}),
                    200);
    EXPECT_FLOAT_EQ(page.Height(), 200);
    EXPECT_EQ(page.At(100, 25), kRed);
    EXPECT_EQ(page.At(45, 25), kWhite) << "It begins 30 points farther to the right.";
    EXPECT_EQ(page.At(145, 25), kWhite);
    EXPECT_EQ(page.At(100, 35), kWhite);
    EXPECT_EQ(page.At(100, 45), kGreen);
    EXPECT_EQ(page.At(100, 55), kBlue);
    EXPECT_TRUE(page.Has(kYellow, 20, 60, 30, 70));
    EXPECT_FALSE(page.Has(kYellow, 35, 60, 180, 70)) << "Only the first word has it.";
}

} // namespace
} // namespace lctest
