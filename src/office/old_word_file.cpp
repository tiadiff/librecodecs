#include "pch.h"

#include "office/old_word_file.h"
#include "image/storage_file.h"
#include "office/bytes.h"
#include "office/format.h"
#include "office/old_drawing.h"
#include "office/rows.h"

#include <cmath>
#include <functional>
#include <map>

namespace lc
{
namespace
{

Bytes PartOfData(Bytes data, size_t begin, size_t length)
{
    Require(begin <= data.size() && length <= data.size() - begin);
    return data.subspan(begin, length);
}

float FromTwips(int number) noexcept
{
    return static_cast<float>(number) / 20;
}

// Colours are written like 0xbbggrr, or as a number between 0 and 16.
uint32_t FromColor(uint32_t color) noexcept
{
    return color >> 24 != 0 ? kAutomatic : 0xff000000 | (color & 255) << 16 | (color & 0xff00) | (color >> 16 & 255);
}

uint32_t FromIndex(int index) noexcept
{
    constexpr std::array<uint32_t, 17> kColors = {0,        0x000000, 0x0000ff, 0x00ffff, 0x00ff00, 0xff00ff,
                                                  0xff0000, 0xffff00, 0xffffff, 0x000080, 0x008080, 0x008000,
                                                  0x800080, 0x800000, 0x808000, 0x808080, 0xc0c0c0};
    return index > 0 && index < static_cast<int>(kColors.size()) ? kColors[static_cast<size_t>(index)] | 0xff000000
                                                                 : kAutomatic;
}

// How much of a pattern is ink
float ShareOfPattern(int pattern) noexcept
{
    constexpr std::array<float, 14> kShares = {0,    1,    0.05f, 0.1f, 0.2f,  0.25f, 0.3f,
                                               0.4f, 0.5f, 0.6f,  0.7f, 0.75f, 0.8f,  0.9f};
    return pattern >= 0 && pattern < static_cast<int>(kShares.size()) ? kShares[static_cast<size_t>(pattern)] : 0.35f;
}

uint32_t ReadPaper(Bytes shading)
{
    const uint32_t ink = FromColor(At<uint32_t>(shading, 0));
    const uint32_t paper = FromColor(At<uint32_t>(shading, 4));
    const int pattern = At<uint16_t>(shading, 8);
    return pattern == 0 ? paper : MixInk(ink, paper, ShareOfPattern(pattern));
}

uint32_t ReadOldPaper(uint16_t shading) noexcept
{
    const uint32_t ink = FromIndex(shading & 31);
    const uint32_t paper = FromIndex(shading >> 5 & 31);
    const int pattern = shading >> 10;
    return pattern == 0 || pattern == 63 ? paper : MixInk(ink, paper, ShareOfPattern(pattern));
}

struct Edge : RowEdge
{
    float distance = 0;
};

Edge MakeEdge(int width, int kind, uint32_t color, int distance) noexcept
{
    const bool isThere = kind != 0 && kind != 255 && width != 255;
    const Pen pen = {.color = isThere ? (color != 0 ? color : 0xff000000) : 0,
                     .width = std::max(static_cast<float>(width) / 8, 0.25f) * (kind == 3 ? 2.0f : 1.0f),
                     .dashes = kind == 6                 ? Pen::Dashes::Dots
                               : kind == 7 || kind == 22 ? Pen::Dashes::Dashes
                                                         : Pen::Dashes::None};
    return {{pen, isThere}, static_cast<float>(distance & 31)};
}

Edge ReadEdge(Bytes edge)
{
    return MakeEdge(At<uint8_t>(edge, 4), At<uint8_t>(edge, 5), FromColor(At<uint32_t>(edge, 0)), At<uint8_t>(edge, 6));
}

Edge ReadOldEdge(Bytes edge)
{
    return MakeEdge(At<uint8_t>(edge, 0), At<uint8_t>(edge, 1), FromIndex(At<uint8_t>(edge, 2)), At<uint8_t>(edge, 3));
}

// Everything that differs from the usual is a list of numbers, each with a value behind it.
template <typename Work>
void ForEachChange(Bytes changes, const Work& work)
{
    while (changes.size() >= 2)
    {
        const auto number = At<uint16_t>(changes, 0);
        changes = changes.subspan(2);
        constexpr std::array<size_t, 8> kLengths = {1, 1, 2, 4, 2, 2, 0, 3};
        size_t length = kLengths[number >> 13];
        size_t header = 0;
        if (number >> 13 == 6)
        {
            constexpr uint16_t kTable = 0xd608; // which has a longer length
            constexpr uint16_t kTabs = 0xc615;
            header = number == kTable ? 2 : 1;
            if (changes.size() < header)
            {
                return;
            }
            length = number == kTable ? std::max<size_t>(At<uint16_t>(changes, 0), 1) - 1 : At<uint8_t>(changes, 0);
            if (number == kTabs && length == 255)
            {
                const size_t removed = AtOrZero<uint8_t>(changes, 1);
                const size_t added = AtOrZero<uint8_t>(changes, 2 + 4 * removed);
                length = 2 + 4 * removed + 3 * added;
            }
        }
        if (length > changes.size() - header)
        {
            return;
        }
        work(number, changes.subspan(header, length));
        changes = changes.subspan(header + length);
    }
}

class OldWordReader
{
public:
    explicit OldWordReader(const StorageFile& storage)
        : m_file(storage.Read(L"WordDocument")), m_data(storage.Read(L"Data"))
    {
        constexpr uint16_t kFirstVersion = 0xc1; // Word 97
        constexpr uint16_t kIsEncrypted = 0x100;
        constexpr uint16_t kIsSecondTable = 0x200;
        Require(m_file.size() > 0x200 && At<uint16_t>(m_file, 0) == 0xa5ec && At<uint16_t>(m_file, 2) >= kFirstVersion);
        const auto flags = At<uint16_t>(m_file, 10);
        THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, (flags & kIsEncrypted) != 0);
        m_table = storage.Read((flags & kIsSecondTable) != 0 ? L"1Table" : L"0Table");
        ReadPieces();
        ReadFonts();
        ReadStyles();
        ReadLists();
        m_usual.letters.color = kAutomatic;
        m_usual.letters.font = FontOf(m_usualFont);
        const auto writeText = [this](PrintedPage& page, const OldShape& shape, Bytes, const Frame& frame) {
            const auto [inside, side] = FindOldText(shape, frame);
            WriteText(page, shape.Get(OldShape::kText) >> 16, inside, side);
        };
        m_shapes = OldDrawings({.typesetter = &m_typesetter}, writeText);
        m_shapes.UseFile(m_file);
        m_shapes.AddDocument(PartOf(50));
    }

