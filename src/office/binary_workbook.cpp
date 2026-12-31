#include "pch.h"

#include "office/binary_workbook.h"
#include "common/text.h"
#include "office/biff.h"
#include "office/bytes.h"
#include "office/sheet_parts.h"

namespace lc
{
namespace
{

constexpr uint32_t kBlack = 0xff000000;
constexpr uint32_t kWhite = 0xffffffff;

enum Kind : uint32_t
{
    kRow = 0,
    kEmpty = 1,
    kShortNumber = 2,
    kError = 3,
    kTruth = 4,
    kNumber = 5,
    kText = 6,
    kTextOfList = 7,
    kTextResult = 8, // of a formula
    kNumberResult = 9,
    kTruthResult = 10,
    kErrorResult = 11,
    kFirstNextCell = 12, // From here on, the same kinds follow again, for cells beside the last one.
    kLastNextCell = 18,
    kListedText = 19,
    kFont = 43,
    kFormat = 44,
    kPaper = 45,
    kEdges = 46,
    kLook = 47,
    kColumns = 60,
    kRichText = 62,
    kView = 137,
    kBookSettings = 153,
    kSheet = 156,
    kWindow = 158,
    kMerged = 176,
    kTable = 343,
    kPaletteColor = 475,
    kUsualSizes = 485,
    kTableStyle = 513,
    kDrawing = 550,
    kLooks = 617,
    kEndOfLooks = 618,
    kTableOfSheet = 661,
};

using Edges = decltype(CellLook::edges);

struct Record
{
    uint32_t kind = 0;
    Bytes data;
};

class Records
{
public:
    explicit Records(Bytes data) noexcept : m_rest(data) {}

    // Nothing at the end
    std::optional<Record> Next()
    {
        if (m_rest.empty())
        {
            return std::nullopt;
        }
        const uint32_t kind = ReadNumber(2);
        const uint32_t length = ReadNumber(4);
        Require(length <= m_rest.size());
        const Record record = {kind, m_rest.first(length)};
        m_rest = m_rest.subspan(length);
        return record;
    }

private:
    // 7 bits in every byte. The highest one says that there is another one.
    uint32_t ReadNumber(int most)
    {
        uint32_t number = 0;
        bool goesOn = true;
        for (int i = 0; i < most && goesOn; ++i)
        {
            const uint32_t byte = At<uint8_t>(m_rest, 0);
            m_rest = m_rest.subspan(1);
            number |= (byte & 127) << 7 * i;
            goesOn = (byte & 128) != 0;
        }
        return number;
    }

    Bytes m_rest;
};

// Behind the number of its letters. The place goes behind it.
std::wstring ReadText(Bytes data, size_t& place)
{
    constexpr uint32_t kNone = 0xffffffff;
    const auto length = At<uint32_t>(data, place);
    place += sizeof(length);
    if (length == kNone || length == 0)
    {
        return {};
    }
    Require(length <= (data.size() - place) / sizeof(wchar_t));
    std::wstring text(length, L'\0');
    memcpy(text.data(), &data[place], length * sizeof(wchar_t));
    place += length * sizeof(wchar_t);
    return text;
}

LongText ReadLongText(Bytes data, size_t place)
{
    constexpr uint8_t kHasFonts = 1;
    const auto flags = At<uint8_t>(data, place++);
    LongText text{.letters = ReadText(data, place)};
    const uint32_t fonts = (flags & kHasFonts) != 0 ? AtOrZero<uint32_t>(data, place) : 0;
    for (size_t i = 0; i < fonts && place + 4 * i + 8 <= data.size(); ++i)
    {
        text.fonts.emplace_back(At<uint16_t>(data, place + 4 + 4 * i), At<uint16_t>(data, place + 6 + 4 * i));
    }
    return text;
}

std::string FindBook(const ZipFile& archive)
{
    const std::string name = Part::FindMain(archive);
    return archive.Find(name) ? name : "xl/workbook.bin";
}

class BinaryWorkbookReader
{
public:
    explicit BinaryWorkbookReader(const ZipFile& archive)
        : m_archive(archive), m_book(archive, FindBook(archive)), m_theme(Part(archive, m_book.FileOfType("/theme"))),
          m_drawings(archive, m_theme, m_typesetter)
    {
        ReadBook();
        const Part styles(archive, m_book.FileOfType("/styles"));
        ReadLooks(styles.Data());
        const Part texts(archive, m_book.FileOfType("/sharedStrings"));
        ReadTexts(texts.Data());
    }

