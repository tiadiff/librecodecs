#include "pch.h"

#include "office/letters.h"

#include <cmath>
#include <string>

namespace lc
{
namespace
{

using namespace std::string_literals;
using namespace std::string_view_literals;

constexpr float kEndless = 100'000;
constexpr float kNearly = 0.05f;
constexpr wchar_t kDrawn = 0xfffc; // stands for something else than a letter

// What comes instead of fonts that Windows does not have, and what has to be changed so that lines break and end at the
// same places: how large it is, the height of a line, and how much wider a space is, in shares of the size
struct Substitute
{
    std::wstring_view name;
    std::wstring_view other;
    float size = 1;
    float above = 0; // 0 if the lines stay as they are
    float below = 0;
    float space = 0;
};

constexpr Substitute kSubstitutes[] = {
    {L"Aptos", L"Segoe UI", 0.97f, 0.939f, 0.282f, -0.063f},
    {L"Aptos Display", L"Segoe UI", 0.95f, 0.939f, 0.282f, -0.067f},
    {L"Aptos Narrow", L"Calibri"},
    {L"Arial Narrow", L"Calibri"},
    {L"Arimo", L"Arial"},
    {L"Bitstream Vera Sans", L"Verdana"},
    {L"Book Antiqua", L"Palatino Linotype"},
    {L"Bookman Old Style", L"Georgia"},
    {L"CMU Serif", L"Times New Roman"},
    {L"Caladea", L"Cambria"},
    {L"Carlito", L"Calibri"},
    {L"Century", L"Georgia"},
    {L"Century Gothic", L"Segoe UI"},
    {L"Century Schoolbook", L"Georgia"},
    {L"Courier", L"Courier New"},
    {L"Cousine", L"Courier New"},
    {L"DejaVu Sans", L"Verdana"},
    {L"DejaVu Sans Mono", L"Consolas"},
    {L"Garamond", L"Times New Roman", 0.95f},
    {L"Gill Sans MT", L"Segoe UI"},
    {L"Helvetica", L"Arial"},
    {L"Helvetica Neue", L"Arial"},
    {L"Inter", L"Segoe UI"},
    {L"Lato", L"Calibri"},
    {L"Liberation Mono", L"Courier New"},
    {L"Liberation Sans", L"Arial"},
    {L"Liberation Serif", L"Times New Roman"},
    {L"Lucida Grande", L"Lucida Sans Unicode"},
    {L"Menlo", L"Consolas"},
    {L"Monaco", L"Consolas"},
    {L"Monotype Sorts", L"Wingdings"},
    {L"Montserrat", L"Segoe UI"},
    {L"Nimbus Roman No9 L", L"Times New Roman"},
    {L"Open Sans", L"Segoe UI"},
    {L"Poppins", L"Segoe UI"},
    {L"Roboto", L"Arial"},
    {L"Source Code Pro", L"Consolas"},
    {L"Times", L"Times New Roman"},
    {L"Tinos", L"Times New Roman"},
    {L"ZapfDingbats", L"Wingdings"},
};

bool IsSymbolFont(std::wstring_view name) noexcept
{
    return name == L"Symbol"sv || name.starts_with(L"Wingdings"sv) || name == L"Webdings"sv ||
           name == L"Monotype Sorts"sv || name == L"ZapfDingbats"sv;
}

bool IsEastern(wchar_t letter) noexcept
{
    return (letter >= 0x2e80 && letter < 0xa000) || (letter >= 0xac00 && letter < 0xd7b0) ||
           (letter >= 0xf900 && letter < 0xfb00) || (letter >= 0xff00 && letter < 0xfff0);
}

bool IsSpecial(wchar_t letter) noexcept
{
    return letter == L'\t' || letter == L'\n' || letter == kDrawn;
}

} // namespace

Typesetter::Typesetter()
{
    THROW_IF_FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                        reinterpret_cast<IUnknown**>(m_factory.put())));
    THROW_IF_FAILED(m_factory->GetSystemFontCollection(&m_fonts, FALSE));
    THROW_IF_FAILED(m_factory->GetGdiInterop(&m_oldNames));
}