    std::unique_ptr<PrintedPage> Read()
    {
        ReadSetup();
        const Frame page = {0, 0, m_width, m_height};
        const Frame margins = {m_left, std::abs(m_top), m_width - m_right, m_height - std::abs(m_bottom)};
        Require(margins.Width() > 10 && margins.Height() > 10);
        m_usual.paragraph.grid = m_grid;
        auto printed = std::make_unique<PrintedPage>(m_width, m_height);

        std::pair<float, float> space = {margins.top, margins.bottom};
        for (const bool isAbove : {true, false})
        {
            const std::vector<Block> blocks = ReadBeside(isAbove);
            if (blocks.empty())
            {
                continue;
            }
            const auto lay = [&](float top) {
                Flow flow(m_typesetter, page, margins, top, Flow::kEndless);
                flow.Put(blocks);
                return flow;
            };
            const float height = lay(0).Bottom();
            const float top = isAbove ? m_headerPlace : page.bottom - m_footerPlace - height;
            lay(top).Draw(*printed, 0, 0);
            space.first = isAbove && m_top >= 0 ? std::max(space.first, top + height) : space.first;
            space.second =
                isAbove || m_bottom < 0 ? space.second : std::max(std::min(space.second, top), space.first + 20);
        }

        const auto length = At<uint32_t>(m_file, 0x4c);
        m_isFirstPage = true;
        std::vector<Block> blocks;
        ReadBlocks(0, length, blocks);
        std::vector<std::pair<float, float>> columns;
        const float width =
            (margins.Width() - m_columnSpace * static_cast<float>(m_columns - 1)) / static_cast<float>(m_columns);
        for (int i = 0; i < m_columns; ++i)
        {
            const float left = margins.left + (width + m_columnSpace) * static_cast<float>(i);
            columns.emplace_back(left, left + std::max(width, 1.0f));
        }
        const auto lay = [&](float bottom) {
            auto flow = std::make_unique<Flow>(m_typesetter, page, margins, space.first, bottom);
            flow->UseColumns(columns);
            flow->Put(blocks);
            return flow;
        };
        DrawWithNotes(*printed, m_typesetter, margins, space.first, space.second, lay,
                      [&](const std::vector<int>& numbers) { return ReadNotes(numbers); });
        return printed;
    }

private:
    static constexpr int kDeepest = 20;

    // One of the parts that are listed at the beginning of the file
    Bytes PartOf(size_t index) const
    {
        const size_t place = 0x9a + 8 * index;
        const auto begin = AtOrZero<uint32_t>(m_file, place);
        const auto length = AtOrZero<uint32_t>(m_file, place + 4);
        return begin <= m_table.size() && length <= m_table.size() - begin ? Bytes(m_table).subspan(begin, length)
                                                                           : Bytes();
    }

    // --- Letters ----------------------------------------------------------------------------------------------------

    // Whoever changes a text adds a piece at the end of the file. So its beginning may be anywhere.
    struct TextPiece
    {
        uint32_t begin = 0; // counted in letters
        uint32_t end = 0;
        uint32_t place = 0; // in the file
        bool isNarrow = false;
    };

    void ReadPieces()
    {
        Bytes list = PartOf(33);
        while (list.size() >= 3 && list[0] == 1)
        {
            list = list.subspan(std::min<size_t>(3 + size_t{At<uint16_t>(list, 1)}, list.size()));
        }
        Require(list.size() > 5 && list[0] == 2);
        const Bytes pieces = PartOfData(list, 5, At<uint32_t>(list, 1));
        const size_t count = (pieces.size() - std::min<size_t>(pieces.size(), 4)) / 12;
        for (size_t i = 0; i < count; ++i)
        {
            constexpr uint32_t kIsNarrow = 0x40000000;
            const auto place = At<uint32_t>(pieces, 4 * (count + 1) + 8 * i + 2);
            const bool isNarrow = (place & kIsNarrow) != 0;
            const uint32_t begin = place & ~kIsNarrow;
            m_pieces.push_back({.begin = At<uint32_t>(pieces, 4 * i),
                                .end = At<uint32_t>(pieces, 4 * i + 4),
                                .place = isNarrow ? begin / 2 : begin,
                                .isNarrow = isNarrow});
        }
        Require(!m_pieces.empty());
    }

    const TextPiece* FindPiece(uint32_t letter) const noexcept
    {
        const auto found = std::ranges::find_if(
            m_pieces, [&](const TextPiece& piece) { return letter >= piece.begin && letter < piece.end; });
        return found != m_pieces.end() ? &*found : nullptr;
    }

    uint32_t PlaceOf(uint32_t letter) const noexcept
    {
        const TextPiece* const piece = FindPiece(letter);
        return piece ? piece->place + (letter - piece->begin) * (piece->isNarrow ? 1 : 2) : 0;
    }

    wchar_t LetterAt(uint32_t letter) const
    {
        const TextPiece* const piece = FindPiece(letter);
        Require(piece != nullptr);
        const uint32_t place = PlaceOf(letter);
        if (!piece->isNarrow)
        {
            return static_cast<wchar_t>(At<uint16_t>(m_file, place));
        }
        const auto byte = At<uint8_t>(m_file, place);
        if (byte < 0x80 || byte > 0x9f)
        {
            return byte;
        }
        const auto narrow = static_cast<char>(byte);
        wchar_t wide = L' ';
        constexpr UINT kWestern = 1252;
        MultiByteToWideChar(kWestern, 0, &narrow, 1, &wide, 1);
        return wide;
    }

    // --- Pages of changes -------------------------------------------------------------------------------------------

    // The changes for a place in the file, and where they end. They are in pages with 512 bytes.
    struct Changes
    {
        Bytes list;
        uint32_t end = 0;
        int style = 0; // of a paragraph
    };

    Changes FindChanges(size_t part, uint32_t place, bool isParagraph) const
    {
        constexpr size_t kPage = 512;
        const Bytes pages = PartOf(part);
        const size_t count = (pages.size() - std::min<size_t>(pages.size(), 4)) / 8;
        size_t first = 0;
        size_t last = count;
        while (first + 1 < last)
        {
            const size_t middle = (first + last) / 2;
            (At<uint32_t>(pages, 4 * middle) <= place ? first : last) = middle;
        }
        Changes changes{.end = place + 1};
        if (count == 0 || At<uint32_t>(pages, 4 * first) > place || At<uint32_t>(pages, 4 * first + 4) <= place)
        {
            return changes;
        }
        const size_t number = At<uint32_t>(pages, 4 * (count + 1) + 4 * first) & 0x3fffff;
        const Bytes page = PartOfData(m_file, number * kPage, kPage);
        const size_t runs = page[kPage - 1];
        const size_t entry = isParagraph ? 13 : 1;
        for (size_t i = 0; i < runs; ++i)
        {
            const auto end = At<uint32_t>(page, 4 * i + 4);
            if (At<uint32_t>(page, 4 * i) > place || end <= place)
            {
                continue;
            }
            changes.end = end;
            size_t offset = size_t{2} * At<uint8_t>(page, 4 * (runs + 1) + entry * i);
            if (offset == 0)
            {
                return changes; // Everything is as usual.
            }
            size_t length = At<uint8_t>(page, offset++);
            if (!isParagraph)
            {
                changes.list = PartOfData(page, offset, length);
                return changes;
            }
            length = length != 0 ? 2 * length - 1 : size_t{2} * At<uint8_t>(page, offset++);
            const Bytes all = PartOfData(page, offset, std::min(length, kPage - offset));
            changes.style = AtOrZero<uint16_t>(all, 0);
            changes.list = all.subspan(std::min<size_t>(all.size(), 2));
            return changes;
        }
        return changes;
    }