    std::unique_ptr<PrintedPage> Read()
    {
        const Letters usual = LettersOf(0);
        constexpr float kUsualDigits = 9.140625f; // with the space around them
        bool isThere = false;
        for (const std::string& name : OrderOfSheets())
        {
            const Part page(m_archive, name);
            if (page.Data().empty())
            {
                continue;
            }
            // If there is nothing in one, another one has to do.
            isThere = true;
            m_sheet.cells.clear();
            m_sheet.merged.clear();
            m_sheet.styled.clear();
            m_sheet.columns.clear();
            m_sheet.rows.clear();
            m_sheet.usualWidth = WidthOfColumn(kUsualDigits, usual, m_typesetter);
            ReadSheet(page);
            if (!m_sheet.cells.empty() || !m_sheet.drawings.empty())
            {
                break;
            }
        }
        Require(isThere);
        return DrawSheet(m_sheet, m_typesetter);
    }

private:
    struct SheetEntry
    {
        std::string file;
        bool isSeen = false;
    };

    // --- What is the same for all sheets ----------------------------------------------------------------------------

    void ReadBook()
    {
        Records records(m_book.Data());
        while (const std::optional<Record> record = records.Next())
        {
            const Bytes data = record->data;
            if (record->kind == kBookSettings)
            {
                m_sheet.isFrom1904 = (At<uint32_t>(data, 0) & 1) != 0;
            }
            else if (record->kind == kWindow)
            {
                m_active = At<uint32_t>(data, 24);
            }
            else if (record->kind == kSheet)
            {
                size_t place = 8;
                const std::string id = ToUtf8(ReadText(data, place));
                m_sheets.push_back({m_book.FileOfId(id), At<uint32_t>(data, 0) == 0});
            }
        }
    }

    // The one that was open when somebody stored it comes first.
    std::vector<std::string> OrderOfSheets() const
    {
        std::vector<std::string> order;
        if (m_active < m_sheets.size() && m_sheets[m_active].isSeen)
        {
            order.push_back(m_sheets[m_active].file);
        }
        for (const SheetEntry& sheet : m_sheets)
        {
            if (sheet.isSeen)
            {
                order.push_back(sheet.file);
            }
        }
        Require(!order.empty());
        return order;
    }

    void ReadTexts(Bytes file)
    {
        constexpr size_t kMost = 500'000;
        Records records(file);
        while (const std::optional<Record> record = records.Next())
        {
            if (record->kind == kListedText && m_texts.size() < kMost)
            {
                m_texts.push_back(ReadLongText(record->data, 0));
            }
        }
    }

    // --- Looks ------------------------------------------------------------------------------------------------------

    uint32_t ColorAt(Bytes data, size_t place, uint32_t usual) const
    {
        enum : int
        {
            kOfPalette = 1,
            kOwn = 2,
            kOfTheme = 3,
        };
        const int kind = At<uint8_t>(data, place) >> 1;
        const int index = At<uint8_t>(data, place + 1);
        constexpr float kMost = 32767;
        const float tint = static_cast<float>(At<int16_t>(data, place + 2)) / kMost;
        const auto rgb = At<uint32_t>(data, place + 4);
        const bool isOwnPalette = static_cast<size_t>(index) < m_palette.size();
        const uint32_t color = kind == kOfPalette && isOwnPalette ? m_palette[static_cast<size_t>(index)]
                               : kind == kOfPalette               ? UsualColor(index, usual)
                               : kind == kOwn                     ? FromBytes(rgb)
                               : kind == kOfTheme                 ? ColorOfTheme(index, m_theme)
                                                                  : usual;
        return ChangeTint(color, tint);
    }

