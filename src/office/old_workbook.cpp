#include "pch.h"

#include "office/old_workbook.h"
#include "common/text.h"
#include "image/storage_file.h"
#include "office/bytes.h"
#include "office/format.h"
#include "office/old_chart.h"
#include "office/old_drawing.h"
#include "office/sheet.h"

#include <cmath>

namespace lc
{
namespace
{

constexpr uint32_t kBlack = 0xff000000;
constexpr uint16_t kIsChart = 0x20; // of a part of the file

enum Kind : uint16_t
{
    kFormula = 0x0006,
    kEnd = 0x000a,
    kReferences = 0x0017,
    kDates = 0x0022,
    kPassword = 0x002f,
    kFont = 0x0031,
    kContinued = 0x003c,
    kWindow = 0x003d,
    kCodePage = 0x0042,
    kUsualColumn = 0x0055,
    kColumns = 0x007d,
    kSheet = 0x0085,
    kPalette = 0x0092,
    kUsualColumnFine = 0x0099,
    kSeveralNumbers = 0x00bd,
    kSeveralEmpty = 0x00be,
    kOldLongText = 0x00d6,
    kLook = 0x00e0,
    kMerged = 0x00e5,
    kAllDrawings = 0x00eb,
    kDrawing = 0x00ec,
    kTexts = 0x00fc,
    kTextOfList = 0x00fd,
    kBoxText = 0x01b6,
    kEmpty = 0x0201,
    kNumber = 0x0203,
    kText = 0x0204,
    kTruth = 0x0205,
    kResultText = 0x0207,
    kRow = 0x0208,
    kUsualRow = 0x0225,
    kView = 0x023e,
    kShortNumber = 0x027e,
    kFormat = 0x041e,
    kBegin = 0x0809,
};

struct Record
{
    uint16_t kind = 0;
    Bytes data;
};

// Longer things are spread over several records, and letters can become wider in the next one.
class TextReader
{
public:
    explicit TextReader(std::vector<Bytes> parts) : m_parts(std::move(parts)) {}

    bool IsAtEnd() const noexcept
    {
        return m_part >= m_parts.size() || (m_part + 1 == m_parts.size() && m_place >= m_parts[m_part].size());
    }

    template <typename Number>
    Number Read()
    {
        std::array<uint8_t, sizeof(Number)> bytes{};
        for (uint8_t& byte : bytes)
        {
            byte = ReadByte();
        }
        Number number{};
        memcpy(&number, bytes.data(), sizeof(number));
        return number;
    }

    // As many letters. In front of them it is written whether they have one byte or two.
    std::wstring ReadLetters(size_t count)
    {
        bool isWide = (Read<uint8_t>() & 1) != 0;
        return ReadLetters(count, isWide);
    }