    // --- Fonts, styles and lists ------------------------------------------------------------------------------------

    void ReadFonts()
    {
        const Bytes list = PartOf(15);
        const size_t count = AtOrZero<uint16_t>(list, 0);
        size_t place = 4;
        for (size_t i = 0; i < count && place < list.size(); ++i)
        {
            const size_t length = size_t{list[place]} + 1;
            constexpr size_t kName = 40;
            std::wstring name;
            for (size_t j = place + kName; j + 2 <= std::min(place + length, list.size()); j += 2)
            {
                const auto letter = static_cast<wchar_t>(At<uint16_t>(list, j));
                if (letter == 0)
                {
                    break;
                }
                name += letter;
            }
            m_fonts.push_back(std::move(name));
            place += length;
        }
    }

    std::wstring FontOf(int index) const
    {
        const bool isKnown =
            index >= 0 && static_cast<size_t>(index) < m_fonts.size() && !m_fonts[static_cast<size_t>(index)].empty();
        return isKnown ? m_fonts[static_cast<size_t>(index)] : L"Times New Roman";
    }

    struct Style
    {
        int base = -1;
        Bytes paragraph;
        Bytes letters;
        Bytes table;
    };

    void ReadStyles()
    {
        const Bytes list = PartOf(1);
        const size_t header = AtOrZero<uint16_t>(list, 0);
        const size_t count = AtOrZero<uint16_t>(list, 2);
        const size_t fixed = AtOrZero<uint16_t>(list, 4);
        m_usualFont = AtOrZero<uint16_t>(list, 14);
        size_t place = 2 + header;
        for (size_t i = 0; i < count && place + 2 <= list.size(); ++i)
        {
            const size_t length = At<uint16_t>(list, place);
            const Bytes data = PartOfData(list, place + 2, std::min(length, list.size() - place - 2));
            place += 2 + length;
            Style style;
            if (data.size() > fixed + 2)
            {
                constexpr int kNoStyle = 0xfff;
                const auto kind = At<uint16_t>(data, 2);
                style.base = kind >> 4 == kNoStyle ? -1 : kind >> 4;
                const int parts = At<uint16_t>(data, 4) & 15;
                size_t next = fixed + 2 + 2 * (size_t{At<uint16_t>(data, fixed)} + 1); // behind the name
                std::vector<Bytes> changes;
                for (int part = 0; part < parts && next + 2 <= data.size(); ++part)
                {
                    const size_t size = At<uint16_t>(data, next);
                    changes.push_back(PartOfData(data, next + 2, std::min(size, data.size() - next - 2)));
                    next += 2 + size + size % 2;
                }
                constexpr int kParagraph = 1;
                constexpr int kLetters = 2;
                constexpr int kTable = 3;
                const auto partAt = [&](size_t index) { return index < changes.size() ? changes[index] : Bytes(); };
                const auto withoutNumber = [](Bytes part) { return part.subspan(std::min<size_t>(part.size(), 2)); };
                if ((kind & 15) == kParagraph)
                {
                    style.paragraph = withoutNumber(partAt(0));
                    style.letters = partAt(1);
                }
                else if ((kind & 15) == kLetters)
                {
                    style.letters = partAt(0);
                }
                else if ((kind & 15) == kTable)
                {
                    style.table = partAt(0);
                    style.paragraph = withoutNumber(partAt(1));
                    style.letters = partAt(2);
                }
            }
            m_styles.push_back(style);
        }
    }

    struct Level
    {
        int first = 1;
        int kind = 0;
        int behind = 0; // a tab, a space or nothing
        Bytes paragraph;
        Bytes letters;
        std::wstring text; // with the numbers 0 to 8 for the levels
    };
    struct List
    {
        std::array<Level, 9> levels;
        std::array<int, 9> numbers{};
        std::array<bool, 9> hasBegun{};
    };

    void ReadLists()
    {
        const Bytes known = PartOf(73);
        const size_t count = AtOrZero<uint16_t>(known, 0);
        // The levels are behind the lists, and nobody says how long they are.
        const size_t begin = AtOrZero<uint32_t>(m_file, 0x9a + 8 * 73);
        Bytes levels = begin < m_table.size() ? Bytes(m_table).subspan(begin) : Bytes();
        levels = levels.subspan(std::min(levels.size(), 2 + 28 * count));
        std::map<uint32_t, size_t> lists;
        for (size_t i = 0; i < count && 2 + 28 * (i + 1) <= known.size(); ++i)
        {
            const Bytes about = known.subspan(2 + 28 * i, 28);
            const bool isSimple = (about[26] & 1) != 0;
            List list;
            for (size_t level = 0; level < (isSimple ? 1u : 9u) && levels.size() >= 30; ++level)
            {
                Level& made = list.levels[level];
                made.first = At<int32_t>(levels, 0);
                made.kind = levels[4];
                made.behind = levels[15];
                const size_t letters = levels[24];
                const size_t paragraph = levels[25];
                if (levels.size() < 30 + letters + paragraph)
                {
                    break;
                }
                made.paragraph = levels.subspan(28, paragraph);
                made.letters = levels.subspan(28 + paragraph, letters);
                const size_t length = At<uint16_t>(levels, 28 + paragraph + letters);
                const size_t text = 30 + paragraph + letters;
                for (size_t j = 0; j < length && text + 2 * j + 2 <= levels.size(); ++j)
                {
                    made.text += static_cast<wchar_t>(At<uint16_t>(levels, text + 2 * j));
                }
                levels = levels.subspan(std::min(levels.size(), text + 2 * length));
            }
            lists[At<uint32_t>(about, 0)] = m_lists.size();
            m_lists.push_back(std::move(list));
        }
        const Bytes used = PartOf(74);
        const size_t uses = AtOrZero<uint32_t>(used, 0);
        for (size_t i = 0; i < uses && 4 + 16 * (i + 1) <= used.size(); ++i)
        {
            const auto found = lists.find(At<uint32_t>(used, 4 + 16 * i));
            m_usedLists.push_back(found != lists.end() ? found->second : SIZE_MAX);
        }
    }

