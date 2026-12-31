#include "pch.h"

#include "office/rich_text.h"
#include "image/open_picture.h"
#include "office/format.h"
#include "office/metafile.h"
#include "office/old_drawing.h"
#include "office/rows.h"

#include <charconv>
#include <cmath>
#include <map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

// What the letters in a group are for
enum class Meaning : uint8_t
{
    Text,
    Nothing,
    Fonts,
    Colors,
    Picture,
    Instruction, // how a field is calculated
    Shape,
    ValueName, // of a shape
    Value,
};

// Paragraphs that have a place of their own on the page
struct FrameLook
{
    float width = 0; // 0 if it is as wide as the letters
    float height = 0;
    Floating::Place across;
    Floating::Place down{.from = Floating::From::Margins};
    float distance = 0;
    bool isAlone = false; // Nothing is beside it.

    bool operator==(const FrameLook& other) const = default;
};

// A paper with a certain share of an ink on it
struct Shading
{
    uint32_t ink = 0;
    uint32_t paper = 0;
    float share = 0;

    uint32_t Mix() const noexcept { return share > 0 ? MixInk(ink, paper, std::min(share, 1.0f)) : paper; }
};

struct State
{
    Format format;
    Meaning meaning = Meaning::Text;
    int font = 0;
    int skipped = 1;            // letters that come instead of one that old programs do not know
    int table = 0;              // in how many tables it is, one in the other
    bool isAboutNested = false; // What is said about rows is for a table in another one.
    bool isForExperts = false;  // It began with a sign that says that not everybody has to know it.
    std::optional<FrameLook> frame;
    Shading shading;
    size_t targets = 1; // how many there were when this group began, or since it says where the text goes
    size_t drawings = 0;
};

struct Font
{
    std::wstring name;
    UINT codePage = 0;
};

// How the pages of a section are divided
struct Setup
{
    float width = 612;
    float height = 792;
    float left = 90;
    float right = 90;
    float top = 72;
    float bottom = 72;
    float headerPlace = 36;
    float footerPlace = 36;
    float columnSpace = 36;
    int columns = 1;
    bool isContinuous = false; // It begins on the same page.
    bool isFirstOther = false; // What is above and below the first page is different.
};

struct Section
{
    std::vector<Block> blocks;
    Setup setup;
};

// Where paragraphs go
struct Target
{
    enum class Kind : uint8_t
    {
        Page,
        Header,
        Footer,
        Note,
        Shape,
        Nothing,
    };
    // A table that is not complete yet, and may be in a cell of the one before it
    struct Level
    {
        std::vector<OldRow> rows;
        std::vector<std::vector<Block>> cells = std::vector<std::vector<Block>>(1);
    };

    Kind kind = Kind::Page;
    std::vector<Block> blocks;
    std::vector<Level> tables;
    std::vector<Piece> pieces; // of the paragraph that is written now
    std::vector<Floating> floats;
    std::optional<FrameLook> frame;
    std::vector<Block> framed;
};

// A shape, or several of them that belong together
struct Drawing
{
    OldShape shape;
    std::shared_ptr<const Picture> picture;
    std::shared_ptr<const Picture> paper; // what it is filled with
    std::vector<Block> text;
    std::vector<std::shared_ptr<Drawing>> parts;
    Frame frame;
    Frame space; // what the places of its parts mean
    Floating::Place across;
    Floating::Place down;
    int wrapping = 3;
    bool isBehind = false;
};

float FromTwips(int number) noexcept
{
    return static_cast<float>(number) / 20;
}

UINT CodePageOf(int charset) noexcept
{
    constexpr std::pair<int, UINT> kPages[] = {
        {0, 1252},   {77, 10000}, {128, 932},  {129, 949},  {130, 1361}, {134, 936},  {136, 950}, {161, 1253},
        {162, 1254}, {163, 1258}, {177, 1255}, {178, 1256}, {186, 1257}, {204, 1251}, {222, 874}, {238, 1250}};
    const auto found = std::ranges::find(kPages, charset, &std::pair<int, UINT>::first);
    return found != std::end(kPages) ? found->second : 0;
}

// Names and numbers have only simple letters.
std::string ToNarrow(std::wstring_view text)
{
    std::string narrow(text.size(), '\0');
    std::ranges::transform(text, narrow.begin(),
                           [](wchar_t letter) { return letter < 0x80 ? static_cast<char>(letter) : '?'; });
    return narrow;
}

// The value behind a word, if it is one of these
template <typename Value, size_t kCount>
const Value* FindWord(const std::pair<std::string_view, Value> (&words)[kCount], std::string_view word) noexcept
{
    const auto found = std::ranges::find(words, word, &std::pair<std::string_view, Value>::first);
    return found != std::end(words) ? &found->second : nullptr;
}

class RichTextReader
{
public:
    explicit RichTextReader(std::span<const uint8_t> file)
        : m_rest(reinterpret_cast<const char*>(file.data()), file.size()), m_targets(1)
    {
        m_state.format.letters = {.font = kUsualFont, .size = 12, .color = kAutomatic};
    }

    std::unique_ptr<PrintedPage> Read()
    {
        ReadAll();
        m_states.clear();
        while (m_targets.size() > 1)
        {
            EndTarget();
        }
        EndSection();
        const Setup& setup = m_sections[0].setup;
        const Frame page = {0, 0, setup.width, setup.height};
        const Frame margins = {setup.left, setup.top, setup.width - setup.right, setup.height - setup.bottom};
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !(margins.Width() > 10 && margins.Height() > 10) || !m_hasLetters);
        auto printed = std::make_unique<PrintedPage>(setup.width, setup.height);
        float top = margins.top;
        float bottom = margins.bottom;
        for (const bool isAbove : {true, false})
        {
            const std::vector<Block>& blocks = isAbove ? m_header : m_footer;
            const auto lay = [&](float place) {
                Flow flow(m_typesetter, page, margins, place, Flow::kEndless);
                flow.Put(blocks);
                return flow;
            };
            if (!blocks.empty())
            {
                constexpr float kLeast = 20;
                const float height = lay(0).Bottom();
                const float place = isAbove ? setup.headerPlace : page.bottom - setup.footerPlace - height;
                lay(place).Draw(*printed, 0, 0);
                top = isAbove ? std::max(top, place + height) : top;
                bottom = isAbove ? bottom : std::max(std::min(bottom, place), top + kLeast);
            }
        }
        const auto lay = [&](float end) {
            auto flow = std::make_unique<Flow>(m_typesetter, page, margins, top, end);
            for (const Section& section : m_sections)
            {
                flow->UseColumns(ColumnsOf(section.setup, page));
                if (!flow->Put(section.blocks))
                {
                    break;
                }
            }
            return flow;
        };
        DrawWithNotes(*printed, m_typesetter, margins, top, bottom, lay, [&](const std::vector<int>& numbers) {
            std::vector<Block> blocks;
            for (const int number : numbers)
            {
                // They are laid out twice, and paragraphs with tables cannot be copied.
                std::vector<Block>& note = m_notes[number];
                for (const Block& block : note)
                {
                    if (block.paragraph)
                    {
                        blocks.push_back({.paragraph = block.paragraph});
                    }
                }
            }
            return blocks;
        });
        return printed;
    }