    std::wstring ReadLetters(size_t count, bool isWide)
    {
        std::wstring text;
        text.reserve(std::min<size_t>(count, 10'000));
        for (size_t i = 0; i < count; ++i)
        {
            if (m_part < m_parts.size() && m_place >= m_parts[m_part].size() && m_part + 1 < m_parts.size())
            {
                ++m_part;
                m_place = 0;
                isWide = (ReadByte() & 1) != 0;
            }
            text += isWide ? static_cast<wchar_t>(Read<uint16_t>()) : static_cast<wchar_t>(ReadByte());
        }
        return text;
    }

    void Skip(size_t count)
    {
        while (count > 0)
        {
            Require(m_part < m_parts.size());
            const size_t here = std::min(count, m_parts[m_part].size() - m_place);
            m_place += here;
            count -= here;
            if (count > 0)
            {
                ++m_part;
                m_place = 0;
            }
        }
    }

private:
    uint8_t ReadByte()
    {
        while (m_part < m_parts.size() && m_place >= m_parts[m_part].size())
        {
            ++m_part;
            m_place = 0;
        }
        Require(m_part < m_parts.size());
        return m_parts[m_part][m_place++];
    }

    std::vector<Bytes> m_parts;
    size_t m_part = 0;
    size_t m_place = 0;
};

// Of 32 bits: a whole number or the more important half of another one, and maybe a hundredth of it
double ToNumber(uint32_t packed) noexcept
{
    double number = 0;
    if ((packed & 2) != 0)
    {
        number = static_cast<int32_t>(packed) >> 2;
    }
    else
    {
        const uint64_t bits = uint64_t{packed & 0xfffffffc} << 32;
        memcpy(&number, &bits, sizeof(number));
    }
    return (packed & 1) != 0 ? number / 100 : number;
}

const wchar_t* NameOfError(uint8_t error) noexcept
{
    switch (error)
    {
    case 0x00:
        return L"#NULL!";
    case 0x07:
        return L"#DIV/0!";
    case 0x0f:
        return L"#VALUE!";
    case 0x17:
        return L"#REF!";
    case 0x1d:
        return L"#NAME?";
    case 0x24:
        return L"#NUM!";
    default:
        return L"#N/A";
    }
}

// A text of the list for all sheets, and from which letter on it has another font
struct LongText
{
    std::wstring letters;
    std::vector<std::pair<uint16_t, uint16_t>> fonts;
};

class OldWorkbookReader
{
public:
    explicit OldWorkbookReader(const StorageFile& storage)
        : m_file(storage.Read(storage.Has(kStream) ? kStream : kOldStream))
    {
        constexpr uint16_t kVersion = 0x600; // Excel 97
        constexpr uint16_t kOldVersion = 0x500;
        Require(m_file.size() > 8 && At<uint16_t>(m_file, 0) == kBegin);
        const auto version = At<uint16_t>(m_file, 4);
        Require(version == kVersion || version == kOldVersion);
        m_isOld = version == kOldVersion;
        ReadBook();
        ReadLooks();
    }

    std::unique_ptr<PrintedPage> Read()
    {
        for (const SheetEntry& entry : OrderOfSheets())
        {
            // If there is nothing in one, another one has to do.
            m_sheet.cells.clear();
            m_sheet.merged.clear();
            m_sheet.columns.clear();
            m_sheet.rows.clear();
            m_shapes.clear();
            m_boxes.clear();
            m_charts.clear();
            m_current = entry.number;
            ReadSheet(entry.place);
            if (entry.isChart && !m_charts.empty())
            {
                const Frame paper = {0, 0, 720, 480};
                auto page = std::make_unique<PrintedPage>(paper.right, paper.bottom);
                DrawChart(*page, ReadChart(m_charts.begin()->second), m_typesetter, paper);
                return page;
            }
            if (!m_sheet.cells.empty() || !m_shapes.empty())
            {
                break;
            }
        }
        AddDrawings();
        return DrawSheet(m_sheet, m_typesetter);
    }

private:
    static constexpr const wchar_t* kStream = L"Workbook";
    static constexpr const wchar_t* kOldStream = L"Book"; // of Excel 5 and 95

    struct SheetEntry
    {
        size_t place = 0;
        size_t number = 0;
        bool isSeen = false;
        bool isChart = false;
    };
    struct BoxText // in a shape
    {
        LongText text;
        Side side = Side::Left;
        Side down = Side::Left;
    };
    struct Font
    {
        Letters letters;
        int color = 0;
    };

    Record ReadRecord(size_t& place) const
    {
        const auto kind = At<uint16_t>(m_file, place);
        const size_t length = At<uint16_t>(m_file, place + 2);
        Require(length <= m_file.size() - place - 4);
        const Record record = {kind, Bytes(m_file).subspan(place + 4, length)};
        place += 4 + length;
        return record;
    }

    // With everything that did not fit into the first one
    std::vector<Bytes> ReadContinued(const Record& first, size_t& place) const
    {
        std::vector<Bytes> parts = {first.data};
        while (place + 4 <= m_file.size() && At<uint16_t>(m_file, place) == kContinued)
        {
            parts.push_back(ReadRecord(place).data);
        }
        return parts;
    }

    // A text behind its length, which has one byte or two. In old versions, the letters have only one.
    std::wstring TextAt(Bytes data, size_t place, bool isLong) const
    {
        const size_t length = isLong ? size_t{At<uint16_t>(data, place)} : size_t{At<uint8_t>(data, place)};
        const Bytes rest = data.subspan(std::min(place + (isLong ? 2 : 1), data.size()));
        if (!m_isOld)
        {
            return length > 0 ? TextReader({rest}).ReadLetters(length) : std::wstring();
        }
        const auto count = static_cast<int>(std::min(length, rest.size()));
        const auto* const letters = reinterpret_cast<const char*>(rest.data());
        std::wstring text(length, L'\0');
        text.resize(static_cast<size_t>(std::max(
            MultiByteToWideChar(m_codePage, 0, letters, count, text.data(), static_cast<int>(text.size())), 0)));
        return text;
    }

    // --- What is the same for all sheets ----------------------------------------------------------------------------

    void ReadBook()
    {
        for (size_t place = 0; place + 4 <= m_file.size();)
        {
            const Record record = ReadRecord(place);
            const Bytes data = record.data;
            switch (record.kind)
            {
            case kEnd:
                return;
            case kPassword:
                THROW_HR(WINCODEC_ERR_UNSUPPORTEDOPERATION);
            case kDates:
                m_sheet.isFrom1904 = At<uint16_t>(data, 0) == 1;
                break;
            case kWindow:
                m_active = At<uint16_t>(data, 10);
                break;
            case kFont:
                m_fonts.push_back(ReadFont(data));
                break;
            case kCodePage:
            {
                constexpr uint16_t kMac = 0x8000;
                const auto page = At<uint16_t>(data, 0);
                m_codePage = page == kMac ? 10000u : page >= 437 && page < kMac ? UINT{page} : m_codePage;
                break;
            }
            case kReferences:
                for (size_t i = 0; !m_isOld && i < At<uint16_t>(data, 0) && 6 * i + 8 <= data.size(); ++i)
                {
                    m_references.push_back(At<uint16_t>(data, 4 + 6 * i));
                }
                break;
            case kFormat:
                m_formats[At<uint16_t>(data, 0)] = ToUtf8(TextAt(data, 2, !m_isOld));
                break;
            case kLook:
                m_lookRecords.push_back(data);
                break;
            case kPalette:
                for (size_t i = 0; i < At<uint16_t>(data, 0) && 4 * i + 6 <= data.size(); ++i)
                {
                    m_palette[8 + static_cast<int>(i)] =
                        0xff000000 | uint32_t{data[4 * i + 2]} << 16 | uint32_t{data[4 * i + 3]} << 8 | data[4 * i + 4];
                }
                break;
            case kSheet:
            {
                constexpr uint8_t kTable = 0;
                constexpr uint8_t kChart = 2;
                const auto kind = At<uint8_t>(data, 5);
                const bool isKnown = kind == kTable || (kind == kChart && !m_isOld);
                m_sheets.push_back(
                    {At<uint32_t>(data, 0), m_sheets.size(), (data[4] & 3) == 0 && isKnown, kind == kChart});
                break;
            }
            case kTexts:
                ReadTexts(ReadContinued(record, place));
                break;
            case kAllDrawings:
                for (const Bytes part : ReadContinued(record, place))
                {
                    m_pictures.insert(m_pictures.end(), part.begin(), part.end());
                }
                break;
            default:
                break;
            }
        }
    }

    Font ReadFont(Bytes data) const
    {
        const auto flags = At<uint16_t>(data, 2);
        constexpr uint16_t kBold = 600;
        Font font{.color = At<uint16_t>(data, 4)};
        font.letters.size = static_cast<float>(At<uint16_t>(data, 0)) / 20;
        font.letters.isItalic = (flags & 2) != 0;
        font.letters.isStruck = (flags & 8) != 0;
        font.letters.isBold = At<uint16_t>(data, 6) >= kBold;
        const auto raised = At<uint16_t>(data, 8);
        font.letters.raised = raised == 1 ? 0.33f : raised == 2 ? -0.14f : 0;
        font.letters.smaller = raised == 1 || raised == 2 ? 0.65f : 1;
        font.letters.isUnderlined = At<uint8_t>(data, 10) != 0;
        font.letters.font = TextAt(data, 14, false);
        return font;
    }

    // Number 4 has never been there.
    Letters LettersOf(int number) const
    {
        const size_t index = static_cast<size_t>(number > 4 ? number - 1 : number);
        Letters letters = {.font = L"Arial", .size = 10};
        if (index < m_fonts.size())
        {
            letters = m_fonts[index].letters;
            letters.color = ColorOf(m_fonts[index].color, kBlack);
        }
        return letters;
    }

    uint32_t ColorOf(int index, uint32_t usual) const
    {
        const auto own = m_palette.find(index);
        return own != m_palette.end() ? own->second : UsualColor(index, usual);
    }

    void ReadTexts(std::vector<Bytes> parts)
    {
        TextReader reader(std::move(parts));
        reader.Skip(4);
        const auto count = reader.Read<uint32_t>();
        constexpr uint32_t kMost = 200'000;
        for (uint32_t i = 0; i < std::min(count, kMost) && !reader.IsAtEnd(); ++i)
        {
            const size_t length = reader.Read<uint16_t>();
            const auto flags = reader.Read<uint8_t>();
            const size_t runs = (flags & 8) != 0 ? reader.Read<uint16_t>() : 0;
            const size_t more = (flags & 4) != 0 ? reader.Read<uint32_t>() : 0;
            LongText text{.letters = reader.ReadLetters(length, (flags & 1) != 0)};
            for (size_t run = 0; run < runs; ++run)
            {
                const auto begin = reader.Read<uint16_t>();
                text.fonts.emplace_back(begin, reader.Read<uint16_t>());
            }
            reader.Skip(more);
            m_texts.push_back(std::move(text));
        }
    }

    void ReadLooks()
    {
        for (const Bytes data : m_lookRecords)
        {
            CellLook look{.letters = LettersOf(At<uint16_t>(data, 0))};
            const int format = At<uint16_t>(data, 2);
            const auto own = m_formats.find(format);
            look.format = own != m_formats.end() ? own->second : std::string(UsualNumberFormat(format));
            const int alignment = At<uint8_t>(data, 6);
            const int across = alignment & 7;
            const int down = alignment >> 4 & 7;
            look.across = across == 0                  ? CellLook::Across::Usual
                          : across == 2 || across == 6 ? CellLook::Across::Middle
                          : across == 3                ? CellLook::Across::Right
                                                       : CellLook::Across::Left;
            look.down = down == 0 ? CellLook::Down::Top : down == 2 ? CellLook::Down::Bottom : CellLook::Down::Middle;
            look.isWrapped = (alignment & 8) != 0;
            const int turned = At<uint8_t>(data, 7);
            if (m_isOld)
            {
                // Two of its bits are the direction, and the lines and colours are in another order.
                const int direction = turned & 3;
                look.turned = direction == 2 ? -90.0f : direction == 3 ? 90.0f : 0.0f;
                const auto area = At<uint32_t>(data, 8);
                const auto lines = At<uint32_t>(data, 12);
                look.edges = {MakeEdge(lines >> 3 & 7, lines >> 16 & 127), MakeEdge(lines & 7, lines >> 9 & 127),
                              MakeEdge(lines >> 6 & 7, lines >> 23 & 127), MakeEdge(area >> 22 & 7, area >> 25 & 127)};
                look.paper = MakePaper(area >> 16 & 63, area & 127, area >> 7 & 127);
                m_sheet.looks.push_back(std::move(look));
                continue;
            }
            look.turned = static_cast<float>(turned <= 90 ? -turned : turned <= 180 ? turned - 90 : 0);
            look.indent = At<uint8_t>(data, 8) & 15;
            const auto sides = At<uint32_t>(data, 10);
            const auto others = At<uint32_t>(data, 14);
            look.edges = {MakeEdge(sides & 15, sides >> 16 & 127), MakeEdge(sides >> 8 & 15, others & 127),
                          MakeEdge(sides >> 4 & 15, sides >> 23 & 127), MakeEdge(sides >> 12 & 15, others >> 7 & 127)};
            const uint32_t colors = At<uint16_t>(data, 18);
            look.paper = MakePaper(others >> 26, colors & 127, colors >> 7 & 127);
            m_sheet.looks.push_back(std::move(look));
        }
    }

    // A pattern with two colours looks like one between them.
    uint32_t MakePaper(uint32_t pattern, uint32_t inkColor, uint32_t paperColor) const
    {
        const uint32_t ink = ColorOf(static_cast<int>(inkColor), kBlack);
        const uint32_t paper = ColorOf(static_cast<int>(paperColor), 0xffffffff);
        constexpr std::array<float, 19> kShares = {0,    1,    0.5f, 0.75f, 0.25f, 0.4f, 0.4f, 0.4f,   0.4f,   0.5f,
                                                   0.6f, 0.3f, 0.3f, 0.3f,  0.3f,  0.4f, 0.4f, 0.125f, 0.0625f};
        return pattern == 0               ? 0
               : pattern == 1             ? ink
               : pattern < kShares.size() ? MixInk(ink, paper, kShares[pattern])
                                          : paper;
    }

    Pen MakeEdge(uint32_t style, uint32_t color) const
    {
        if (style == 0)
        {
            return {};
        }
        const bool isThick = style == 5 || style == 6;
        const bool isMedium = style == 2 || style == 8 || style == 10 || style == 12 || style == 13;
        const bool isBroken = style == 3 || style >= 8;
        return {.color = ColorOf(static_cast<int>(color), kBlack),
                .width = isThick      ? 2.0f
                         : isMedium   ? 1.5f
                         : style == 7 ? 0.4f
                                      : 0.75f,
                .dashes = isBroken     ? Pen::Dashes::Dashes
                          : style == 4 ? Pen::Dashes::Dots
                                       : Pen::Dashes::None};
    }

    // --- One sheet --------------------------------------------------------------------------------------------------

    // Where they begin. The one that was open when somebody stored it comes first.
    std::vector<SheetEntry> OrderOfSheets() const
    {
        std::vector<SheetEntry> order;
        if (m_active < m_sheets.size() && m_sheets[m_active].isSeen)
        {
            order.push_back(m_sheets[m_active]);
        }
        std::ranges::copy_if(m_sheets, std::back_inserter(order), &SheetEntry::isSeen);
        Require(!order.empty());
        return order;
    }

    void Add(int row, int column, SheetCell cell)
    {
        if (row < Sheet::kMostRows && column < Sheet::kMostColumns)
        {
            m_sheet.cells[{row, column}] = std::move(cell);
        }
    }

    SheetCell MakeText(const LongText& text, size_t look) const
    {
        SheetCell cell{.kind = text.letters.empty() ? SheetCell::Kind::Nothing : SheetCell::Kind::Text, .look = look};
        size_t begin = 0;
        std::optional<Letters> letters;
        for (const auto& [place, font] : text.fonts)
        {
            const size_t end = std::clamp<size_t>(place, begin, text.letters.size());
            cell.parts.push_back({text.letters.substr(begin, end - begin), letters});
            begin = end;
            letters = LettersOf(font);
        }
        cell.parts.push_back({text.letters.substr(begin), letters});
        std::erase_if(cell.parts, [](const SheetCell::Part& part) { return part.text.empty(); });
        return cell;
    }

    void ReadSheet(size_t place)
    {
        Require(place < m_file.size() && At<uint16_t>(m_file, place) == kBegin);
        const Letters usual = LettersOf(0);
        const auto toWidth = [&](float letters) { return WidthOfColumn(letters, usual, m_typesetter); };
        constexpr float kSpace = 0.7109375f; // around the letters
        m_sheet.usualWidth = toWidth(8.43f + kSpace);
        CellPlace result; // of the last formula, whose text comes later
        size_t resultLook = 0;
        int depth = 0; // Charts are inside of a sheet, or are one themselves.
        std::vector<OldChartRecord>* chart = nullptr;
        while (place + 4 <= m_file.size())
        {
            const Record record = ReadRecord(place);
            const Bytes data = record.data;
            depth += record.kind == kBegin ? 1 : record.kind == kEnd ? -1 : 0;
            if (depth == 0)
            {
                break;
            }
            if (record.kind == kBegin && AtOrZero<uint16_t>(data, 2) == kIsChart)
            {
                // It belongs to the last shape before it.
                chart = &m_charts[m_shapes.size()];
            }
            else if (record.kind == kEnd)
            {
                chart = nullptr;
            }
            if (chart)
            {
                chart->push_back({record.kind, data});
            }
            if (chart || depth > 1)
            {
                continue;
            }
            const auto rowOf = [&] { return int{At<uint16_t>(data, 0)}; };
            const auto columnOf = [&] { return int{At<uint16_t>(data, 2)}; };
            const auto lookOf = [&] { return size_t{At<uint16_t>(data, 4)}; };
            const auto addNumber = [&](int column, size_t look, double number) {
                Add(rowOf(), column, {.kind = SheetCell::Kind::Number, .number = number, .look = look});
            };
            const auto addTruth = [&](uint8_t value, bool isError) {
                const wchar_t* const text = isError ? NameOfError(value) : value != 0 ? L"TRUE" : L"FALSE";
                Add(rowOf(), columnOf(),
                    {.kind = SheetCell::Kind::Truth, .parts = {{text, std::nullopt}}, .look = lookOf()});
            };
            switch (record.kind)
            {
            case kUsualColumn:
                m_sheet.usualWidth = toWidth(static_cast<float>(At<uint16_t>(data, 0)) + kSpace);
                break;
            case kUsualColumnFine:
                m_sheet.usualWidth = toWidth(static_cast<float>(At<uint16_t>(data, 0)) / 256);
                break;
            case kColumns:
                for (int i = At<uint16_t>(data, 0); i <= std::min<int>(At<uint16_t>(data, 2), Sheet::kMostColumns - 1);
                     ++i)
                {
                    m_sheet.columns[i] = {.points = toWidth(static_cast<float>(At<uint16_t>(data, 4)) / 256),
                                          .isHidden = (At<uint16_t>(data, 8) & 1) != 0};
                }
                break;
            case kUsualRow:
                m_sheet.usualHeight = std::max(static_cast<float>(At<uint16_t>(data, 2)) / 20, 1.0f);
                break;
            case kRow:
            {
                constexpr uint16_t kIsUsual = 0x8000;
                const auto height = At<uint16_t>(data, 6);
                m_sheet.rows[rowOf()] = {
                    .points = (height & kIsUsual) != 0 ? std::nullopt : std::optional(static_cast<float>(height) / 20),
                    .isHidden = (At<uint16_t>(data, 12) & 0x20) != 0};
                break;
            }
            case kNumber:
                addNumber(columnOf(), lookOf(), At<double>(data, 6));
                break;
            case kShortNumber:
                addNumber(columnOf(), lookOf(), ToNumber(At<uint32_t>(data, 6)));
                break;
            case kSeveralNumbers:
                for (size_t i = 0; 6 * i + 12 <= data.size(); ++i)
                {
                    addNumber(columnOf() + static_cast<int>(i), At<uint16_t>(data, 4 + 6 * i),
                              ToNumber(At<uint32_t>(data, 6 + 6 * i)));
                }
                break;
            case kEmpty:
                Add(rowOf(), columnOf(), {.look = lookOf()});
                break;
            case kSeveralEmpty:
                for (size_t i = 0; 2 * i + 8 <= data.size(); ++i)
                {
                    Add(rowOf(), columnOf() + static_cast<int>(i), {.look = At<uint16_t>(data, 4 + 2 * i)});
                }
                break;
            case kTextOfList:
            {
                const size_t text = At<uint32_t>(data, 6);
                Add(rowOf(), columnOf(), MakeText(text < m_texts.size() ? m_texts[text] : LongText(), lookOf()));
                break;
            }
            case kText:
            {
                Add(rowOf(), columnOf(), MakeText({.letters = TextAt(data, 6, true)}, lookOf()));
                break;
            }
            case kOldLongText:
            {
                LongText text{.letters = TextAt(data, 6, true)};
                const size_t fonts = 8 + size_t{At<uint16_t>(data, 6)};
                for (size_t i = 0; i < AtOrZero<uint8_t>(data, fonts) && fonts + 2 * i + 3 <= data.size(); ++i)
                {
                    text.fonts.emplace_back(data[fonts + 2 * i + 1], data[fonts + 2 * i + 2]);
                }
                Add(rowOf(), columnOf(), MakeText(text, lookOf()));
                break;
            }
            case kTruth:
                addTruth(At<uint8_t>(data, 6), At<uint8_t>(data, 7) != 0);
                break;
            case kFormula:
            {
                const uint8_t kind = At<uint8_t>(data, 6);
                if (At<uint16_t>(data, 12) != 0xffff)
                {
                    addNumber(columnOf(), lookOf(), At<double>(data, 6));
                }
                else if (kind == 1 || kind == 2)
                {
                    addTruth(At<uint8_t>(data, 8), kind == 2);
                }
                else
                {
                    Add(rowOf(), columnOf(), {.look = lookOf()});
                    result = {rowOf(), columnOf()};
                    resultLook = lookOf();
                }
                break;
            }
            case kResultText:
            {
                std::vector<Bytes> parts = ReadContinued(record, place);
                if (m_isOld)
                {
                    Add(result.row, result.column, MakeText({.letters = TextAt(data, 0, true)}, resultLook));
                    break;
                }
                parts[0] = parts[0].subspan(std::min<size_t>(parts[0].size(), 2));
                TextReader reader(std::move(parts));
                Add(result.row, result.column,
                    MakeText({.letters = reader.ReadLetters(At<uint16_t>(data, 0))}, resultLook));
                break;
            }
            case kMerged:
                for (size_t i = 0; i < At<uint16_t>(data, 0) && 8 * i + 10 <= data.size(); ++i)
                {
                    const auto number = [&](size_t which) { return int{At<uint16_t>(data, 2 + 8 * i + 2 * which)}; };
                    if (number(0) < Sheet::kMostRows && number(2) < Sheet::kMostColumns)
                    {
                        m_sheet.merged.push_back({{number(0), number(2)}, {number(1), number(3)}});
                    }
                }
                break;
            case kView:
                m_sheet.hasGrid = (At<uint16_t>(data, 0) & 2) != 0;
                m_sheet.hasTitles = (At<uint16_t>(data, 0) & 4) != 0;
                break;
            case kDrawing:
                for (const Bytes part : ReadContinued(record, place))
                {
                    m_shapes.insert(m_shapes.end(), part.begin(), part.end());
                }
                break;
            case kBoxText:
                // So does this.
                m_boxes[m_shapes.size()] = ReadBoxText(ReadContinued(record, place));
                break;
            default:
                break;
            }
        }
    }

    static BoxText ReadBoxText(std::vector<Bytes> parts)
    {
        const Bytes about = parts[0];
        const auto switches = AtOrZero<uint16_t>(about, 0);
        const size_t length = AtOrZero<uint16_t>(about, 10);
        const size_t fonts = AtOrZero<uint16_t>(about, 12) / 8;
        const auto sideOf = [](int number) {
            return number == 2 ? Side::Middle : number == 3 ? Side::Right : number == 4 ? Side::Both : Side::Left;
        };
        BoxText box{.side = sideOf(switches >> 1 & 7), .down = sideOf(switches >> 4 & 7)};
        if (length == 0 || parts.size() < 2)
        {
            return box;
        }
        // The fonts are in the last part, and the letters in all the others.
        const Bytes looks = parts.size() > 2 ? parts.back() : Bytes();
        parts.erase(parts.begin());
        parts.resize(std::max<size_t>(parts.size() - (looks.empty() ? 0 : 1), 1));
        box.text.letters = TextReader(std::move(parts)).ReadLetters(length);
        for (size_t i = 0; i < fonts && 8 * i + 8 <= looks.size(); ++i)
        {
            box.text.fonts.emplace_back(At<uint16_t>(looks, 8 * i), At<uint16_t>(looks, 8 * i + 2));
        }
        return box;
    }

    // What is in a shape is not in its records, but was read right after them.
    void DrawInside(PrintedPage& page, const OldShape& shape, Bytes records, const Frame& frame)
    {
        constexpr uint16_t kTextBox = 0xf00d;
        const auto placeOf = [&](Bytes part) {
            return static_cast<size_t>(part.data() + part.size() - m_shapes.data());
        };
        if (const auto chart = m_charts.find(placeOf(records)); chart != m_charts.end())
        {
            DrawChart(page, ReadChart(chart->second), m_typesetter, frame);
            return;
        }
        const OldRecord record = FindOldRecord(records, kTextBox);
        const auto found = record.kind == kTextBox ? m_boxes.find(placeOf(record.data)) : m_boxes.end();
        if (found == m_boxes.end())
        {
            return;
        }
        const BoxText& box = found->second;
        std::vector<Block> blocks(1);
        const auto begin = [&](const Letters& letters) {
            blocks.back().paragraph = Paragraph{.end = letters, .side = box.side};
        };
        begin(LettersOf(0));
        for (const SheetCell::Part& part : MakeText(box.text, 0).parts)
        {
            const Letters letters = part.letters.value_or(LettersOf(0));
            for (size_t place = 0; place <= part.text.size();)
            {
                const size_t end = std::min(part.text.find(L'\n', place), part.text.size());
                blocks.back().paragraph->pieces.push_back(
                    {.text = part.text.substr(place, end - place), .letters = letters});
                blocks.back().paragraph->end = letters;
                if (end < part.text.size())
                {
                    blocks.emplace_back();
                    begin(letters);
                }
                place = end + 1;
            }
        }
        const auto [inside, side] = FindOldText(shape, frame);
        LaidText(m_typesetter, std::move(blocks), inside.Width()).Draw(page, inside, box.down);
    }

    Chart ReadChart(const std::vector<OldChartRecord>& records) const
    {
        const OldChartTable table = {
            .colorOf = [this](int number) { return ColorOf(number, 0); },
            .formatOf =
                [this](int number) {
                    const auto own = m_formats.find(number);
                    return own != m_formats.end() ? own->second : std::string(UsualNumberFormat(number));
                },
            .cellAt = [this](int reference, const CellPlace& place) -> const SheetCell* {
                const bool isHere = static_cast<size_t>(reference) < m_references.size() &&
                                    m_references[static_cast<size_t>(reference)] == m_current;
                const auto cell = isHere ? m_sheet.cells.find(place) : m_sheet.cells.end();
                return cell != m_sheet.cells.end() ? &cell->second : nullptr;
            },
            .formatOfCell =
                [this](const SheetCell& cell) {
                    return cell.look < m_sheet.looks.size() ? m_sheet.looks[cell.look].format : std::string();
                }};
        return ReadOldChart(records, table);
    }

    void AddDrawings()
    {
        const auto draw = [this](PrintedPage& page, const OldShape& shape, Bytes records, const Frame& frame) {
            DrawInside(page, shape, records, frame);
        };
        const auto colorOf = [this](uint32_t number) { return ColorOf(static_cast<int>(number), 0); };
        m_drawings = OldDrawings({.colorOf = colorOf, .typesetter = &m_typesetter}, draw);
        m_drawings.Add(m_pictures);
        m_drawings.Add(m_shapes);
        for (const auto& [number, place] : m_drawings.Places())
        {
            if (place.size() < 18)
            {
                continue;
            }
            // The shares are written in units of 1024 and 256.
            const auto readCorner = [&, about = place](size_t begin) {
                const auto at = [&](size_t which) { return At<uint16_t>(about, begin + 2 * which); };
                return SheetDrawing::Corner{.column = at(0),
                                            .row = at(2),
                                            .shareX = static_cast<float>(at(1)) / 1024,
                                            .shareY = static_cast<float>(at(3)) / 256};
            };
            m_sheet.drawings.push_back({.first = readCorner(2),
                                        .last = readCorner(10),
                                        .draw = [this, shape = number](PrintedPage& page, const Frame& frame) {
                                            m_drawings.Draw(page, shape, frame);
                                        }});
        }
    }

    const std::vector<uint8_t> m_file;
    std::vector<uint8_t> m_pictures;   // of all sheets
    std::vector<uint8_t> m_shapes;     // of this one
    std::map<size_t, BoxText> m_boxes; // Both belong to the shape that ends there.
    std::map<size_t, std::vector<OldChartRecord>> m_charts;
    OldDrawings m_drawings;
    Typesetter m_typesetter;
    Sheet m_sheet;
    std::vector<SheetEntry> m_sheets;
    std::vector<Font> m_fonts;
    std::vector<LongText> m_texts;
    std::vector<Bytes> m_lookRecords;
    std::map<int, std::string> m_formats;
    std::map<int, uint32_t> m_palette;
    std::vector<size_t> m_references; // to which sheet each of them goes
    size_t m_active = 0;
    size_t m_current = 0;
    bool m_isOld = false;
    UINT m_codePage = 1252;
};

} // namespace

bool IsOldWorkbook(const StorageFile& storage) noexcept
{
    return storage.Has(L"Workbook") || storage.Has(L"Book");
}

std::unique_ptr<PictureReader> OpenOldWorkbook(const StorageFile& storage)
{
    return OldWorkbookReader(storage).Read();
}

} // namespace lc