    // Null if there is none.
    List* FindList(const Format& format)
    {
        const size_t number = format.list.empty() ? 0 : static_cast<size_t>(std::max(atoi(format.list.c_str()), 0));
        const size_t index = number > 0 && number <= m_usedLists.size() ? m_usedLists[number - 1] : SIZE_MAX;
        return index < m_lists.size() ? &m_lists[index] : nullptr;
    }

    // --- How everything looks ---------------------------------------------------------------------------------------

    void ApplyLetters(Bytes changes, Format& format, const Letters& style, int depth = 0)
    {
        Letters& letters = format.letters;
        const auto readSwitch = [](Bytes value, bool isOnInStyle) {
            const uint8_t number = value[0];
            return number == 0x80 ? isOnInStyle : number == 0x81 ? !isOnInStyle : number != 0;
        };
        ForEachChange(changes, [&](uint16_t number, Bytes value) {
            switch (number)
            {
            case 0x4a30: // a style for letters
                if (depth < kDeepest)
                {
                    ApplyStyleOfLetters(At<uint16_t>(value, 0), format, depth + 1);
                }
                break;
            case 0x0835:
                letters.isBold = readSwitch(value, style.isBold);
                break;
            case 0x0836:
                letters.isItalic = readSwitch(value, style.isItalic);
                break;
            case 0x0837:
            case 0x2a53:
                letters.isStruck = readSwitch(value, style.isStruck);
                break;
            case 0x083a:
                letters.isSmallCapital = readSwitch(value, style.isSmallCapital);
                break;
            case 0x083b:
                letters.isCapital = readSwitch(value, style.isCapital);
                break;
            case 0x083c: // hidden
                format.isHidden = readSwitch(value, false);
                break;
            case 0x0800: // deleted, but somebody wanted to see that
                format.isHidden = format.isHidden || value[0] != 0;
                break;
            case 0x085a:
                letters.isRightToLeft = value[0] != 0;
                break;
            case 0x2a3e:
                letters.isUnderlined = value[0] != 0;
                break;
            case 0x2a42:
                letters.color = FromIndex(value[0]);
                break;
            case 0x6870:
                letters.color = FromColor(At<uint32_t>(value, 0));
                break;
            case 0x4a43:
                letters.size = std::max(static_cast<float>(At<uint16_t>(value, 0)) / 2, 0.5f);
                break;
            case 0x4845:
                letters.raised = static_cast<float>(At<int16_t>(value, 0)) / 2 / letters.size;
                break;
            case 0x2a48:
            {
                constexpr float kSmaller = 0.65f;
                letters.raised = value[0] == 1 ? 0.33f : value[0] == 2 ? -0.14f : 0;
                letters.smaller = value[0] == 1 || value[0] == 2 ? kSmaller : 1;
                break;
            }
            case 0x4a4f:
                letters.font = FontOf(At<uint16_t>(value, 0));
                break;
            case 0x4a50:
                letters.eastern = FontOf(At<uint16_t>(value, 0));
                break;
            case 0x2a0c:
                letters.marker = FromIndex(value[0]);
                break;
            case 0x4866:
                letters.marker = ReadOldPaper(At<uint16_t>(value, 0));
                break;
            case 0xca71:
                letters.marker = ReadPaper(value);
                break;
            case 0x8840:
                letters.between = FromTwips(At<int16_t>(value, 0));
                break;
            case 0x6a03: // where a picture is
                m_picture = At<uint32_t>(value, 0);
                break;
            case 0x6a09: // a letter of a font for signs
                m_symbolFont = FontOf(At<uint16_t>(value, 0));
                m_symbol = static_cast<wchar_t>(At<uint16_t>(value, 2));
                break;
            case 0x0855:
                m_isSpecial = value[0] != 0;
                break;
            default:
                break;
            }
        });
    }

    void ApplyTabs(Bytes value, bool hasRanges, Paragraph& paragraph) const
    {
        const size_t removed = AtOrZero<uint8_t>(value, 0);
        for (size_t i = 0; i < removed; ++i)
        {
            const float place = FromTwips(AtOrZero<int16_t>(value, 1 + 2 * i));
            std::erase_if(paragraph.tabs, [&](const Tab& tab) { return std::abs(tab.place - place) < 1.5f; });
        }
        const size_t begin = 1 + (hasRanges ? 4 : 2) * removed;
        const size_t added = AtOrZero<uint8_t>(value, begin);
        for (size_t i = 0; i < added; ++i)
        {
            const float place = FromTwips(AtOrZero<int16_t>(value, begin + 1 + 2 * i));
            const int kind = AtOrZero<uint8_t>(value, begin + 1 + 2 * added + i);
            constexpr std::array<wchar_t, 8> kLeaders = {0, L'.', L'-', L'_', L'_', L'·', 0, 0};
            const int side = kind & 7;
            if (side < 4)
            {
                std::erase_if(paragraph.tabs, [&](const Tab& tab) { return std::abs(tab.place - place) < 0.1f; });
                paragraph.tabs.push_back({.place = place,
                                          .side = side == 1   ? Side::Middle
                                                  : side >= 2 ? Side::Right
                                                              : Side::Left,
                                          .leader = kLeaders[static_cast<size_t>(kind >> 3 & 7)]});
            }
        }
        std::ranges::sort(paragraph.tabs, {}, &Tab::place);
    }