    // Red comes first.
    static uint32_t FromBytes(uint32_t rgb) noexcept
    {
        return 0xff000000 | (rgb & 0xff) << 16 | (rgb & 0xff00) | (rgb >> 16 & 0xff);
    }

    Letters ReadFont(Bytes data) const
    {
        constexpr uint16_t kBold = 600;
        const auto flags = At<uint16_t>(data, 2);
        const auto raised = At<uint16_t>(data, 6);
        size_t place = 21;
        Letters letters{.font = ReadText(data, place),
                        .size = static_cast<float>(At<uint16_t>(data, 0)) / 20,
                        .color = ColorAt(data, 12, kBlack)};
        letters.isItalic = (flags & 2) != 0;
        letters.isStruck = (flags & 8) != 0;
        letters.isBold = At<uint16_t>(data, 4) >= kBold;
        letters.isUnderlined = At<uint8_t>(data, 8) != 0;
        letters.raised = raised == 1 ? 0.33f : raised == 2 ? -0.14f : 0;
        letters.smaller = raised == 1 || raised == 2 ? 0.65f : 1;
        return letters;
    }

    Letters LettersOf(int number) const
    {
        const auto index = static_cast<size_t>(number);
        return index < m_fonts.size() ? m_fonts[index] : Letters{.font = L"Calibri", .size = 11, .color = kBlack};
    }

    uint32_t ReadPaper(Bytes data) const
    {
        constexpr uint32_t kGradient = 40;
        constexpr size_t kFirstStop = 68;
        const auto pattern = At<uint32_t>(data, 0);
        if (pattern == kGradient)
        {
            return data.size() > kFirstStop ? ColorAt(data, kFirstStop, 0) : 0;
        }
        return MakePaper(pattern, ColorAt(data, 4, kBlack), ColorAt(data, 12, kWhite));
    }

    Edges ReadEdges(Bytes data) const
    {
        const auto read = [&](size_t place) {
            return MakeEdge(At<uint8_t>(data, place), ColorAt(data, place + 2, kBlack));
        };
        return {read(21), read(1), read(31), read(11)};
    }

    void ReadLooks(Bytes file)
    {
        std::map<int, std::string> formats;
        std::vector<uint32_t> papers;
        std::vector<Edges> edges;
        std::vector<Bytes> looks;
        bool isForCells = false; // There are others for styles with a name.
        Records records(file);
        while (const std::optional<Record> record = records.Next())
        {
            const Bytes data = record->data;
            switch (record->kind)
            {
            case kPaletteColor:
                m_palette.push_back(FromBytes(At<uint32_t>(data, 0)));
                break;
            case kFont:
                m_fonts.push_back(ReadFont(data));
                break;
            case kFormat:
            {
                size_t place = 2;
                formats[At<uint16_t>(data, 0)] = ToUtf8(ReadText(data, place));
                break;
            }
            case kPaper:
                papers.push_back(ReadPaper(data));
                break;
            case kEdges:
                edges.push_back(ReadEdges(data));
                break;
            case kLooks:
            case kEndOfLooks:
                isForCells = record->kind == kLooks;
                break;
            case kLook:
                if (isForCells)
                {
                    looks.push_back(data);
                }
                break;
            default:
                break;
            }
        }
        for (const Bytes data : looks)
        {
            CellLook look{.letters = LettersOf(At<uint16_t>(data, 4))};
            const int format = At<uint16_t>(data, 2);
            const auto own = formats.find(format);
            look.format = own != formats.end() ? own->second : std::string(UsualNumberFormat(format));
            const size_t paper = At<uint16_t>(data, 6);
            look.paper = paper < papers.size() ? papers[paper] : 0;
            const size_t edge = At<uint16_t>(data, 8);
            look.edges = edge < edges.size() ? edges[edge] : Edges();
            look.turned = ToTurn(At<uint8_t>(data, 10));
            look.indent = std::min<int>(At<uint8_t>(data, 11), 50);
            const int flags = At<uint16_t>(data, 12);
            look.across = ToAcross(flags & 7);
            look.down = ToDown(flags >> 3 & 7);
            look.isWrapped = (flags & 0x40) != 0;
            m_sheet.looks.push_back(std::move(look));
        }
        if (m_sheet.looks.empty())
        {
            m_sheet.looks.push_back({.letters = LettersOf(0)});
        }
    }