private:
    static constexpr const wchar_t* kUsualFont = L"Times New Roman";
    static constexpr size_t kMostBlocks = 500; // More are not on a page.

    static std::vector<std::pair<float, float>> ColumnsOf(const Setup& setup, const Frame& page)
    {
        const auto count = static_cast<float>(setup.columns);
        const float width = (page.right - setup.right - setup.left - setup.columnSpace * (count - 1)) / count;
        std::vector<std::pair<float, float>> columns;
        for (int i = 0; i < setup.columns; ++i)
        {
            const float left = setup.left + (width + setup.columnSpace) * static_cast<float>(i);
            columns.emplace_back(left, left + std::max(width, 1.0f));
        }
        return columns;
    }

    // --- The language -----------------------------------------------------------------------------------------------

    void ReadAll()
    {
        constexpr size_t kDeepest = 500;
        while (!m_rest.empty() && !m_isFull)
        {
            const char letter = m_rest[0];
            m_rest.remove_prefix(1);
            if (letter == '{')
            {
                THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_states.size() >= kDeepest);
                Finish();
                m_states.push_back(m_state);
                m_state.isForExperts = false;
                m_ignored = 0;
            }
            else if (letter == '}')
            {
                if (m_states.empty())
                {
                    return;
                }
                EndGroup();
                m_state = std::move(m_states.back());
                m_states.pop_back();
                m_ignored = 0;
                if (m_states.empty())
                {
                    return; // This was the whole text.
                }
            }
            else if (letter == '\\')
            {
                ReadWord();
            }
            else if (letter != '\r' && letter != '\n' && letter != '\0')
            {
                AddByte(letter);
            }
        }
    }

    void ReadWord()
    {
        if (m_rest.empty())
        {
            return;
        }
        const char first = m_rest[0];
        if (!isalpha(static_cast<uint8_t>(first)))
        {
            m_rest.remove_prefix(1);
            ReadSign(first);
            return;
        }
        size_t length = 1;
        while (length < m_rest.size() && isalpha(static_cast<uint8_t>(m_rest[length])))
        {
            ++length;
        }
        const std::string_view word = m_rest.substr(0, length);
        m_rest.remove_prefix(length);
        std::optional<int> number;
        int value = 0;
        const auto [end, error] = std::from_chars(m_rest.data(), m_rest.data() + m_rest.size(), value);
        if (error == std::errc())
        {
            number = value;
            m_rest.remove_prefix(static_cast<size_t>(end - m_rest.data()));
        }
        m_rest.remove_prefix(m_rest.starts_with(' ') ? 1 : 0);
        Apply(word, number);
    }

    void ReadSign(char sign)
    {
        if (sign == '\'' && m_rest.size() >= 2)
        {
            int byte = 0;
            std::from_chars(m_rest.data(), m_rest.data() + 2, byte, 16);
            m_rest.remove_prefix(2);
            AddByte(static_cast<char>(byte));
        }
        else if (sign == '*')
        {
            m_state.isForExperts = true;
        }
        else if (sign == '~')
        {
            Add(L"\xa0");
        }
        else if (sign == '_')
        {
            Add(L"\x2011");
        }
        else if (sign == '\r' || sign == '\n')
        {
            Apply("par"sv, std::nullopt);
        }
        else if (sign != '-' && sign != ':' && sign != '|')
        {
            AddByte(sign);
        }
    }

    void AddByte(char byte)
    {
        if (m_ignored > 0)
        {
            --m_ignored;
            return;
        }
        if (m_state.meaning == Meaning::Picture)
        {
            // Two digits are a byte.
            const auto letter = static_cast<uint8_t>(byte);
            const int digit = letter >= '0' && letter <= '9'   ? letter - '0'
                              : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
                              : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10
                                                               : -1;
            if (digit >= 0)
            {
                if (m_firstDigit >= 0)
                {
                    m_picture.push_back(static_cast<uint8_t>(m_firstDigit << 4 | digit));
                }
                m_firstDigit = m_firstDigit >= 0 ? -1 : digit;
            }
            return;
        }
        if (m_state.meaning == Meaning::Nothing)
        {
            return;
        }
        m_bytes += byte;
        // In some scripts, two bytes are a letter.
        const UINT page = CodePage();
        if (m_bytes.size() == 1 && IsDBCSLeadByteEx(page, static_cast<BYTE>(byte)))
        {
            return;
        }
        std::array<wchar_t, 4> letters{};
        const int count = MultiByteToWideChar(page, 0, m_bytes.data(), static_cast<int>(m_bytes.size()), letters.data(),
                                              static_cast<int>(letters.size()));
        m_bytes.clear();
        Add({letters.data(), static_cast<size_t>(std::max(count, 0))});
    }

    UINT CodePage() const
    {
        const auto font = m_fonts.find(m_state.font);
        const UINT own = font != m_fonts.end() ? font->second.codePage : 0;
        return own != 0 ? own : m_codePage;
    }

    void Add(std::wstring_view text)
    {
        switch (m_state.meaning)
        {
        case Meaning::Text:
            m_pending += text;
            break;
        case Meaning::Fonts:
            for (const wchar_t letter : text)
            {
                if (letter == L';')
                {
                    EndFont();
                }
                else
                {
                    m_word += letter;
                }
            }
            break;
        case Meaning::Colors:
            if (text == L";")
            {
                m_colors.push_back(m_hasColor ? m_color | 0xff000000 : kAutomatic);
                m_color = 0;
                m_hasColor = false;
            }
            break;
        case Meaning::Instruction:
        case Meaning::ValueName:
        case Meaning::Value:
            m_word += text;
            break;
        case Meaning::Picture:
        case Meaning::Shape:
        case Meaning::Nothing:
            break;
        }
    }

    void EndGroup()
    {
        Finish();
        const State& before = m_states.back();
        const bool isEnd = m_state.meaning != before.meaning;
        if (isEnd && m_state.meaning == Meaning::Picture)
        {
            EndPicture(before.meaning == Meaning::Value);
        }
        else if (isEnd && m_state.meaning == Meaning::Fonts && !m_word.empty())
        {
            EndFont();
        }
        else if (isEnd && m_state.meaning == Meaning::Instruction)
        {
            const std::wstring_view word = Trimmed();
            m_isPageNumber = word.starts_with(L"PAGE"sv) && !word.starts_with(L"PAGEREF"sv);
            m_word.clear();
        }
        else if (isEnd && m_state.meaning == Meaning::ValueName)
        {
            m_valueName = ToNarrow(Trimmed());
            m_word.clear();
        }
        else if (isEnd && m_state.meaning == Meaning::Value && !m_drawings.empty())
        {
            ApplyToShape(*m_drawings.back());
            m_word.clear();
            m_valuePicture = nullptr;
        }
        while (m_targets.size() > before.targets)
        {
            EndTarget();
        }
        while (m_drawings.size() > before.drawings)
        {
            EndDrawing();
        }
    }

    std::wstring_view Trimmed() const noexcept
    {
        const size_t begin = m_word.find_first_not_of(L' ');
        const size_t end = m_word.find_last_not_of(L' ');
        return begin == m_word.npos ? std::wstring_view() : std::wstring_view(m_word).substr(begin, end + 1 - begin);
    }

    void EndFont()
    {
        m_fonts[m_state.font].name = Trimmed();
        m_word.clear();
    }

    // --- Letters ----------------------------------------------------------------------------------------------------

    const std::wstring& FontName() const
    {
        static const std::wstring usual = kUsualFont;
        const auto font = m_fonts.find(m_state.font);
        return font != m_fonts.end() && !font->second.name.empty() ? font->second.name : usual;
    }

    // What has been written until now looks like the letters do now.
    void Finish()
    {
        if (m_pending.empty())
        {
            return;
        }
        Letters letters = m_state.format.letters;
        letters.font = FontName();
        if (const wchar_t sign = m_pending[0]; m_pending.size() == 1 && sign >= 0xf020 && sign < 0xf100)
        {
            // Signs before lists, whose font LibreOffice does not tell
            constexpr wchar_t kDisc = 0xf0b7;
            const bool isKnown = letters.font == L"Symbol" || letters.font.starts_with(L"W");
            letters.font = isKnown ? letters.font : sign == kDisc ? L"Symbol" : L"Wingdings";
        }
        if (!m_state.format.isHidden && !IsOnNextPage())
        {
            m_targets.back().pieces.push_back({.text = std::move(m_pending), .letters = std::move(letters)});
        }
        m_pending.clear();
    }

    // The words that come first say whether a section begins on the next page.
    bool IsOnNextPage()
    {
        if (m_targets.size() == 1 && std::exchange(m_isNewSection, false))
        {
            m_isFull = m_isFull || (!m_setup.isContinuous && m_hasLetters);
        }
        return m_isFull;
    }

    void EndPicture(bool isInShape)
    {
        const auto file = std::make_shared<const std::vector<uint8_t>>(std::exchange(m_picture, {}));
        const PictureLook look = std::exchange(m_pictureLook, {});
        m_firstDigit = -1;
        if (file->size() < 8)
        {
            return;
        }
        const auto open = [file, isBitmap = look.isBitmap]() -> std::shared_ptr<const Picture> {
            try
            {
                constexpr int kEnough = 1600;
                return std::make_shared<const Picture>(IsMetafile(*file) ? DrawMetafile(*file, kEnough)
                                                       : isBitmap ? OpenPicture(AddBitmapHeader(*file))->Decode(kEnough)
                                                                  : OpenPicture(*file)->Decode(kEnough));
            }
            CATCH_LOG(); // Everything else can still be seen.
            return nullptr;
        };
        if (isInShape)
        {
            m_valuePicture = open();
            return;
        }
        const auto wholeOf = [](int wanted, int pixels) {
            return wanted > 0 ? FromTwips(wanted) : static_cast<float>(pixels) * 0.75f;
        };
        const float wide = wholeOf(look.wantedWidth, look.width);
        const float high = wholeOf(look.wantedHeight, look.height);
        const Frame part = {FromTwips(look.cropLeft) / wide, FromTwips(look.cropTop) / high,
                            1 - FromTwips(look.cropRight) / wide, 1 - FromTwips(look.cropBottom) / high};
        const float width = wide * part.Width() * static_cast<float>(look.scaleX) / 100;
        const float height = high * part.Height() * static_cast<float>(look.scaleY) / 100;
        if (!(wide > 0 && high > 0 && width > 0 && height > 0) || IsOnNextPage())
        {
            return;
        }
        m_targets.back().pieces.push_back(
            {.letters = m_state.format.letters,
             .draw = [=](PrintedPage& page, float left,
                         float top) { page.DrawPicture(open(), {left, top, left + width, top + height}, part); },
             .width = width,
             .height = height});
    }

    // --- Paragraphs and tables --------------------------------------------------------------------------------------

    void EndParagraph()
    {
        Finish();
        if (IsOnNextPage())
        {
            return;
        }
        Target& target = m_targets.back();
        const Format& format = m_state.format;
        Block block{.paragraph = format.paragraph,
                    .paper = m_state.shading.Mix(),
                    .edges = format.edges,
                    .distances = format.distances,
                    .isCloseToSame = format.isCloseToSame,
                    .beginsPage = format.beginsPage,
                    .floats = std::exchange(target.floats, {})};
        block.paragraph->pieces = std::exchange(target.pieces, {});
        block.paragraph->end = format.letters;
        block.paragraph->end.font = FontName();
        CloseTables(target, m_state.table);
        std::vector<Block>& blocks = OpenTables(target, m_state.table);
        // A cell has a colour if the row was described before it.
        const size_t cell = m_state.table > 0 ? target.tables.back().cells.size() - 1 : SIZE_MAX;
        const std::vector<RowLook::CellLook>& looks = (m_state.table > 1 ? m_nestedRow : m_row).cells;
        const uint32_t paper = block.paper != 0 ? block.paper : cell < looks.size() ? looks[cell].paper : 0;
        const uint32_t automatic = IsDark(paper) ? 0xffffffff : 0xff000000;
        for (Piece& piece : block.paragraph->pieces)
        {
            piece.letters.color = piece.letters.color == kAutomatic ? automatic : piece.letters.color;
        }
        const bool isOnPage = target.kind == Target::Kind::Page;
        const bool isSeen = !block.paragraph->pieces.empty() || !block.floats.empty() || block.paper != 0;
        m_hasLetters = m_hasLetters || (isOnPage && isSeen);
        if (m_state.table > 0)
        {
            blocks.push_back(std::move(block));
            return;
        }
        if (target.frame != m_state.frame)
        {
            EndFrame(target);
            target.frame = m_state.frame;
        }
        if (target.frame)
        {
            target.framed.push_back(std::move(block));
            return;
        }
        if (block.beginsPage && isOnPage && !(blocks.empty() && m_sections.empty()))
        {
            m_isFull = true;
            return;
        }
        if (blocks.size() < kMostBlocks)
        {
            blocks.push_back(std::move(block));
        }
        m_isFull = m_isFull || (isOnPage && blocks.size() >= kMostBlocks);
    }

    // The blocks of the last cell in the innermost table, or of the page if there is none
    static std::vector<Block>& OpenTables(Target& target, int depth)
    {
        target.tables.resize(std::max(target.tables.size(), static_cast<size_t>(depth)));
        return target.tables.empty() ? target.blocks : target.tables.back().cells.back();
    }

    // Those that are deeper than this one are complete.
    void CloseTables(Target& target, int depth)
    {
        while (target.tables.size() > static_cast<size_t>(depth))
        {
            if (target.tables.back().cells.size() > 1)
            {
                EndRow(static_cast<int>(target.tables.size())); // Somebody has forgotten to say that.
            }
            Target::Level level = std::move(target.tables.back());
            target.tables.pop_back();
            if (!level.rows.empty())
            {
                std::vector<Block>& around = target.tables.empty() ? target.blocks : target.tables.back().cells.back();
                around.push_back(MakeTable(level.rows));
                m_hasLetters = m_hasLetters || target.kind == Target::Kind::Page;
            }
        }
    }

    void EndCell(int depth)
    {
        const int before = std::exchange(m_state.table, depth);
        EndParagraph();
        m_state.table = before;
        std::vector<Target::Level>& tables = m_targets.back().tables;
        constexpr size_t kMostCells = 200;
        if (tables.size() == static_cast<size_t>(depth) && tables.back().cells.size() < kMostCells)
        {
            tables.back().cells.emplace_back();
        }
    }

    void EndRow(int depth)
    {
        Target& target = m_targets.back();
        if (IsOnNextPage() || target.tables.size() < static_cast<size_t>(depth))
        {
            return;
        }
        CloseTables(target, depth);
        Target::Level& level = target.tables.back();
        OldRow row{.look = depth > 1 ? m_nestedRow : m_row,
                   .cells = std::exchange(level.cells, std::vector<std::vector<Block>>(1))};
        row.cells.pop_back(); // Nothing is behind the last one.
        if (row.look.cells.empty())
        {
            // Without any widths, all of them are the same.
            const float width = m_setup.width - m_setup.left - m_setup.right;
            for (size_t i = 0; i < row.cells.size(); ++i)
            {
                const float share = static_cast<float>(i + 1) / static_cast<float>(row.cells.size());
                row.look.cells.push_back({.right = row.look.left + width * share});
            }
        }
        constexpr size_t kMostRows = 200;
        if (level.rows.size() < kMostRows)
        {
            level.rows.push_back(std::move(row));
        }
        m_isFull = m_isFull || (target.kind == Target::Kind::Page && depth == 1 && level.rows.size() >= kMostRows);
    }

    // --- Parts of the text ------------------------------------------------------------------------------------------

    void BeginTarget(Target::Kind kind)
    {
        m_targets.push_back({.kind = kind});
        m_state.targets = m_targets.size();
        m_state.meaning = Meaning::Text;
        m_state.table = 0;
        m_state.frame = std::nullopt;
    }

    // Finishes what somebody has forgotten to finish.
    void EndText(Target& target)
    {
        if (!target.pieces.empty() || !target.floats.empty())
        {
            EndParagraph();
        }
        CloseTables(target, 0);
        EndFrame(target);
        if (!target.floats.empty())
        {
            // There is no other paragraph that could tell where they are.
            target.blocks.push_back({.paragraph = Paragraph{.lineHeight = {LineHeight::Kind::Exactly, 0}},
                                     .floats = std::exchange(target.floats, {})});
        }
    }

    void EndTarget()
    {
        EndText(m_targets.back());
        Target target = std::move(m_targets.back());
        m_targets.pop_back();
        switch (target.kind)
        {
        case Target::Kind::Header:
            m_header = std::move(target.blocks);
            break;
        case Target::Kind::Footer:
            m_footer = std::move(target.blocks);
            break;
        case Target::Kind::Note:
            m_notes[m_noteCount] = std::move(target.blocks);
            break;
        case Target::Kind::Shape:
            if (!m_drawings.empty())
            {
                m_drawings.back()->text = std::move(target.blocks);
            }
            break;
        case Target::Kind::Page:
        case Target::Kind::Nothing:
            break;
        }
    }

    void EndSection()
    {
        Finish();
        EndText(m_targets[0]);
        m_sections.push_back({std::exchange(m_targets[0].blocks, {}), m_setup});
        m_isNewSection = true;
    }

    void EndFrame(Target& target)
    {
        const std::optional<FrameLook> look = std::exchange(target.frame, std::nullopt);
        if (!look || target.framed.empty())
        {
            return;
        }
        // Without a width, it is as wide as the letters.
        const float widest = std::max(m_setup.width - m_setup.left - m_setup.right, 1.0f);
        const auto width = [&] {
            std::vector<Block> copies;
            for (const Block& block : target.framed)
            {
                copies.push_back({.paragraph = block.paragraph});
            }
            return std::min(LaidText(m_typesetter, std::move(copies), widest).Width() + 0.5f, widest);
        };
        const float wide = look->width > 0 ? look->width : width();
        const LaidText text(m_typesetter, std::exchange(target.framed, {}), wide);
        const float distance = look->distance;
        target.floats.push_back({
            .draw = [text](PrintedPage& page, float left, float top) { text.Draw(page, left, top); },
            .width = wide,
            .height = look->height < 0 ? -look->height : std::max(look->height, text.Height()),
            .across = look->across,
            .down = look->down,
            .text = look->isAlone ? Floating::Text::HasNoSpaceBeside : Floating::Text::GoesAround,
            .margins = {distance, 0, distance, 0},
        });
    }

    // --- Shapes -----------------------------------------------------------------------------------------------------

    void EndDrawing()
    {
        const std::shared_ptr<Drawing> drawing = std::move(m_drawings.back());
        m_drawings.pop_back();
        if (!m_drawings.empty())
        {
            m_drawings.back()->parts.push_back(drawing);
            return;
        }
        if (IsOnNextPage())
        {
            return;
        }
        const Frame& frame = drawing->frame;
        const int wrapping = drawing->wrapping;
        const auto draw = [this, drawing](PrintedPage& page, float left, float top) {
            Draw(page, *drawing, {left, top, left + drawing->frame.Width(), top + drawing->frame.Height()}, 0);
        };
        m_targets.back().floats.push_back({
            .draw = draw,
            .width = frame.Width(),
            .height = frame.Height(),
            .across = {drawing->across.from, drawing->across.side, frame.left},
            .down = {drawing->down.from, drawing->down.side, frame.top},
            .text = wrapping == 3 || wrapping == 5 ? Floating::Text::IsBelowOrAbove
                    : wrapping == 1                ? Floating::Text::HasNoSpaceBeside
                                                   : Floating::Text::GoesAround,
            .isBehind = drawing->isBehind,
            .margins = drawing->shape.Margins(),
        });
    }

    void Draw(PrintedPage& page, const Drawing& drawing, const Frame& frame, int depth)
    {
        constexpr int kDeepest = 20;
        if (!drawing.parts.empty() && drawing.space.Width() > 0 && drawing.space.Height() > 0 && depth < kDeepest)
        {
            const float x = frame.Width() / drawing.space.Width();
            const float y = frame.Height() / drawing.space.Height();
            const float left = frame.left - drawing.space.left * x;
            const float top = frame.top - drawing.space.top * y;
            for (const std::shared_ptr<Drawing>& part : drawing.parts)
            {
                const Frame& own = part->frame;
                Draw(page, *part, {left + own.left * x, top + own.top * y, left + own.right * x, top + own.bottom * y},
                     depth + 1);
            }
            return;
        }
        const OldArtist artist = {
            .pictureOf = [&](uint32_t which) { return which == kOwnPicture ? drawing.picture : drawing.paper; },
            .typesetter = &m_typesetter};
        DrawOldShape(page, drawing.shape, frame, artist);
        if (!drawing.text.empty())
        {
            const auto [inside, side] = FindOldText(drawing.shape, frame);
            Flow flow(m_typesetter, std::max(inside.Width(), 1.0f));
            flow.Put(drawing.text);
            const float unused = inside.Height() - flow.Bottom();
            flow.Draw(page, inside.left,
                      inside.top + (side == Side::Middle  ? unused / 2
                                    : side == Side::Right ? unused
                                                          : 0));
        }
    }

    // One of the values that describe a shape. They have names here, but mean the same as the numbers in old documents.
    void ApplyToShape(Drawing& drawing)
    {
        static constexpr std::pair<std::string_view, int> kValues[] = {
            {"rotation", OldShape::kTurn},
            {"dxTextLeft", OldShape::kTextLeft},
            {"dyTextTop", OldShape::kTextLeft + 1},
            {"dxTextRight", OldShape::kTextLeft + 2},
            {"dyTextBottom", OldShape::kTextLeft + 3},
            {"anchorText", OldShape::kTextSide},
            {"cropFromTop", OldShape::kCropTop},
            {"cropFromBottom", OldShape::kCropTop + 1},
            {"cropFromLeft", OldShape::kCropTop + 2},
            {"cropFromRight", OldShape::kCropTop + 3},
            {"geoLeft", OldShape::kSpaceLeft},
            {"geoTop", OldShape::kSpaceLeft + 1},
            {"geoRight", OldShape::kSpaceLeft + 2},
            {"geoBottom", OldShape::kSpaceLeft + 3},
            {"shapePath", OldShape::kPathKind},
            {"adjustValue", OldShape::kFirstNumber},
            {"adjust2Value", OldShape::kFirstNumber + 1},
            {"adjust3Value", OldShape::kFirstNumber + 2},
            {"adjust4Value", OldShape::kFirstNumber + 3},
            {"adjust5Value", OldShape::kFirstNumber + 4},
            {"adjust6Value", OldShape::kFirstNumber + 5},
            {"adjust7Value", OldShape::kFirstNumber + 6},
            {"adjust8Value", OldShape::kFirstNumber + 7},
            {"fillType", OldShape::kFillKind},
            {"fillColor", OldShape::kFillColor},
            {"fillOpacity", OldShape::kFillOpacity},
            {"fillBackColor", OldShape::kFillOther},
            {"fillAngle", OldShape::kFillAngle},
            {"fillFocus", OldShape::kFillFocus},
            {"lineColor", OldShape::kLineColor},
            {"lineOpacity", OldShape::kLineOpacity},
            {"lineWidth", OldShape::kLineWidth},
            {"lineDashing", OldShape::kLineDashes},
            {"lineStartArrowhead", OldShape::kLineBegin},
            {"lineEndArrowhead", OldShape::kLineEnd},
            {"dxWrapDistLeft", OldShape::kMarginLeft},
            {"dyWrapDistTop", OldShape::kMarginLeft + 1},
            {"dxWrapDistRight", OldShape::kMarginLeft + 2},
            {"dyWrapDistBottom", OldShape::kMarginLeft + 3},
        };
        struct Switch
        {
            int value;
            uint32_t bit;
        };
        static constexpr std::pair<std::string_view, Switch> kSwitches[] = {
            {"fFilled", {OldShape::kFillSwitches, 0x10}},       {"fLine", {OldShape::kLineSwitches, 8}},
            {"fHidden", {OldShape::kGroupSwitches, 2}},         {"gtextFBold", {OldShape::kWordsSwitches, 0x20}},
            {"gtextFItalic", {OldShape::kWordsSwitches, 0x10}},
        };
        const std::string_view name = m_valueName;
        const std::wstring_view text = Trimmed();
        // Colours can be so large that they do not fit into a number with a sign.
        const std::string digits = ToNarrow(text);
        long long number = 0;
        std::from_chars(digits.data(), digits.data() + digits.size(), number);
        const auto length = static_cast<float>(number);
        OldShape& shape = drawing.shape;
        if (const int* const value = FindWord(kValues, name))
        {
            shape.values[*value] = static_cast<uint32_t>(number);
        }
        else if (const Switch* const known = FindWord(kSwitches, name))
        {
            shape.values[known->value] |= known->bit << 16 | (number != 0 ? known->bit : 0);
        }
        else if (name == "shapeType"sv)
        {
            shape.kind = static_cast<int>(std::clamp<long long>(number, 0, 1000));
        }
        else if (name == "fFlipH"sv || name == "fFlipV"sv)
        {
            (name == "fFlipH"sv ? shape.isMirrored : shape.isUpsideDown) = number != 0;
        }
        else if (name == "pib"sv && m_valuePicture)
        {
            drawing.picture = m_valuePicture;
            shape.values[OldShape::kPicture] = kOwnPicture;
        }
        else if (name == "fillBlip"sv && m_valuePicture)
        {
            drawing.paper = m_valuePicture;
            shape.values[OldShape::kFillPicture] = kPaperPicture;
        }
        else if (name == "gtextUNICODE"sv || name == "gtextFont"sv)
        {
            const auto* const bytes = reinterpret_cast<const uint8_t*>(text.data());
            shape.lists[name == "gtextFont"sv ? OldShape::kWordsFont : OldShape::kWords].assign(
                bytes, bytes + text.size() * sizeof(wchar_t));
        }
        else if (name == "pVerticies"sv || name == "pSegmentInfo"sv)
        {
            ReadList(digits, shape.lists[name == "pVerticies"sv ? OldShape::kPlaces : OldShape::kSteps],
                     name == "pVerticies"sv);
        }
        else if (name == "relLeft"sv || name == "relTop"sv || name == "relRight"sv || name == "relBottom"sv)
        {
            SideOf(drawing.frame, name.substr(3)) = length;
        }
        else if (name == "groupLeft"sv || name == "groupTop"sv || name == "groupRight"sv || name == "groupBottom"sv)
        {
            SideOf(drawing.space, name.substr(5)) = length;
        }
        else if (name == "posh"sv || name == "posv"sv)
        {
            const std::optional<Side> side = number == 1   ? std::optional(Side::Left)
                                             : number == 2 ? std::optional(Side::Middle)
                                             : number == 3 ? std::optional(Side::Right)
                                                           : std::nullopt;
            (name == "posh"sv ? drawing.across : drawing.down).side = side;
        }
        else if (name == "posrelh"sv || name == "posrelv"sv)
        {
            (name == "posrelh"sv ? drawing.across : drawing.down).from = number == 0   ? Floating::From::Margins
                                                                         : number == 1 ? Floating::From::Page
                                                                                       : Floating::From::Text;
        }
        else if (name == "fBehindDocument"sv)
        {
            drawing.isBehind = number != 0;
        }
    }

    static float& SideOf(Frame& frame, std::string_view name) noexcept
    {
        return name == "Left"sv    ? frame.left
               : name == "Top"sv   ? frame.top
               : name == "Right"sv ? frame.right
                                   : frame.bottom;
    }

    // Such as "8;2;(0,0);(100,50)": how long each entry is, how many there are, and then all of them
    static void ReadList(std::string_view text, std::vector<uint8_t>& list, bool isPlaces)
    {
        std::vector<int32_t> numbers;
        constexpr size_t kMost = 100'000;
        while (!text.empty() && numbers.size() < kMost)
        {
            const size_t begin = text.find_first_of("-0123456789");
            if (begin == text.npos)
            {
                break;
            }
            text.remove_prefix(begin);
            int32_t number = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            text.remove_prefix(std::max<size_t>(static_cast<size_t>(end - text.data()), 1));
            numbers.push_back(error == std::errc() ? number : 0);
        }
        if (numbers.size() < 3)
        {
            return;
        }
        numbers.erase(numbers.begin(), numbers.begin() + 2);
        const auto add = [&](auto number) {
            const auto* const bytes = reinterpret_cast<const uint8_t*>(&number);
            list.insert(list.end(), bytes, bytes + sizeof(number));
        };
        const auto count =
            static_cast<uint16_t>(std::min<size_t>(isPlaces ? numbers.size() / 2 : numbers.size(), 0xffff));
        list.clear();
        add(count);
        add(count);
        add(static_cast<uint16_t>(isPlaces ? 8 : 2));
        for (const int32_t number : numbers)
        {
            isPlaces ? add(number) : add(static_cast<uint16_t>(number));
        }
    }

    // --- Words ------------------------------------------------------------------------------------------------------

    uint32_t ColorOf(int index) const noexcept
    {
        return index >= 0 && static_cast<size_t>(index) < m_colors.size() ? m_colors[static_cast<size_t>(index)]
                                                                          : kAutomatic;
    }

    // Returns whether it was one of those that begin something else than text.
    bool ApplyMeaning(std::string_view word)
    {
        static constexpr std::pair<std::string_view, Meaning> kMeanings[] = {
            {"annotation", Meaning::Nothing},
            {"bkmkend", Meaning::Nothing},
            {"bkmkstart", Meaning::Nothing},
            {"colortbl", Meaning::Colors},
            {"falt", Meaning::Nothing},
            {"filetbl", Meaning::Nothing},
            {"fldinst", Meaning::Instruction},
            {"fonttbl", Meaning::Fonts},
            {"generator", Meaning::Nothing},
            {"info", Meaning::Nothing},
            {"listoverridetable", Meaning::Nothing},
            {"listtable", Meaning::Nothing},
            {"nonesttables", Meaning::Nothing},
            {"nonshppict", Meaning::Nothing},
            {"objdata", Meaning::Nothing},
            {"panose", Meaning::Nothing},
            {"picprop", Meaning::Nothing},
            {"pict", Meaning::Picture},
            {"pn", Meaning::Nothing},
            {"revtbl", Meaning::Nothing},
            {"shprslt", Meaning::Nothing},
            {"sn", Meaning::ValueName},
            {"stylesheet", Meaning::Nothing},
            {"sv", Meaning::Value},
            {"tc", Meaning::Nothing},
            {"themedata", Meaning::Nothing},
            {"xe", Meaning::Nothing},
        };
        static constexpr std::pair<std::string_view, Target::Kind> kBeside[] = {
            {"header", Target::Kind::Header},   {"headerr", Target::Kind::Header},  {"headerf", Target::Kind::Header},
            {"headerl", Target::Kind::Nothing}, {"footer", Target::Kind::Footer},   {"footerr", Target::Kind::Footer},
            {"footerf", Target::Kind::Footer},  {"footerl", Target::Kind::Nothing},
        };
        if (m_state.meaning == Meaning::Nothing)
        {
            return false;
        }
        if (const Target::Kind* const kind = FindWord(kBeside, word))
        {
            // Those of the first page may be different.
            const bool isFirst = word == "headerf"sv || word == "footerf"sv;
            const std::vector<Block>& known = *kind == Target::Kind::Header ? m_header : m_footer;
            const bool isWanted =
                m_sections.empty() && (isFirst ? m_setup.isFirstOther : known.empty() && !m_setup.isFirstOther);
            BeginTarget(isWanted ? *kind : Target::Kind::Nothing);
            return true;
        }
        if (word == "footnote"sv)
        {
            // What was written last is the number that refers to it.
            ++m_noteCount;
            if (std::vector<Piece>& pieces = m_targets.back().pieces; !pieces.empty() && m_targets.size() == 1)
            {
                pieces.back().note = m_noteCount;
            }
            BeginTarget(Target::Kind::Note);
            return true;
        }
        if (word == "shpinst"sv)
        {
            m_drawings.push_back(std::make_shared<Drawing>());
            m_state.drawings = m_drawings.size();
            m_state.meaning = Meaning::Shape;
            return true;
        }
        if (word == "shptxt"sv)
        {
            BeginTarget(Target::Kind::Shape);
            return true;
        }
        if (const Meaning* const meaning = FindWord(kMeanings, word))
        {
            m_state.meaning = *meaning;
            if (*meaning == Meaning::Picture)
            {
                m_pictureLook = {};
            }
            else if (*meaning == Meaning::Value || *meaning == Meaning::ValueName || *meaning == Meaning::Instruction)
            {
                m_word.clear();
            }
            return true;
        }
        return false;
    }

    void Apply(std::string_view word, std::optional<int> given)
    {
        const int number = given.value_or(0);
        const bool isOn = given.value_or(1) != 0;
        if (word == "bin"sv)
        {
            const size_t length = std::min<size_t>(static_cast<size_t>(std::max(number, 0)), m_rest.size());
            if (m_state.meaning == Meaning::Picture)
            {
                m_picture.insert(m_picture.end(), m_rest.begin(), m_rest.begin() + static_cast<ptrdiff_t>(length));
            }
            m_rest.remove_prefix(length);
            return;
        }
        if (word == "u"sv)
        {
            m_ignored = 0;
            Add(std::wstring(1, static_cast<wchar_t>(number)));
            m_ignored = m_state.skipped;
            return;
        }
        m_ignored = 0;
        Finish();
        if (word == "uc"sv)
        {
            m_state.skipped = std::clamp(number, 0, 10);
        }
        const bool isForExperts = std::exchange(m_state.isForExperts, false);
        if (ApplyMeaning(word))
        {
            return;
        }
        // A group that not everybody has to know, and we do not
        if (isForExperts && word != "shppict"sv && word != "nesttableprops"sv && word != "cs"sv && word != "listtext"sv)
        {
            m_state.meaning = Meaning::Nothing;
            return;
        }
        switch (m_state.meaning)
        {
        case Meaning::Nothing:
        case Meaning::Value:
        case Meaning::ValueName:
            break;
        case Meaning::Picture:
            ApplyToPicture(word, number);
            break;
        case Meaning::Shape:
            ApplyToShapePlace(word, number);
            break;
        case Meaning::Colors:
        {
            const int shift = word == "red"sv ? 16 : word == "green"sv ? 8 : word == "blue"sv ? 0 : -1;
            m_hasColor = m_hasColor || shift >= 0;
            m_color |= shift >= 0 ? static_cast<uint32_t>(std::clamp(number, 0, 255)) << shift : 0;
            break;
        }
        case Meaning::Text:
        case Meaning::Fonts:
        case Meaning::Instruction:
            if (!ApplySign(word) && !ApplyToLetters(word, number, isOn) && !ApplyToParagraph(word, number, isOn) &&
                !ApplyToFrame(word, number) && !ApplyToTable(word, number))
            {
                ApplyToPage(word, number);
            }
            break;
        }
    }

    void ApplyToPicture(std::string_view word, int number)
    {
        const std::pair<std::string_view, int*> numbers[] = {
            {"picw", &m_pictureLook.width},           {"pich", &m_pictureLook.height},
            {"picwgoal", &m_pictureLook.wantedWidth}, {"pichgoal", &m_pictureLook.wantedHeight},
            {"picscalex", &m_pictureLook.scaleX},     {"picscaley", &m_pictureLook.scaleY},
            {"piccropl", &m_pictureLook.cropLeft},    {"piccropt", &m_pictureLook.cropTop},
            {"piccropr", &m_pictureLook.cropRight},   {"piccropb", &m_pictureLook.cropBottom},
        };
        if (int* const* const known = FindWord(numbers, word))
        {
            **known = std::clamp(number, 0, 100'000);
        }
        if (word == "wmetafile"sv && m_pictureLook.wantedWidth == 0)
        {
            // Such a size is written in hundredths of a millimetre.
            constexpr float kTwips = 1440.0f / 2540;
            m_pictureLook.wantedWidth = static_cast<int>(static_cast<float>(m_pictureLook.width) * kTwips);
            m_pictureLook.wantedHeight = static_cast<int>(static_cast<float>(m_pictureLook.height) * kTwips);
        }
        m_pictureLook.isBitmap = m_pictureLook.isBitmap || word == "dibitmap"sv;
    }

    void ApplyToShapePlace(std::string_view word, int number)
    {
        Drawing& drawing = *m_drawings.back();
        const std::pair<std::string_view, float*> sides[] = {{"shpleft", &drawing.frame.left},
                                                             {"shptop", &drawing.frame.top},
                                                             {"shpright", &drawing.frame.right},
                                                             {"shpbottom", &drawing.frame.bottom}};
        static constexpr std::pair<std::string_view, Floating::From> kAcross[] = {
            {"shpbxpage", Floating::From::Page},
            {"shpbxmargin", Floating::From::Margins},
            {"shpbxcolumn", Floating::From::Text}};
        static constexpr std::pair<std::string_view, Floating::From> kDown[] = {
            {"shpbypage", Floating::From::Page},
            {"shpbymargin", Floating::From::Margins},
            {"shpbypara", Floating::From::Text}};
        if (float* const* const side = FindWord(sides, word))
        {
            **side = FromTwips(number);
        }
        else if (const Floating::From* const across = FindWord(kAcross, word))
        {
            drawing.across.from = *across;
        }
        else if (const Floating::From* const down = FindWord(kDown, word))
        {
            drawing.down.from = *down;
        }
        else if (word == "shpwr"sv)
        {
            drawing.wrapping = number;
        }
        else if (word == "shpfblwtxt"sv)
        {
            drawing.isBehind = number != 0;
        }
    }

    bool ApplySign(std::string_view word)
    {
        static constexpr std::pair<std::string_view, wchar_t> kSigns[] = {
            {"tab", L'\t'},           {"line", L'\n'},        {"emdash", L'\x2014'},  {"endash", L'\x2013'},
            {"bullet", L'\x2022'},    {"lquote", L'\x2018'},  {"rquote", L'\x2019'},  {"ldblquote", L'\x201c'},
            {"rdblquote", L'\x201d'}, {"emspace", L'\x2003'}, {"enspace", L'\x2002'}, {"qmspace", L'\x2005'},
        };
        if (const wchar_t* const sign = FindWord(kSigns, word))
        {
            Add(std::wstring(1, *sign));
        }
        else if (word == "par"sv)
        {
            EndParagraph();
        }
        else if (word == "cell"sv || word == "nestcell"sv)
        {
            EndCell(word == "cell"sv ? 1 : std::max(m_state.table, 2));
        }
        else if (word == "row"sv || word == "nestrow"sv)
        {
            EndRow(word == "row"sv ? 1 : std::max(m_state.table, 2));
        }
        else if (word == "sect"sv)
        {
            if (m_targets.size() == 1)
            {
                EndSection();
            }
        }
        else if (word == "page"sv)
        {
            if (m_targets.size() == 1 && (m_hasLetters || !m_targets[0].pieces.empty()))
            {
                EndText(m_targets[0]);
                m_isFull = true;
            }
        }
        else if (word == "chpgn"sv)
        {
            Add(L"1");
        }
        else if (word == "chftn"sv)
        {
            const bool isInNote = m_targets.back().kind == Target::Kind::Note;
            Add(std::to_wstring(isInNote ? m_noteCount : m_noteCount + 1));
        }
        else if (word == "ftnalt"sv)
        {
            // It is at the end of the document.
            m_targets.back().kind = m_targets.size() > 1 ? Target::Kind::Nothing : Target::Kind::Page;
        }
        else if (word == "fldrslt"sv && std::exchange(m_isPageNumber, false))
        {
            Add(L"1");
            Finish();
            m_state.meaning = Meaning::Nothing; // It would be that of another page.
        }
        else
        {
            return false;
        }
        return true;
    }

    bool ApplyToLetters(std::string_view word, int number, bool isOn)
    {
        Format& format = m_state.format;
        Letters& letters = format.letters;
        const std::pair<std::string_view, bool*> switches[] = {
            {"b", &letters.isBold},         {"i", &letters.isItalic},      {"strike", &letters.isStruck},
            {"striked", &letters.isStruck}, {"caps", &letters.isCapital},  {"scaps", &letters.isSmallCapital},
            {"v", &format.isHidden},        {"deleted", &format.isHidden},
        };
        constexpr float kSmaller = 0.65f;
        if (bool* const* const known = FindWord(switches, word))
        {
            **known = isOn;
        }
        else if (word == "plain"sv)
        {
            letters = {.font = kUsualFont, .size = 12, .color = kAutomatic};
            format.isHidden = false;
            m_state.font = m_usualFont;
        }
        else if (word == "f"sv)
        {
            m_state.font = number;
        }
        else if (word == "fcharset"sv)
        {
            m_fonts[m_state.font].codePage = CodePageOf(number);
        }
        else if (word == "cpg"sv)
        {
            m_fonts[m_state.font].codePage = static_cast<UINT>(std::max(number, 0));
        }
        else if (word == "fs"sv)
        {
            letters.size = std::clamp(static_cast<float>(number) / 2, 0.5f, 1638.0f);
        }
        else if (word == "cf"sv)
        {
            letters.color = ColorOf(number);
        }
        else if (word == "cb"sv || word == "chcbpat"sv || word == "highlight"sv)
        {
            letters.marker = ColorOf(number);
        }
        else if (word == "ulnone"sv)
        {
            letters.isUnderlined = false;
        }
        else if (word.starts_with("ul"sv) && word != "ulc"sv)
        {
            letters.isUnderlined = isOn;
        }
        else if (word == "super"sv || word == "sub"sv || word == "nosupersub"sv)
        {
            const bool isRaised = word != "nosupersub"sv && isOn;
            letters.raised = !isRaised ? 0 : word == "super"sv ? 0.33f : -0.14f;
            letters.smaller = isRaised ? kSmaller : 1;
        }
        else if (word == "up"sv || word == "dn"sv)
        {
            letters.raised = (word == "up"sv ? 1.0f : -1.0f) * static_cast<float>(number) / 2 / letters.size;
        }
        else if (word == "expndtw"sv || word == "expnd"sv)
        {
            constexpr float kQuarter = 0.25f;
            letters.between = std::clamp(word == "expnd"sv ? static_cast<float>(number) * kQuarter : FromTwips(number),
                                         -50.0f, 200.0f);
        }
        else
        {
            return false;
        }
        return true;
    }

    bool ApplyToParagraph(std::string_view word, int number, bool isOn)
    {
        Format& format = m_state.format;
        Paragraph& paragraph = format.paragraph;
        static constexpr std::pair<std::string_view, Side> kSides[] = {
            {"ql", Side::Left}, {"qc", Side::Middle}, {"qr", Side::Right}, {"qj", Side::Both}, {"qd", Side::Both}};
        const std::pair<std::string_view, float*> lengths[] = {
            {"li", &paragraph.left},   {"ri", &paragraph.right}, {"fi", &paragraph.first},
            {"sb", &paragraph.before}, {"sa", &paragraph.after},
        };
        static constexpr std::pair<std::string_view, size_t> kEdges[] = {
            {"brdrl", 0}, {"brdrt", 1}, {"brdrr", 2}, {"brdrb", 3}};
        if (const Side* const side = FindWord(kSides, word))
        {
            paragraph.side = *side;
        }
        else if (float* const* const length = FindWord(lengths, word))
        {
            **length = FromTwips(number);
        }
        else if (const size_t* const edge = FindWord(kEdges, word))
        {
            m_pen = &format.edges[*edge];
            m_distance = &format.distances[*edge];
            *m_pen = {.color = 0xff000000, .width = 0.75f};
        }
        else if (word == "box"sv)
        {
            format.edges.fill({.color = 0xff000000, .width = 0.75f});
            m_pen = nullptr;
        }
        else if (word == "pard"sv)
        {
            format.paragraph = {.usualTab = m_usualTab};
            format.edges = {};
            format.distances = {};
            format.beginsPage = format.isCloseToSame = false;
            m_state.table = 0;
            m_state.frame = std::nullopt;
            m_state.shading = {};
            m_leader = 0;
            m_tabSide = Side::Left;
            m_lineHeight = 0;
        }
        else if (word == "sbauto"sv || word == "saauto"sv)
        {
            constexpr float kAutomaticSpace = 14; // as browsers do it
            const bool isBefore = word == "sbauto"sv;
            (isBefore ? paragraph.isBeforeAutomatic : paragraph.isAfterAutomatic) = isOn;
            float& space = isBefore ? paragraph.before : paragraph.after;
            space = isOn ? kAutomaticSpace : space;
        }
        else if (word == "sl"sv)
        {
            m_lineHeight = FromTwips(number);
            SetLineHeight(m_isShare);
        }
        else if (word == "slmult"sv)
        {
            SetLineHeight(number != 0);
        }
        else if (word == "tqr"sv || word == "tqc"sv || word == "tqdec"sv)
        {
            m_tabSide = word == "tqc"sv ? Side::Middle : Side::Right;
        }
        else if (word == "tldot"sv || word == "tlhyph"sv || word == "tlul"sv || word == "tlmdot"sv)
        {
            m_leader = word == "tldot"sv ? L'.' : word == "tlhyph"sv ? L'-' : word == "tlul"sv ? L'_' : L'·';
        }
        else if (word == "tx"sv)
        {
            const Tab tab = {.place = FromTwips(number),
                             .side = std::exchange(m_tabSide, Side::Left),
                             .leader = std::exchange(m_leader, wchar_t{0})};
            constexpr size_t kMost = 100;
            if (paragraph.tabs.size() < kMost)
            {
                paragraph.tabs.push_back(tab);
                std::ranges::sort(paragraph.tabs, {}, &Tab::place);
            }
        }
        else if (word == "cbpat"sv)
        {
            m_state.shading.paper = ColorOf(number);
        }
        else if (word == "cfpat"sv)
        {
            m_state.shading.ink = ColorOf(number);
        }
        else if (word == "shading"sv)
        {
            m_state.shading.share = static_cast<float>(number) / 10'000;
        }
        else if (word == "pagebb"sv)
        {
            format.beginsPage = isOn;
        }
        else if (word == "contextualspace"sv)
        {
            format.isCloseToSame = isOn;
        }
        else if (word == "rtlpar"sv || word == "ltrpar"sv)
        {
            paragraph.isRightToLeft = word == "rtlpar"sv;
        }
        else if (word == "intbl"sv)
        {
            m_state.table = std::max(m_state.table, 1);
        }
        else if (word == "itap"sv)
        {
            constexpr int kDeepest = 20;
            m_state.table = std::clamp(number, 0, kDeepest);
        }
        else
        {
            return ApplyToEdge(word, number);
        }
        return true;
    }

    void SetLineHeight(bool isShare)
    {
        m_isShare = isShare;
        m_state.format.paragraph.lineHeight = m_lineHeight == 0 ? LineHeight{}
                                              : isShare
                                                  ? LineHeight{LineHeight::Kind::Times, std::abs(m_lineHeight) / 12}
                                              : m_lineHeight < 0 ? LineHeight{LineHeight::Kind::Exactly, -m_lineHeight}
                                                                 : LineHeight{LineHeight::Kind::AtLeast, m_lineHeight};
    }

    // Lines are described after it was said where they are.
    bool ApplyToEdge(std::string_view word, int number)
    {
        if (!m_pen || !word.starts_with("br"sv))
        {
            return false;
        }
        if (word == "brdrw"sv)
        {
            m_pen->width = std::clamp(FromTwips(number), 0.0f, 20.0f);
        }
        else if (word == "brdrcf"sv)
        {
            const uint32_t color = ColorOf(number);
            m_pen->color = color != kAutomatic ? color : 0xff000000;
        }
        else if (word == "brsp"sv && m_distance)
        {
            *m_distance = FromTwips(number);
        }
        else if (word == "brdrnone"sv || word == "brdrnil"sv)
        {
            *m_pen = {};
        }
        else if (word == "brdrdash"sv || word == "brdrdot"sv)
        {
            m_pen->dashes = word == "brdrdot"sv ? Pen::Dashes::Dots : Pen::Dashes::Dashes;
        }
        return true;
    }

    // Paragraphs that are somewhere else on the page
    bool ApplyToFrame(std::string_view word, int number)
    {
        static constexpr std::pair<std::string_view, Floating::From> kAcross[] = {
            {"phpg", Floating::From::Page}, {"phmrg", Floating::From::Margins}, {"phcol", Floating::From::Text}};
        static constexpr std::pair<std::string_view, Floating::From> kDown[] = {
            {"pvpg", Floating::From::Page}, {"pvmrg", Floating::From::Margins}, {"pvpara", Floating::From::Text}};
        static constexpr std::pair<std::string_view, Side> kSidesAcross[] = {{"posxl", Side::Left},
                                                                             {"posxi", Side::Left},
                                                                             {"posxc", Side::Middle},
                                                                             {"posxr", Side::Right},
                                                                             {"posxo", Side::Right}};
        static constexpr std::pair<std::string_view, Side> kSidesDown[] = {
            {"posyt", Side::Left}, {"posyil", Side::Left}, {"posyc", Side::Middle}, {"posyb", Side::Right}};
        FrameLook look = m_state.frame.value_or(FrameLook());
        if (const Floating::From* const across = FindWord(kAcross, word))
        {
            look.across.from = *across;
        }
        else if (const Floating::From* const down = FindWord(kDown, word))
        {
            look.down.from = *down;
        }
        else if (const Side* const sideAcross = FindWord(kSidesAcross, word))
        {
            look.across.side = *sideAcross;
        }
        else if (const Side* const sideDown = FindWord(kSidesDown, word))
        {
            look.down.side = *sideDown;
        }
        else if (word == "posx"sv || word == "posnegx"sv)
        {
            look.across.distance = FromTwips(number);
        }
        else if (word == "posy"sv || word == "posnegy"sv)
        {
            look.down.distance = FromTwips(number);
        }
        else if (word == "absw"sv)
        {
            look.width = std::max(FromTwips(number), 0.0f);
        }
        else if (word == "absh"sv)
        {
            look.height = FromTwips(number);
        }
        else if (word == "dfrmtxtx"sv || word == "dxfrtext"sv)
        {
            look.distance = std::clamp(FromTwips(number), 0.0f, 500.0f);
        }
        else if (word == "nowrap"sv)
        {
            look.isAlone = true;
        }
        else
        {
            return false;
        }
        m_state.frame = look;
        return true;
    }

    bool ApplyToTable(std::string_view word, int number)
    {
        static constexpr std::pair<std::string_view, size_t> kEdges[] = {
            {"clbrdrl", 0}, {"clbrdrt", 1}, {"clbrdrr", 2}, {"clbrdrb", 3}};
        static constexpr std::pair<std::string_view, size_t> kRowEdges[] = {
            {"trbrdrl", 0}, {"trbrdrt", 1}, {"trbrdrr", 2}, {"trbrdrb", 3}, {"trbrdrh", 4}, {"trbrdrv", 5}};
        RowLook& row = m_state.isAboutNested ? m_nestedRow : m_row;
        const size_t* const edge = FindWord(kEdges, word);
        const size_t* const rowEdge = FindWord(kRowEdges, word);
        if (edge || rowEdge)
        {
            RowEdge& changed = edge ? m_cell.edges[*edge] : row.edges[*rowEdge];
            changed = {{.color = 0xff000000, .width = 0.75f}, true};
            m_pen = &changed.pen;
            m_distance = nullptr;
        }
        else if (word == "nesttableprops"sv)
        {
            m_state.isAboutNested = true;
        }
        else if (word == "trowd"sv)
        {
            row = {};
            m_cell = {};
            m_cellShading = {};
            m_pen = nullptr;
        }
        else if (word == "cellx"sv)
        {
            constexpr size_t kMost = 100;
            m_cell.right = FromTwips(number);
            m_cell.paper = m_cellShading.Mix();
            if (row.cells.size() < kMost)
            {
                row.cells.push_back(m_cell);
            }
            m_cell = {};
            m_cellShading = {};
            m_pen = nullptr;
        }
        else if (word == "trleft"sv)
        {
            row.left = FromTwips(number);
        }
        else if (word == "trgaph"sv)
        {
            row.margin = std::clamp(FromTwips(number), 0.0f, 200.0f);
        }
        else if (word == "trrh"sv)
        {
            row.height = std::abs(FromTwips(number));
            row.isExact = number < 0;
        }
        else if (word == "trqc"sv || word == "trqr"sv)
        {
            row.side = word == "trqc"sv ? Side::Middle : Side::Right;
        }
        else if (word == "clcbpat"sv)
        {
            m_cellShading.paper = ColorOf(number);
        }
        else if (word == "clcfpat"sv)
        {
            m_cellShading.ink = ColorOf(number);
        }
        else if (word == "clshdng"sv)
        {
            m_cellShading.share = static_cast<float>(number) / 10'000;
        }
        else if (word == "clmgf"sv)
        {
            m_cell.isFirstMerged = true;
        }
        else if (word == "clmrg"sv)
        {
            m_cell.isMerged = true;
        }
        else if (word == "clvmrg"sv)
        {
            m_cell.isContinued = true;
        }
        else if (word == "clvertalc"sv || word == "clvertalb"sv)
        {
            m_cell.side = word == "clvertalc"sv ? Side::Middle : Side::Right;
        }
        else
        {
            return false;
        }
        return true;
    }

    void ApplyToPage(std::string_view word, int number)
    {
        // The first words are for the whole document, the others for one section.
        static constexpr std::pair<std::string_view, float Setup::*> kUsual[] = {
            {"paperw", &Setup::width}, {"paperh", &Setup::height}, {"margl", &Setup::left},
            {"margr", &Setup::right},  {"margt", &Setup::top},     {"margb", &Setup::bottom},
        };
        static constexpr std::pair<std::string_view, float Setup::*> kOwn[] = {
            {"pgwsxn", &Setup::width},        {"pghsxn", &Setup::height},       {"marglsxn", &Setup::left},
            {"margrsxn", &Setup::right},      {"margtsxn", &Setup::top},        {"margbsxn", &Setup::bottom},
            {"headery", &Setup::headerPlace}, {"footery", &Setup::footerPlace}, {"colsx", &Setup::columnSpace},
        };
        static constexpr std::pair<std::string_view, UINT> kPages[] = {{"mac", 10000}, {"pc", 437}, {"pca", 850}};
        constexpr float kMost = 5000;
        const float length = std::clamp(std::abs(FromTwips(number)), 0.0f, kMost);
        if (float Setup::* const* const usual = FindWord(kUsual, word))
        {
            m_usualSetup.** usual = length;
            m_setup.** usual = length;
        }
        else if (float Setup::* const* const own = FindWord(kOwn, word))
        {
            m_setup.** own = length;
        }
        else if (word == "deftab"sv)
        {
            m_usualTab = length;
            m_state.format.paragraph.usualTab = length;
        }
        else if (word == "cols"sv)
        {
            m_setup.columns = std::clamp(number, 1, 20);
        }
        else if (word == "sbknone"sv || word == "sbkcol"sv)
        {
            m_setup.isContinuous = true;
        }
        else if (word == "sectd"sv)
        {
            m_setup = m_usualSetup;
        }
        else if (word == "titlepg"sv)
        {
            m_setup.isFirstOther = true;
        }
        else if (word == "ansicpg"sv)
        {
            m_codePage = number > 0 ? static_cast<UINT>(number) : m_codePage;
        }
        else if (const UINT* const page = FindWord(kPages, word))
        {
            m_codePage = *page;
        }
        else if (word == "deff"sv)
        {
            m_usualFont = number;
            m_state.font = number;
        }
    }

    struct PictureLook
    {
        int width = 0; // in pixels, or in hundredths of a millimetre
        int height = 0;
        int wantedWidth = 0;
        int wantedHeight = 0;
        int scaleX = 100;
        int scaleY = 100;
        int cropLeft = 0;
        int cropTop = 0;
        int cropRight = 0;
        int cropBottom = 0;
        bool isBitmap = false;
    };
    static constexpr uint32_t kOwnPicture = 1;
    static constexpr uint32_t kPaperPicture = 2;

    std::string_view m_rest;
    State m_state;
    std::vector<State> m_states; // of the groups around this one
    std::map<int, Font> m_fonts;
    std::vector<uint32_t> m_colors;
    Typesetter m_typesetter;
    std::string m_bytes;    // of a letter that is not complete yet
    std::wstring m_pending; // letters that look the same
    std::wstring m_word;    // letters that are not for the text
    int m_ignored = 0;
    UINT m_codePage = 1252;
    int m_usualFont = 0;
    uint32_t m_color = 0;
    bool m_hasColor = false;

    std::vector<uint8_t> m_picture;
    PictureLook m_pictureLook;
    int m_firstDigit = -1;

    std::vector<Target> m_targets;                    // the page, and what is written in the middle of it
    std::vector<std::shared_ptr<Drawing>> m_drawings; // one in the other
    std::string m_valueName;
    std::shared_ptr<const Picture> m_valuePicture;
    std::vector<Section> m_sections;
    std::vector<Block> m_header;
    std::vector<Block> m_footer;
    std::map<int, std::vector<Block>> m_notes;
    int m_noteCount = 0;

    RowLook m_row;
    RowLook m_nestedRow;
    RowLook::CellLook m_cell;
    Shading m_cellShading;
    Pen* m_pen = nullptr;
    float* m_distance = nullptr;
    float m_lineHeight = 0;
    bool m_isShare = false;
    Side m_tabSide = Side::Left;
    wchar_t m_leader = 0;
    float m_usualTab = 36;

    Setup m_usualSetup; // of all sections that do not say anything else
    Setup m_setup;
    bool m_isNewSection = false;
    bool m_isPageNumber = false;
    bool m_hasLetters = false;
    bool m_isFull = false;
};

} // namespace

bool IsRichText(std::span<const uint8_t> beginning) noexcept
{
    return std::string_view(reinterpret_cast<const char*>(beginning.data()), beginning.size()).starts_with("{\\rtf"sv);
}

std::unique_ptr<PictureReader> OpenRichText(std::span<const uint8_t> file)
{
    return RichTextReader(file).Read();
}

} // namespace lc