    void ApplyParagraph(Bytes changes, Format& format)
    {
        Paragraph& paragraph = format.paragraph;
        // A list says how far to the right its paragraphs begin, but they may say something else.
        bool hasList = false;
        ForEachChange(changes, [&](uint16_t number, Bytes value) {
            hasList = hasList || number == 0x460b;
            format.list = number == 0x460b ? std::to_string(At<int16_t>(value, 0)) : format.list;
            format.level = number == 0x260a ? std::min<int>(value[0], 8) : format.level;
        });
        if (List* const list = hasList && !m_isInList ? FindList(format) : nullptr)
        {
            m_isInList = true;
            ApplyParagraph(list->levels[static_cast<size_t>(format.level)].paragraph, format);
            m_isInList = false;
        }
        ForEachChange(changes, [&](uint16_t number, Bytes value) {
            const auto twips = [&] { return FromTwips(At<int16_t>(value, 0)); };
            const auto setEdge = [&](size_t side, const Edge& edge) {
                format.edges[side] = edge.pen;
                format.distances[side] = edge.distance;
            };
            switch (number)
            {
            case 0x2403:
            case 0x2461:
                paragraph.side = value[0] == 1   ? Side::Middle
                                 : value[0] == 2 ? Side::Right
                                 : value[0] == 0 ? Side::Left
                                                 : Side::Both;
                break;
            case 0x2407:
                format.beginsPage = value[0] != 0;
                break;
            case 0xc60d:
                ApplyTabs(value, false, paragraph);
                break;
            case 0xc615:
                ApplyTabs(value, true, paragraph);
                break;
            case 0x840e:
            case 0x845d:
                paragraph.right = twips();
                break;
            case 0x840f:
            case 0x845e:
                paragraph.left = twips();
                break;
            case 0x8411:
            case 0x8460:
                paragraph.first = twips();
                break;
            case 0x6412:
            {
                const float height = twips();
                const bool isShare = At<int16_t>(value, 2) != 0;
                paragraph.lineHeight = isShare      ? LineHeight{LineHeight::Kind::Times, height / 12}
                                       : height < 0 ? LineHeight{LineHeight::Kind::Exactly, -height}
                                                    : LineHeight{LineHeight::Kind::AtLeast, height};
                break;
            }
            case 0xa413:
                paragraph.before = FromTwips(At<uint16_t>(value, 0));
                break;
            case 0xa414:
                paragraph.after = FromTwips(At<uint16_t>(value, 0));
                break;
            case 0x245b:
                paragraph.isBeforeAutomatic = value[0] != 0;
                break;
            case 0x245c:
                paragraph.isAfterAutomatic = value[0] != 0;
                break;
            case 0x6424:
                setEdge(1, ReadOldEdge(value));
                break;
            case 0x6425:
                setEdge(0, ReadOldEdge(value));
                break;
            case 0x6426:
                setEdge(3, ReadOldEdge(value));
                break;
            case 0x6427:
                setEdge(2, ReadOldEdge(value));
                break;
            case 0xc64e:
                setEdge(1, ReadEdge(value));
                break;
            case 0xc64f:
                setEdge(0, ReadEdge(value));
                break;
            case 0xc650:
                setEdge(3, ReadEdge(value));
                break;
            case 0xc651:
                setEdge(2, ReadEdge(value));
                break;
            case 0x442d:
                format.paper = ReadOldPaper(At<uint16_t>(value, 0));
                break;
            case 0xc64d:
                format.paper = ReadPaper(value);
                break;
            case 0x2441:
                paragraph.isRightToLeft = value[0] != 0;
                break;
            case 0x246d:
                format.isCloseToSame = value[0] != 0;
                break;
            case 0x2447: // whether lines have the distance of the grid
                paragraph.grid = value[0] != 0 ? paragraph.grid : 0;
                break;
            default:
                break;
            }
        });
        constexpr float kAutomaticSpace = 14;
        paragraph.before = paragraph.isBeforeAutomatic ? kAutomaticSpace : paragraph.before;
        paragraph.after = paragraph.isAfterAutomatic ? kAutomaticSpace : paragraph.after;
    }

    void ApplyStyle(int index, Format& format, int depth = 0)
    {
        if (index < 0 || static_cast<size_t>(index) >= m_styles.size() || depth > kDeepest)
        {
            return;
        }
        const Style& style = m_styles[static_cast<size_t>(index)];
        ApplyStyle(style.base, format, depth + 1);
        ApplyParagraph(style.paragraph, format);
        ApplyLetters(style.letters, format, Letters(format.letters), depth);
    }

    void ApplyStyleOfLetters(int index, Format& format, int depth)
    {
        if (static_cast<size_t>(index) < m_styles.size() && depth < kDeepest)
        {
            const Style& style = m_styles[static_cast<size_t>(index)];
            ApplyStyleOfLetters(style.base < 0 ? INT_MAX : style.base, format, depth + 1);
            ApplyLetters(style.letters, format, Letters(format.letters), depth + 1);
        }
    }

    void ApplyRow(Bytes changes, RowLook& row, int depth = 0) const
    {
        ForEachChange(changes, [&](uint16_t number, Bytes value) {
            switch (number)
            {
            case 0x563a: // the style of the table
                for (int style = At<uint16_t>(value, 0);
                     static_cast<size_t>(style) < m_styles.size() && depth < kDeepest;)
                {
                    ApplyRow(m_styles[static_cast<size_t>(style)].table, row, kDeepest);
                    break;
                }
                break;
            case 0x5400:
            case 0x548a:
                row.side = value[0] == 1 ? Side::Middle : value[0] == 2 ? Side::Right : Side::Left;
                break;
            case 0x9602:
                row.margin = FromTwips(At<int16_t>(value, 0));
                break;
            case 0x9407:
            {
                const float height = FromTwips(At<int16_t>(value, 0));
                row.height = std::abs(height);
                row.isExact = height < 0;
                break;
            }
            case 0xd605: // top, left, bottom, right, and inside
            case 0xd613:
                for (size_t i = 0; i < 6; ++i)
                {
                    constexpr std::array<size_t, 6> kPlaces = {1, 0, 3, 2, 4, 5};
                    const size_t size = number == 0xd605 ? 4 : 8;
                    row.edges[kPlaces[i]] = size == 4 ? ReadOldEdge(PartOfData(value, size * i, size))
                                                      : ReadEdge(PartOfData(value, size * i, size));
                }
                break;
            case 0xd608:
                ReadCells(value, row);
                break;
            case 0xd609:
                for (size_t i = 0; i < std::min(value.size() / 2, row.cells.size()); ++i)
                {
                    row.cells[i].paper = ReadOldPaper(At<uint16_t>(value, 2 * i));
                }
                break;
            case 0xd612:
            case 0xd616:
            case 0xd60c:
            {
                // They are in three parts, because a length only has 8 bits.
                const size_t first = number == 0xd612 ? 0 : number == 0xd616 ? 22 : 44;
                for (size_t i = 0; i < value.size() / 10 && first + i < row.cells.size(); ++i)
                {
                    row.cells[first + i].paper = ReadPaper(PartOfData(value, 10 * i, 10));
                }
                break;
            }
            default:
                break;
            }
        });
    }