    // --- One sheet --------------------------------------------------------------------------------------------------

    SheetCell ReadCell(uint32_t kind, Bytes data, size_t place, size_t look) const
    {
        const auto makeText = [&](const LongText& text) {
            return MakeTextCell(text, look, [this](int font) { return LettersOf(font); });
        };
        const auto makeTruth = [&](const wchar_t* text) {
            return SheetCell{.kind = SheetCell::Kind::Truth, .parts = {{text, std::nullopt}}, .look = look};
        };
        switch (kind)
        {
        case kShortNumber:
            return {
                .kind = SheetCell::Kind::Number, .number = FromShortNumber(At<uint32_t>(data, place)), .look = look};
        case kNumber:
        case kNumberResult:
            return {.kind = SheetCell::Kind::Number, .number = At<double>(data, place), .look = look};
        case kError:
        case kErrorResult:
            return makeTruth(NameOfError(At<uint8_t>(data, place)));
        case kTruth:
        case kTruthResult:
            return makeTruth(At<uint8_t>(data, place) != 0 ? L"TRUE" : L"FALSE");
        case kText:
        case kTextResult:
            return makeText({.letters = ReadText(data, place)});
        case kRichText:
            return makeText(ReadLongText(data, place));
        case kTextOfList:
        {
            const size_t text = At<uint32_t>(data, place);
            return makeText(text < m_texts.size() ? m_texts[text] : LongText());
        }
        default:
            return {.look = look};
        }
    }