// Programs also say "Calibri Light", which is only a part of another font here.
std::optional<Typesetter::Font> Typesetter::FindOld(const std::wstring& name) const
{
    LOGFONTW wanted{.lfCharSet = DEFAULT_CHARSET};
    wil::com_ptr<IDWriteFont> font;
    wil::com_ptr<IDWriteFontFamily> family;
    wil::com_ptr<IDWriteLocalizedStrings> names;
    UINT32 length = 0;
    if (name.size() >= std::size(wanted.lfFaceName))
    {
        return std::nullopt;
    }
    std::ranges::copy(name, wanted.lfFaceName);
    if (FAILED(m_oldNames->CreateFontFromLOGFONT(&wanted, &font)) || FAILED(font->GetFontFamily(&family)) ||
        FAILED(family->GetFamilyNames(&names)) || FAILED(names->GetStringLength(0, &length)))
    {
        return std::nullopt;
    }
    std::wstring text(length, L'\0');
    THROW_IF_FAILED(names->GetString(0, text.data(), length + 1));
    return Font{text, font->GetWeight(), font->GetStretch()};
}

const Typesetter::Font& Typesetter::Find(const std::wstring& name)
{
    const auto known = m_known.find(name);
    if (known != m_known.end())
    {
        return known->second;
    }
    const auto find = [&](const std::wstring& family) {
        UINT32 index = 0;
        BOOL isThere = FALSE;
        const bool isFound = SUCCEEDED(m_fonts->FindFamilyName(family.c_str(), &index, &isThere)) && isThere;
        return isFound ? std::optional(Font{family}) : FindOld(family);
    };
    std::optional<Font> font = find(name);
    if (!font)
    {
        const auto other = std::ranges::find(kSubstitutes, name, &Substitute::name);
        const Substitute substitute = other != std::end(kSubstitutes) ? *other : Substitute{name, L"Calibri"sv};
        font = find(std::wstring(substitute.other)).value_or(Font{L"Segoe UI"});
        font->size = substitute.size;
        font->above = substitute.above;
        font->below = substitute.below;
        font->space = substitute.space;
    }
    return m_known.emplace(name, *font).first->second;
}

void Typesetter::Style(IDWriteTextLayout& layout, const Letters& letters, std::wstring_view text, UINT32 begin)
{
    constexpr int kBold = 700;
    const DWRITE_TEXT_RANGE range = {begin, static_cast<UINT32>(text.size())};
    const Font& font = Find(letters.font);
    const int weight = letters.isBold ? std::max(font.weight, kBold) : font.weight;
    const float size = std::isfinite(letters.size) ? std::clamp(letters.size * font.size, 0.5f, 2000.0f) : 10.0f;
    THROW_IF_FAILED(layout.SetFontFamilyName(font.family.c_str(), range));
    THROW_IF_FAILED(layout.SetFontSize(size, range));
    THROW_IF_FAILED(layout.SetFontWeight(static_cast<DWRITE_FONT_WEIGHT>(weight), range));
    THROW_IF_FAILED(layout.SetFontStretch(static_cast<DWRITE_FONT_STRETCH>(font.stretch), range));
    THROW_IF_FAILED(layout.SetFontStyle(letters.isItalic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, range));
    if (letters.between == 0 && font.space == 0)
    {
        return;
    }
    const auto spaced = wil::com_query<IDWriteTextLayout1>(&layout);
    THROW_IF_FAILED(spaced->SetCharacterSpacing(0, letters.between, 0, range));
    const float space = letters.between + font.space * letters.size;
    for (size_t place = text.find(L' '); font.space != 0 && place != text.npos; place = text.find(L' ', place + 1))
    {
        THROW_IF_FAILED(spaced->SetCharacterSpacing(0, space, 0, {begin + static_cast<UINT32>(place), 1}));
    }
}