    static void ReadCells(Bytes value, RowLook& row)
    {
        const size_t count = AtOrZero<uint8_t>(value, 0);
        row.left = FromTwips(AtOrZero<int16_t>(value, 1));
        row.cells.clear();
        for (size_t i = 0; i < count; ++i)
        {
            RowLook::CellLook cell{.right = FromTwips(AtOrZero<int16_t>(value, 3 + 2 * i))};
            const size_t about = 1 + 2 * (count + 1) + 20 * i;
            if (about + 20 <= value.size())
            {
                const auto flags = At<uint16_t>(value, about);
                cell.isFirstMerged = (flags & 1) != 0;
                cell.isMerged = (flags & 2) != 0;
                cell.isContinued = (flags & 0x20) != 0 && (flags & 0x40) == 0;
                const int side = flags >> 7 & 3;
                cell.side = side == 1 ? Side::Middle : side == 2 ? Side::Right : Side::Left;
                constexpr std::array<size_t, 4> kPlaces = {1, 0, 3, 2};
                for (size_t edge = 0; edge < 4; ++edge)
                {
                    cell.edges[kPlaces[edge]] = ReadOldEdge(value.subspan(about + 4 + 4 * edge, 4));
                }
            }
            row.cells.push_back(cell);
        }
    }

    // --- The page ---------------------------------------------------------------------------------------------------

    void ReadSetup()
    {
        const Bytes sections = PartOf(6);
        const size_t count = (sections.size() - std::min<size_t>(sections.size(), 4)) / 16;
        if (count == 0)
        {
            return;
        }
        const size_t place = At<uint32_t>(sections, 4 * (count + 1) + 2);
        if (place >= m_file.size())
        {
            return;
        }
        ForEachChange(PartOfData(m_file, place + 2, At<uint16_t>(m_file, place)), [&](uint16_t number, Bytes value) {
            const auto twips = [&] { return FromTwips(At<int16_t>(value, 0)); };
            switch (number)
            {
            case 0xb01f:
                m_width = std::max(twips(), 36.0f);
                break;
            case 0xb020:
                m_height = std::max(twips(), 36.0f);
                break;
            case 0xb021:
                m_left = twips();
                break;
            case 0xb022:
                m_right = twips();
                break;
            case 0x9023:
                m_top = twips();
                break;
            case 0x9024:
                m_bottom = twips();
                break;
            case 0xb017:
                m_headerPlace = twips();
                break;
            case 0xb018:
                m_footerPlace = twips();
                break;
            case 0x500b:
                m_columns = std::clamp(At<uint16_t>(value, 0) + 1, 1, 20);
                break;
            case 0x900c:
                m_columnSpace = twips();
                break;
            case 0x300a:
                m_isFirstOther = value[0] != 0;
                break;
            case 0x5032:
                m_hasGrid = value[0] == 1 || value[0] == 2;
                break;
            case 0x9031:
                m_grid = twips();
                break;
            default:
                break;
            }
        });
        m_grid = m_hasGrid ? m_grid : 0;
    }

    // The number of the note to which a letter refers. 0 if that is not on the same page.
    int FindNote(uint32_t letter) const
    {
        const Bytes list = PartOf(2);
        const size_t count = (list.size() - std::min<size_t>(list.size(), 4)) / 6;
        for (size_t i = 0; i < count; ++i)
        {
            if (At<uint32_t>(list, 4 * i) == letter)
            {
                return static_cast<int>(i) + 1;
            }
        }
        return 0;
    }

    // Their texts are behind that of the document.
    std::vector<Block> ReadNotes(const std::vector<int>& numbers)
    {
        const Bytes list = PartOf(3);
        const auto before = At<uint32_t>(m_file, 0x4c);
        std::vector<Block> blocks;
        for (const int number : numbers)
        {
            const auto begin = AtOrZero<uint32_t>(list, 4 * static_cast<size_t>(number) - 4);
            const auto end = AtOrZero<uint32_t>(list, 4 * static_cast<size_t>(number));
            m_fields.clear();
            m_note = number;
            if (end > begin)
            {
                ReadBlocks(before + begin, before + end, blocks);
            }
        }
        m_note = 0;
        return blocks;
    }

    // What is above or below the text on the first page
    std::vector<Block> ReadBeside(bool isAbove)
    {
        const Bytes stories = PartOf(11);
        const size_t kind = m_isFirstOther ? (isAbove ? 10 : 11) : (isAbove ? 7 : 9);
        std::vector<Block> blocks;
        if (stories.size() < 4 * (kind + 2))
        {
            return blocks;
        }
        // It is behind the text and the notes.
        const uint32_t before = At<uint32_t>(m_file, 0x4c) + At<uint32_t>(m_file, 0x50);
        const auto begin = At<uint32_t>(stories, 4 * kind);
        const auto end = At<uint32_t>(stories, 4 * kind + 4);
        if (end > begin + 1)
        {
            ReadBlocks(before + begin, before + end - 1, blocks); // Another end of a paragraph is behind it.
        }
        return blocks;
    }

    // --- Paragraphs and tables --------------------------------------------------------------------------------------

    void ReadBlocks(uint32_t begin, uint32_t end, std::vector<Block>& blocks)
    {
        constexpr uint32_t kLongest = 60'000; // far more than there can be on a page
        constexpr size_t kMostBlocks = 500;
        end = std::min(end, begin + kLongest);
        std::vector<OldRow> rows;
        std::vector<std::vector<Block>> cells(1);
        bool hasLetters = false;
        for (uint32_t first = begin; first < end && blocks.size() < kMostBlocks;)
        {
            uint32_t last = first;
            wchar_t letter = 0;
            for (; last < end; ++last)
            {
                letter = LetterAt(last);
                if (letter == L'\r' || letter == L'\a' || letter == L'\f')
                {
                    break;
                }
            }
            const Changes changes = FindChanges(13, PlaceOf(std::min(last, end - 1)), true);
            bool isInTable = false;
            bool isRowEnd = false;
            ForEachChange(changes.list, [&](uint16_t number, Bytes value) {
                isInTable = isInTable || (number == 0x2416 && value[0] != 0);
                isRowEnd = isRowEnd || (number == 0x2417 && value[0] != 0);
            });
            if (isRowEnd)
            {
                OldRow row{.cells = std::move(cells)};
                row.cells.pop_back(); // Nothing is behind the last one.
                ApplyRow(changes.list, row.look);
                rows.push_back(std::move(row));
                cells = std::vector<std::vector<Block>>(1);
                first = last + 1;
                continue;
            }
            if (!isInTable && !rows.empty())
            {
                blocks.push_back(MakeTable(rows));
                rows.clear();
                hasLetters = true;
            }
            Block block = ReadParagraph(first, last, changes);
            const bool isNewPage = block.beginsPage && hasLetters && m_isFirstPage && !isInTable;
            if (isNewPage)
            {
                break;
            }
            hasLetters = hasLetters || !block.paragraph->pieces.empty() || !block.floats.empty();
            const bool isNothing = letter == L'\f' && last == first; // only the end of a page
            if (!isNothing || isInTable)
            {
                (isInTable ? cells.back() : blocks).push_back(std::move(block));
            }
            if (letter == L'\a' && isInTable)
            {
                cells.emplace_back();
            }
            first = last + 1;
            if (letter == L'\f' && hasLetters && m_isFirstPage && !IsContinuous(first))
            {
                break;
            }
        }
        if (!rows.empty())
        {
            blocks.push_back(MakeTable(rows));
        }
    }