    void ReadSheet(const Part& page)
    {
        const auto toWidth = [&](float letters) { return WidthOfColumn(letters, LettersOf(0), m_typesetter); };
        int row = 0;
        int column = 0;
        Records records(page.Data());
        while (const std::optional<Record> record = records.Next())
        {
            const Bytes data = record->data;
            const uint32_t kind = record->kind;
            const bool isNext = kind >= kFirstNextCell && kind <= kLastNextCell;
            if ((kind > kRow && kind <= kLastNextCell) || kind == kRichText)
            {
                // The column is left out if it is the next one.
                column = isNext ? column + 1 : At<int32_t>(data, 0);
                const size_t place = isNext ? 0 : 4;
                const size_t look = At<uint32_t>(data, place) & 0xffffff;
                if (row >= 0 && row < Sheet::kMostRows && column >= 0 && column < Sheet::kMostColumns)
                {
                    m_sheet.cells[{row, column}] = ReadCell(isNext ? kind - kFirstNextCell + kEmpty : kind, data,
                                                            place + 4, look < m_sheet.looks.size() ? look : 0);
                }
                continue;
            }
            switch (kind)
            {
            case kRow:
                row = At<int32_t>(data, 0);
                column = -1;
                if (row >= 0 && row < Sheet::kMostRows)
                {
                    constexpr uint8_t kIsHidden = 0x10;
                    const auto height = AtOrZero<uint16_t>(data, 8); // Some programs leave it out.
                    m_sheet.rows[row] = {.points =
                                             height > 0 ? std::optional(static_cast<float>(height) / 20) : std::nullopt,
                                         .isHidden = (AtOrZero<uint8_t>(data, 11) & kIsHidden) != 0};
                }
                break;
            case kColumns:
                for (int i = std::max(At<int32_t>(data, 0), 0);
                     i <= std::min<int>(At<int32_t>(data, 4), Sheet::kMostColumns - 1); ++i)
                {
                    m_sheet.columns[i] = {.points = toWidth(static_cast<float>(At<uint32_t>(data, 8)) / 256),
                                          .isHidden = (At<uint16_t>(data, 16) & 1) != 0};
                }
                break;
            case kUsualSizes:
            {
                constexpr uint32_t kNone = 0xffffffff;
                constexpr float kSpace = 0.7109375f; // around the letters
                const auto width = At<uint32_t>(data, 0);
                m_sheet.usualWidth = toWidth(width != kNone ? static_cast<float>(width) / 256
                                                            : static_cast<float>(At<uint16_t>(data, 4)) + kSpace);
                m_sheet.usualHeight = std::max(static_cast<float>(At<uint16_t>(data, 6)) / 20, 1.0f);
                break;
            }
            case kView:
                m_sheet.hasGrid = (At<uint16_t>(data, 0) & 4) != 0;
                m_sheet.hasTitles = (At<uint16_t>(data, 0) & 8) != 0;
                break;
            case kMerged:
                if (const CellArea area = AreaAt(data);
                    area.first.row < Sheet::kMostRows && area.first.column < Sheet::kMostColumns)
                {
                    m_sheet.merged.push_back(area);
                }
                break;
            case kDrawing:
            case kTableOfSheet:
            {
                size_t place = 0;
                const std::string file = page.FileOfId(ToUtf8(ReadText(data, place)));
                if (kind == kDrawing)
                {
                    m_drawings.Read(file, m_sheet);
                }
                else
                {
                    const Part table(m_archive, file);
                    ReadTable(table.Data());
                }
                break;
            }
            default:
                break;
            }
        }
    }

    static CellArea AreaAt(Bytes data)
    {
        const auto number = [&](size_t index) { return At<int32_t>(data, 4 * index); };
        return {{number(0), number(2)}, {number(1), number(3)}};
    }

    // A part of the sheet with a style that has a name
    void ReadTable(Bytes file)
    {
        CellArea area;
        bool hasTitles = true;
        Records records(file);
        while (const std::optional<Record> record = records.Next())
        {
            const Bytes data = record->data;
            if (record->kind == kTable)
            {
                area = AreaAt(data);
                hasTitles = At<uint32_t>(data, 24) != 0;
            }
            else if (record->kind == kTableStyle)
            {
                constexpr uint16_t kHasStripes = 4;
                size_t place = 2;
                if (std::optional<Sheet::StyledArea> styled = StyleOfTable(ToUtf8(ReadText(data, place)), m_theme))
                {
                    styled->area = area;
                    styled->hasTitles = hasTitles;
                    styled->hasStripes = (At<uint16_t>(data, 0) & kHasStripes) != 0;
                    m_sheet.styled.push_back(*styled);
                }
            }
        }
    }

    const ZipFile& m_archive;
    Part m_book;
    Theme m_theme;
    Typesetter m_typesetter;
    SheetDrawings m_drawings;
    Sheet m_sheet;
    std::vector<SheetEntry> m_sheets;
    size_t m_active = 0;
    std::vector<LongText> m_texts;
    std::vector<uint32_t> m_palette; // if it is not the usual one
    std::vector<Letters> m_fonts;
};

} // namespace

bool IsBinaryWorkbook(const ZipFile& archive) noexcept
{
    try
    {
        const std::string name = FindBook(archive);
        return archive.Find(name) && name.ends_with("workbook.bin");
    }
    CATCH_LOG();
    return false;
}

std::unique_ptr<PictureReader> OpenBinaryWorkbook(const ZipFile& archive)
{
    return BinaryWorkbookReader(archive).Read();
}

} // namespace lc