wil::com_ptr<IDWriteTextLayout> Typesetter::Lay(std::wstring_view text, const Letters& letters)
{
    wil::com_ptr<IDWriteTextFormat> format;
    THROW_IF_FAILED(m_factory->CreateTextFormat(Find(letters.font).family.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10, L"",
                                                &format));
    THROW_IF_FAILED(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
    wil::com_ptr<IDWriteTextLayout> layout;
    THROW_IF_FAILED(m_factory->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format.get(), kEndless,
                                                kEndless, &layout));
    const DWRITE_TEXT_RANGE whole = {0, static_cast<UINT32>(text.size())};
    Style(*layout, letters, text, 0);
    THROW_IF_FAILED(layout->SetStrikethrough(letters.isStruck, whole));
    if (letters.isRightToLeft)
    {
        // It still begins at the left edge of its place.
        THROW_IF_FAILED(layout->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT));
        THROW_IF_FAILED(layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING));
    }
    return layout;
}

Typesetter::Height Typesetter::Measure(IDWriteTextLayout& layout, const Letters& letters)
{
    DWRITE_LINE_METRICS metrics{};
    UINT32 count = 0;
    THROW_IF_FAILED(layout.GetLineMetrics(&metrics, 1, &count));
    const Font& font = Find(letters.font);
    const bool isUsual = font.above == 0;
    return {.above = isUsual ? metrics.baseline : font.above * letters.size,
            .below = isUsual ? metrics.height - metrics.baseline : font.below * letters.size,
            .drawnAbove = metrics.baseline};
}

float Typesetter::WidthOf(std::wstring_view text, const Letters& letters)
{
    DWRITE_TEXT_METRICS metrics{};
    THROW_IF_FAILED(Lay(text, letters)->GetMetrics(&metrics));
    return metrics.widthIncludingTrailingWhitespace;
}