    // Whether what begins there is still on the same page
    bool IsContinuous(uint32_t begin) const
    {
        const Bytes sections = PartOf(6);
        const size_t count = (sections.size() - std::min<size_t>(sections.size(), 4)) / 16;
        for (size_t i = 1; i < count; ++i)
        {
            const size_t place = At<uint32_t>(sections, 4 * (count + 1) + 12 * i + 2);
            if (At<uint32_t>(sections, 4 * i) != begin || place >= m_file.size())
            {
                continue;
            }
            bool isContinuous = false;
            ForEachChange(
                PartOfData(m_file, place + 2, At<uint16_t>(m_file, place)),
                [&](uint16_t number, Bytes value) { isContinuous = number == 0x3009 ? value[0] == 0 : isContinuous; });
            return isContinuous;
        }
        return false;
    }

    Block ReadParagraph(uint32_t begin, uint32_t end, const Changes& changes)
    {
        Format format = m_usual;
        ApplyStyle(changes.style, format);
        ApplyParagraph(changes.list, format);
        Format mark = format;
        ApplyLetters(FindChanges(12, PlaceOf(end), false).list, mark, format.letters);
        Block block{.paragraph = format.paragraph,
                    .paper = format.paper,
                    .edges = format.edges,
                    .distances = format.distances,
                    .style = std::to_string(changes.style),
                    .isCloseToSame = format.isCloseToSame,
                    .beginsPage = format.beginsPage};
        block.paragraph->end = mark.letters;
        AddNumber(mark, *block.paragraph);

        for (uint32_t letter = begin; letter < end;)
        {
            const TextPiece* const piece = FindPiece(letter);
            Require(piece != nullptr);
            const uint32_t place = PlaceOf(letter);
            const Changes own = FindChanges(12, place, false);
            const uint32_t size = piece->isNarrow ? 1 : 2;
            const uint32_t length = std::max((own.end - std::min(own.end, place)) / size, 1u);
            const uint32_t last = std::min({end, piece->end, letter + length});
            Format look = format;
            m_isSpecial = false;
            m_picture = UINT32_MAX;
            m_symbol = 0;
            ApplyLetters(own.list, look, format.letters);
            ReadRun(letter, last, look, block);
            letter = last;
        }
        const uint32_t automatic = IsDark(format.paper) ? 0xffffffff : 0xff000000;
        for (Piece& piece : block.paragraph->pieces)
        {
            piece.letters.color = piece.letters.color == kAutomatic ? automatic : piece.letters.color;
        }
        return block;
    }

    void ReadRun(uint32_t begin, uint32_t end, const Format& look, Block& block)
    {
        std::wstring text;
        const auto finish = [&] {
            if (!text.empty() && !look.isHidden)
            {
                block.paragraph->pieces.push_back({.text = std::move(text), .letters = look.letters});
            }
            text.clear();
        };
        for (uint32_t i = begin; i < end; ++i)
        {
            const wchar_t letter = LetterAt(i);
            // Fields begin with how they are calculated, and end with the result.
            if (letter == 0x13 || letter == 0x14 || letter == 0x15)
            {
                if (letter == 0x13)
                {
                    m_fields.push_back(false);
                    m_field.clear();
                }
                else if (!m_fields.empty())
                {
                    if (letter == 0x14)
                    {
                        m_fields.back() = true;
                        const size_t first = m_field.find_first_not_of(L' ');
                        m_isPageNumber = first != m_field.npos && m_field.substr(first, 4) == L"PAGE" &&
                                         m_field.substr(first, 7) != L"PAGEREF";
                        text += m_isPageNumber ? L"1" : L"";
                    }
                    else
                    {
                        m_fields.pop_back();
                        m_isPageNumber = false;
                    }
                }
                continue;
            }
            if (std::ranges::find(m_fields, false) != m_fields.end())
            {
                m_field += letter;
                continue;
            }
            if (m_isPageNumber)
            {
                continue; // It would be that of another page.
            }
            switch (letter)
            {
            case 1: // a picture between the letters
                finish();
                if (m_picture != UINT32_MAX && !look.isHidden)
                {
                    AddPicture(look, block);
                }
                break;
            case 8:
                finish();
                AddShape(i, block);
                break;
            case 2: // the number of a note
                if (m_isSpecial)
                {
                    finish();
                    const size_t before = block.paragraph->pieces.size();
                    const int note = m_note != 0 ? 0 : FindNote(i);
                    text = note != 0     ? std::to_wstring(note)
                           : m_note != 0 ? std::to_wstring(m_note)
                                         : WriteListNumber(++m_lastNotes, Numbering::LowerRoman);
                    finish();
                    if (block.paragraph->pieces.size() > before)
                    {
                        block.paragraph->pieces.back().note = note;
                    }
                }
                break;
            case 0x0b:
                text += L'\n';
                break;
            case 0x1e:
                text += L'\x2011';
                break;
            case 0x28:
                if (m_symbol != 0)
                {
                    finish();
                    Letters letters = look.letters;
                    letters.font = m_symbolFont;
                    block.paragraph->pieces.push_back(
                        {.text = std::wstring(1, m_symbol), .letters = std::move(letters)});
                    break;
                }
                text += letter;
                break;
            default:
                text += letter == L'\t' || letter >= L' ' ? std::wstring(1, letter) : std::wstring();
                break;
            }
        }
        finish();
    }

    void AddNumber(const Format& format, Paragraph& paragraph)
    {
        List* const list = FindList(format);
        if (!list)
        {
            return;
        }
        const auto index = static_cast<size_t>(format.level);
        const Level& level = list->levels[index];
        list->numbers[index] = list->hasBegun[index] ? list->numbers[index] + 1 : level.first;
        list->hasBegun[index] = true;
        std::fill(list->hasBegun.begin() + format.level + 1, list->hasBegun.end(), false);
        std::wstring text;
        for (const wchar_t letter : level.text)
        {
            if (letter >= 9)
            {
                text += letter;
                continue;
            }
            const Level& other = list->levels[letter];
            const int number = list->hasBegun[letter] ? list->numbers[letter] : other.first;
            constexpr std::array<Numbering, 5> kKinds = {Numbering::Decimal, Numbering::UpperRoman,
                                                         Numbering::LowerRoman, Numbering::UpperLetter,
                                                         Numbering::LowerLetter};
            constexpr int kWithZero = 22;
            constexpr int kNone = 255;
            text += WriteListNumber(number, other.kind < 5            ? kKinds[static_cast<size_t>(other.kind)]
                                            : other.kind == kWithZero ? Numbering::WithZero
                                            : other.kind == kNone     ? Numbering::None
                                                                      : Numbering::Decimal);
        }
        if (text.empty())
        {
            return;
        }
        Format look = format;
        look.letters.isUnderlined = false;
        ApplyLetters(level.letters, look, format.letters);
        text += level.behind == 0 ? L"\t" : level.behind == 1 ? L" " : L"";
        paragraph.pieces.push_back({.text = std::move(text), .letters = look.letters});
    }

    void AddPicture(const Format& look, Block& block)
    {
        if (m_picture >= m_data.size())
        {
            return;
        }
        const Bytes rest = Bytes(m_data).subspan(m_picture);
        const size_t length = AtOrZero<uint32_t>(rest, 0);
        const size_t header = AtOrZero<uint16_t>(rest, 4);
        if (length < header || length > rest.size() || header < 0x2c)
        {
            return;
        }
        // The size, and by how much it was made smaller or larger, in shares of 1000
        const auto sizeOf = [&](size_t size, size_t scale) {
            return FromTwips(At<int16_t>(rest, size)) * static_cast<float>(At<uint16_t>(rest, scale)) / 1000;
        };
        const float width = sizeOf(0x1c, 0x20);
        const float height = sizeOf(0x1e, 0x22);
        if (!(width > 0 && height > 0))
        {
            return;
        }
        const Bytes content = rest.subspan(header, length - header);
        block.paragraph->pieces.push_back({.letters = look.letters,
                                           .draw =
                                               [content, width, height](PrintedPage& page, float left, float top) {
                                                   page.DrawPicture(FindOldPicture(content),
                                                                    {left, top, left + width, top + height});
                                               },
                                           .width = width,
                                           .height = height});
    }

    // What is in a drawing is behind the text, what is above and below it, and the notes.
    void WriteText(PrintedPage& page, uint32_t text, const Frame& frame, Side side)
    {
        const Bytes list = PartOf(56);
        if (!m_isFirstPage || text == 0 || 4 * (size_t{text} + 1) > list.size())
        {
            return;
        }
        uint32_t before = 0;
        for (const size_t place : {0x4c, 0x50, 0x54, 0x58, 0x5c, 0x60})
        {
            before += At<uint32_t>(m_file, place);
        }
        const auto begin = At<uint32_t>(list, 4 * (size_t{text} - 1));
        const auto end = At<uint32_t>(list, 4 * size_t{text});
        if (end <= begin + 1)
        {
            return;
        }
        // This happens when everything else has been read.
        m_fields.clear();
        std::vector<Block> blocks;
        ReadBlocks(before + begin, before + end - 1, blocks);
        Flow flow(m_typesetter, std::max(frame.Width(), 1.0f));
        flow.Put(blocks);
        const float unused = std::max(frame.Height() - flow.Bottom(), 0.0f);
        flow.Draw(page, frame.left, frame.top + (side == Side::Middle ? unused / 2 : side == Side::Right ? unused : 0));
    }

    // Drawings are on the page and not between the letters, but one letter knows about each of them.
    void AddShape(uint32_t letter, Block& block)
    {
        const Bytes list = PartOf(m_isFirstPage ? 40 : 41);
        const size_t count = (list.size() - std::min<size_t>(list.size(), 4)) / 30;
        const uint32_t before = m_isFirstPage ? 0 : At<uint32_t>(m_file, 0x4c) + At<uint32_t>(m_file, 0x50);
        for (size_t i = 0; i < count; ++i)
        {
            if (At<uint32_t>(list, 4 * i) + before != letter)
            {
                continue;
            }
            const Bytes about = PartOfData(list, 4 * (count + 1) + 26 * i, 26);
            const auto placeOf = [&](size_t place) { return FromTwips(At<int32_t>(about, place)); };
            const Frame frame = {placeOf(4), placeOf(8), placeOf(12), placeOf(16)};
            const auto flags = At<uint16_t>(about, 20);
            const auto fromOf = [](int kind) {
                return kind == 1 ? Floating::From::Page : kind == 0 ? Floating::From::Margins : Floating::From::Text;
            };
            const int wrap = flags >> 5 & 15;
            const auto shape = At<uint32_t>(about, 0);
            const Sides<float> margins = m_shapes.Read(shape).Margins();
            block.floats.push_back({
                .draw = [this, shape, width = frame.Width(), height = frame.Height()](
                            PrintedPage& page, float left,
                            float top) { m_shapes.Draw(page, shape, {left, top, left + width, top + height}); },
                .width = frame.Width(),
                .height = frame.Height(),
                .across = {.from = fromOf(flags >> 1 & 3), .distance = frame.left},
                .down = {.from = fromOf(flags >> 3 & 3), .distance = frame.top},
                .text = wrap == 3 || wrap == 5 ? Floating::Text::IsBelowOrAbove
                        : wrap == 1            ? Floating::Text::HasNoSpaceBeside
                                               : Floating::Text::GoesAround,
                .isBehind = (flags & 0x4000) != 0,
                .margins = margins,
            });
        }
    }

    const std::vector<uint8_t> m_file;
    const std::vector<uint8_t> m_data;
    std::vector<uint8_t> m_table;
    std::vector<TextPiece> m_pieces;
    std::vector<std::wstring> m_fonts;
    std::vector<Style> m_styles;
    std::vector<List> m_lists;
    std::vector<size_t> m_usedLists;
    OldDrawings m_shapes;
    Typesetter m_typesetter;
    Format m_usual;
    int m_usualFont = 0;
    float m_width = 612;
    float m_height = 792;
    float m_left = 90;
    float m_right = 90;
    float m_top = 72;
    float m_bottom = 72;
    float m_headerPlace = 36;
    float m_footerPlace = 36;
    float m_columnSpace = 36;
    float m_grid = 0;
    int m_columns = 1;
    bool m_hasGrid = false;
    bool m_isFirstOther = false;
    bool m_isFirstPage = false; // and not what is above or below its text
    // Of the letters that are read now
    bool m_isInList = false;
    bool m_isSpecial = false;
    bool m_isPageNumber = false;
    uint32_t m_picture = UINT32_MAX;
    wchar_t m_symbol = 0;
    std::wstring m_symbolFont;
    std::vector<bool> m_fields;
    std::wstring m_field;
    int m_note = 0;      // the one that is read now
    int m_lastNotes = 0; // those at the end of the document
};

} // namespace

bool IsOldWordFile(const StorageFile& storage) noexcept
{
    return storage.Has(L"WordDocument");
}

std::unique_ptr<PictureReader> OpenOldWordFile(const StorageFile& storage)
{
    return OldWordReader(storage).Read();
}

} // namespace lc