void Typesetter::DrawStretched(PrintedPage& page, std::wstring_view text, const Letters& letters, const Frame& frame)
{
    const auto layout = Lay(text, letters);
    THROW_IF_FAILED(layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
    DWRITE_TEXT_METRICS metrics{};
    THROW_IF_FAILED(layout->GetMetrics(&metrics));
    THROW_IF_FAILED(layout->SetMaxWidth(std::max(metrics.width, 1.0f)));
    THROW_IF_FAILED(layout->SetMaxHeight(std::max(metrics.height, 1.0f)));
    // What is drawn is a little smaller than the lines are.
    DWRITE_OVERHANG_METRICS outside{};
    THROW_IF_FAILED(layout->GetOverhangMetrics(&outside));
    const float left = -outside.left;
    const float top = -outside.top;
    const float width = metrics.width + outside.right - left;
    const float height = metrics.height + outside.bottom - top;
    if (!(width > 0 && height > 0 && frame.Width() > 0 && frame.Height() > 0))
    {
        return;
    }
    const auto before = page.Turned();
    page.Turn(D2D1::Matrix3x2F::Translation(-left, -top) *
              D2D1::Matrix3x2F::Scale(frame.Width() / width, frame.Height() / height) *
              D2D1::Matrix3x2F::Translation(frame.left, frame.top) * *D2D1::Matrix3x2F::ReinterpretBaseType(&before));
    page.DrawLetters(layout, {0, 0}, letters.color);
    page.Turn(before);
}

float Typesetter::HeightOf(const Letters& letters)
{
    const Height height = Measure(*Lay(L"x"sv, letters), letters);
    return height.above + height.below;
}

class Typesetter::LineBreaker
{
public:
    LineBreaker(Typesetter& typesetter, const Paragraph& paragraph, float width)
        : m_typesetter(typesetter), m_paragraph(paragraph), m_width(width)
    {
        constexpr size_t kLongest = 50'000; // Nobody can see more on a page.
        for (const Piece& piece : paragraph.pieces)
        {
            if (m_text.size() + piece.text.size() > kLongest)
            {
                break;
            }
            Add(piece);
        }
        Measure();
    }

    std::vector<Line> BreakLines(const Space& space)
    {
        constexpr size_t kMostLines = 2000;
        constexpr float kNarrowest = 36;
        constexpr float kStep = 4;
        constexpr int kMostTries = 500;
        std::vector<Line> lines;
        float top = 0;
        float height = MakeLine(0, 0, true).height; // Nothing is in this one, and the others are probably as high.
        bool isMore = true;
        while (isMore && lines.size() < kMostLines)
        {
            auto [least, most] = space ? space(top, height) : std::pair(0.0f, m_width);
            for (int tries = 0; most - least < std::min(kNarrowest, m_width) && tries < kMostTries; ++tries)
            {
                top += kStep;
                std::tie(least, most) = space ? space(top, height) : std::pair(0.0f, m_width);
            }
            const float left = std::max(least, m_paragraph.left + (lines.empty() ? m_paragraph.first : 0));
            const float right = std::max(std::min(most, m_width - m_paragraph.right), left + 1);
            const size_t begin = m_next;
            const float reach = FindEnd(left, right);
            const bool isBroken = m_next > begin && m_all[m_next - 1].letter == L'\n';
            isMore = m_next < m_all.size() || isBroken;
            Line line = MakeLine(begin, left, !isMore || isBroken);
            line.top = top;
            Arrange(line, reach, !isMore || isBroken);
            height = line.height;
            top += height;
            lines.push_back(std::move(line));
        }
        return lines;
    }

private:
    // Everything between two changes of how it looks
    struct Run
    {
        size_t end = 0;
        const Piece* piece = nullptr;
        Letters letters;
    };
    // What cannot be divided, which is a letter in most cases
    struct Unit
    {
        size_t begin = 0;
        size_t end = 0;
        size_t run = 0;
        wchar_t letter = 0; // the first one
        float width = 0;
        bool isSpace = false;
        bool canEndLine = false;
    };

    void Add(const Piece& piece)
    {
        std::wstring text = piece.draw ? std::wstring(1, kDrawn) : piece.text;
        const Letters& look = piece.letters;
        // There are several signs that end a line, and others that cannot be seen.
        std::ranges::replace_if(
            text,
            [](wchar_t letter) {
                return letter == 0x2028 || letter == 0x2029 || letter == 0x85 || (letter >= 0xa && letter <= 0xd);
            },
            L'\n');
        std::erase_if(text, [](wchar_t letter) { return letter < L' ' && letter != L'\n' && letter != L'\t'; });
        // Small capitals have two sizes, and some scripts have fonts of their own.
        const auto isSmall = [&](wchar_t letter) { return look.isSmallCapital && IsCharLowerW(letter); };
        const auto isOther = [&](wchar_t letter) { return !look.eastern.empty() && IsEastern(letter); };
        for (size_t begin = 0; begin < text.size();)
        {
            const wchar_t first = text[begin];
            size_t end = begin + 1;
            while (end < text.size() && !IsSpecial(first) && !IsSpecial(text[end]) &&
                   isSmall(text[end]) == isSmall(first) && isOther(text[end]) == isOther(first))
            {
                ++end;
            }
            Run run{.end = m_text.size() + end, .piece = &piece, .letters = look};
            constexpr float kSmallCapital = 0.8f;
            run.letters.size *= look.smaller * (isSmall(first) ? kSmallCapital : 1);
            run.letters.font = isOther(first) ? look.eastern : look.font;
            m_runs.push_back(std::move(run));
            begin = end;
        }
        if (look.isCapital || look.isSmallCapital)
        {
            CharUpperBuffW(text.data(), static_cast<DWORD>(text.size()));
        }
        if (IsSymbolFont(look.font))
        {
            // Their letters have places of their own.
            constexpr wchar_t kSymbols = 0xf000;
            std::ranges::transform(text, text.begin(), [](wchar_t letter) {
                return letter > L' ' && letter < 0x100 ? static_cast<wchar_t>(letter + kSymbols) : letter;
            });
        }
        m_text += text;
    }

    // Puts everything into a single line, which tells how wide each letter is, and where a line can end.
    void Measure()
    {
        std::wstring text = m_text;
        std::ranges::replace_if(text, IsSpecial, L' ');
        const auto layout = m_typesetter.Lay(text, m_paragraph.end);
        size_t begin = 0;
        for (const Run& run : m_runs)
        {
            const std::wstring_view part = std::wstring_view(text).substr(begin, run.end - begin);
            m_typesetter.Style(*layout, run.letters, part, static_cast<UINT32>(begin));
            begin = run.end;
        }
        UINT32 count = 0;
        layout->GetClusterMetrics(nullptr, 0, &count);
        std::vector<DWRITE_CLUSTER_METRICS> clusters(std::max(count, 1u));
        THROW_IF_FAILED(layout->GetClusterMetrics(clusters.data(), count, &count));
        size_t place = 0;
        size_t run = 0;
        for (const DWRITE_CLUSTER_METRICS& cluster : std::span(clusters).first(m_text.empty() ? 0 : count))
        {
            run += place >= m_runs[run].end && run + 1 < m_runs.size() ? 1 : 0;
            const wchar_t letter = m_text[place];
            const bool isDrawn = m_runs[run].piece->draw != nullptr;
            if (isDrawn && !m_all.empty())
            {
                m_all.back().canEndLine = true;
            }
            m_all.push_back({.begin = place,
                             .end = place + cluster.length,
                             .run = run,
                             .letter = letter,
                             .width = isDrawn ? m_runs[run].piece->width : cluster.width,
                             .isSpace = cluster.isWhitespace && !IsSpecial(letter),
                             .canEndLine = cluster.canWrapLineAfter || IsSpecial(letter)});
            place += cluster.length;
        }
    }

    Tab NextTab(float x) const
    {
        // The second line begins farther to the right, and there the letters behind a number begin.
        const bool isHanging = m_paragraph.first < 0 && x < m_paragraph.left - kNearly;
        for (const Tab& tab : m_paragraph.tabs)
        {
            if (tab.place > x + kNearly && (!isHanging || tab.place < m_paragraph.left - kNearly))
            {
                return tab;
            }
        }
        const float step = std::max(m_paragraph.usualTab, 1.0f);
        return {isHanging ? m_paragraph.left : (std::floor((x + kNearly) / step) + 1) * step};
    }

    // How wide a tab is depends on what comes behind it, if that has to end there.
    float WidthOfTab(size_t index, const Tab& tab, float x) const
    {
        float following = 0;
        for (size_t i = index + 1; tab.side != Side::Left && i < m_all.size(); ++i)
        {
            if (m_all[i].letter == L'\t' || m_all[i].letter == L'\n')
            {
                break;
            }
            following += m_all[i].width;
        }
        return std::max(tab.place - x - following * (tab.side == Side::Middle ? 0.5f : 1.0f), 0.0f);
    }

    // Takes as much as there is space for. Returns where the line has to end.
    float FindEnd(float x, float right)
    {
        const size_t begin = m_next;
        size_t possible = begin;
        for (; m_next < m_all.size(); ++m_next)
        {
            Unit& unit = m_all[m_next];
            if (unit.letter == L'\n')
            {
                ++m_next;
                return right;
            }
            if (unit.letter == L'\t')
            {
                const Tab tab = NextTab(x);
                unit.width = WidthOfTab(m_next, tab, x);
                const bool isWanted =
                    std::ranges::any_of(m_paragraph.tabs, [&](const Tab& each) { return each.place == tab.place; });
                right = isWanted ? std::max(right, tab.place) : right;
            }
            const bool isTooWide = m_paragraph.isWrapped && !unit.isSpace && x + unit.width > right + kNearly;
            if (isTooWide && m_next > begin)
            {
                m_next = possible > begin ? possible : m_next;
                return right;
            }
            x += unit.width;
            possible = unit.canEndLine ? m_next + 1 : possible;
        }
        return right;
    }

    // Everything from there to where the next line begins. Spaces count at the end of the last line, but not where a
    // line was broken.
    Line MakeLine(size_t begin, float left, bool isLast)
    {
        size_t end = m_next;
        while (end > begin && ((m_all[end - 1].isSpace && !isLast) || m_all[end - 1].letter == L'\n'))
        {
            --end;
        }
        Line line{.left = left};
        float x = left;
        float ascent = 0;
        float descent = 0;
        float letters = 0; // the height without pictures
        for (size_t i = begin; i < end;)
        {
            const Run& run = m_runs[m_all[i].run];
            Line::Part part{.piece = run.piece, .color = run.letters.color, .left = x};
            const size_t first = i;
            for (; i < end && m_all[i].run == m_all[first].run; ++i)
            {
                part.width += m_all[i].width;
                if (m_all[i].isSpace)
                {
                    part.spaces.push_back(static_cast<UINT32>(m_all[i].begin - m_all[first].begin));
                }
            }
            if (run.piece->draw)
            {
                part.above = run.piece->height;
                ascent = std::max(ascent, part.above);
            }
            else
            {
                const size_t place = m_all[first].begin;
                const bool isTab = m_all[first].letter == L'\t';
                part.letters = m_typesetter.Lay(isTab ? FillTab(x, part.width, run.letters)
                                                      : m_text.substr(place, m_all[i - 1].end - place),
                                                run.letters);
                const Height height = m_typesetter.Measure(*part.letters, run.letters);
                part.above = height.drawnAbove;
                part.raised = run.piece->letters.raised * run.piece->letters.size;
                ascent = std::max(ascent, height.above + part.raised);
                descent = std::max(descent, height.below - part.raised);
                letters = std::max(letters, height.above + height.below);
            }
            x += part.width;
            line.parts.push_back(std::move(part));
        }
        if (line.parts.empty())
        {
            const Letters& look = begin < m_all.size() ? m_runs[m_all[begin].run].letters : m_paragraph.end;
            const Height height = m_typesetter.Measure(*m_typesetter.Lay(L"x"sv, look), look);
            ascent = height.above;
            descent = height.below;
        }
        line.width = x - left;
        FindHeight(line, ascent, ascent + descent, letters > 0 ? letters : m_typesetter.HeightOf(m_paragraph.end));
        return line;
    }

    // The dots between the title of a chapter and its page, for example
    std::wstring FillTab(float x, float width, const Letters& letters)
    {
        const wchar_t leader = NextTab(x).leader;
        constexpr size_t kMost = 1000;
        const float one = leader != 0 ? m_typesetter.WidthOf(std::wstring(10, leader), letters) / 10 : 0;
        return one > 0 ? std::wstring(std::min(static_cast<size_t>(width / one), kMost), leader) : L" "s;
    }

    void FindHeight(Line& line, float ascent, float natural, float letters) const
    {
        const float wanted = m_paragraph.lineHeight.value;
        const float grid = m_paragraph.grid;
        line.above = ascent;
        switch (m_paragraph.lineHeight.kind)
        {
        case LineHeight::Kind::Times:
            if (grid > 0)
            {
                // As many of the lines on the paper as it needs, and in the middle of them
                line.height = std::max(std::ceil(natural / grid - kNearly), 1.0f) * grid * std::max(wanted, 1.0f);
                line.above += (line.height - natural) / 2;
                break;
            }
            line.height = natural + letters * (wanted - 1); // Pictures stay as they are.
            line.above += std::min(line.height - natural, 0.0f);
            break;
        case LineHeight::Kind::AtLeast:
            line.height = std::max(natural, wanted);
            line.above += line.height - natural;
            break;
        case LineHeight::Kind::Exactly:
            line.height = wanted;
            line.above = 0.8f * wanted;
            break;
        }
    }

    // Moves the letters to where the paragraph wants them.
    void Arrange(Line& line, float right, bool isLast) const
    {
        const float rest = right - line.left - line.width;
        size_t spaces = 0;
        std::ranges::for_each(line.parts, [&](const Line::Part& part) { spaces += part.spaces.size(); });
        if (m_paragraph.side == Side::Both && !isLast && spaces > 0 && rest > 0)
        {
            const float more = rest / static_cast<float>(spaces);
            float moved = 0;
            for (Line::Part& part : line.parts)
            {
                part.left += moved;
                for (const UINT32 place : part.spaces)
                {
                    const auto spaced = part.letters.query<IDWriteTextLayout1>();
                    const float usual = part.piece->letters.between;
                    THROW_IF_FAILED(spaced->SetCharacterSpacing(0, usual + more, 0, {place, 1}));
                }
                part.width += more * static_cast<float>(part.spaces.size());
                moved += more * static_cast<float>(part.spaces.size());
            }
            line.width += moved;
        }
        const float moved = m_paragraph.side == Side::Middle ? rest / 2 : m_paragraph.side == Side::Right ? rest : 0;
        line.left += moved;
        std::ranges::for_each(line.parts, [&](Line::Part& part) { part.left += moved; });
        TurnRound(line);
    }

    // What is written from the right to the left. In such a paragraph, others are still written from the left.
    void TurnRound(Line& line) const
    {
        const bool isPaged = m_paragraph.isRightToLeft;
        const auto isOther = [&](const Line::Part& part) { return part.piece->letters.isRightToLeft != isPaged; };
        for (size_t i = 0; i < line.parts.size();)
        {
            size_t end = i;
            float width = 0;
            for (; end < line.parts.size() && isOther(line.parts[end]) == isOther(line.parts[i]); ++end)
            {
                width += line.parts[end].width;
            }
            const float left = line.parts[i].left;
            for (; i < end; ++i)
            {
                float& place = line.parts[i].left;
                place = isOther(line.parts[i]) ? 2 * left + width - place - line.parts[i].width : place;
            }
        }
        if (isPaged)
        {
            std::ranges::for_each(line.parts, [&](Line::Part& part) { part.left = m_width - part.left - part.width; });
            line.left = m_width - line.left - line.width;
        }
    }

    Typesetter& m_typesetter;
    const Paragraph& m_paragraph;
    const float m_width;
    std::wstring m_text;
    std::vector<Run> m_runs;
    std::vector<Unit> m_all;
    size_t m_next = 0; // the beginning of the next line
};

std::vector<Line> Typesetter::Set(const Paragraph& paragraph, float width, const Space& space)
{
    return LineBreaker(*this, paragraph, width).BreakLines(space);
}

void Typesetter::Draw(PrintedPage& page, const Line& line, float left, float top)
{
    for (const Line::Part& part : line.parts)
    {
        const float x = left + part.left;
        page.Fill({x, top, x + part.width, top + line.height}, part.piece->letters.marker);
    }
    for (const Line::Part& part : line.parts)
    {
        const float x = left + part.left;
        const float y = top + line.above - part.above - part.raised;
        if (!part.letters)
        {
            part.piece->draw(page, x, y);
            continue;
        }
        page.DrawLetters(part.letters, {x, y}, part.color);
        if (part.piece->letters.isUnderlined)
        {
            // DirectWrite leaves out spaces, but people underline them to have a place where somebody can write.
            constexpr float kDistance = 0.11f;
            constexpr float kThickness = 0.06f;
            const float size = part.piece->letters.size * part.piece->letters.smaller;
            const float below = top + line.above - part.raised + kDistance * size;
            page.DrawLine({x, below}, {x + part.width, below}, {part.color, kThickness * size});
        }
    }
}

} // namespace lc
