#include "pch.h"

#include "office/web_page.h"
#include "common/text.h"
#include "common/xml.h"
#include "office/format.h"
#include "office/package.h"

#include <charconv>
#include <cmath>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr float kPixel = 0.75f; // in points
constexpr int kDeepest = 60;
constexpr std::string_view kSpaces = " \t\r\n\f";

bool IsAny(std::string_view name, std::initializer_list<std::string_view> names) noexcept
{
    return std::ranges::find(names, name) != names.end();
}

std::string ToLower(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char letter) { return static_cast<char>(tolower(letter)); });
    return result;
}

std::string_view Trim(std::string_view text) noexcept
{
    text.remove_prefix(std::min(text.find_first_not_of(kSpaces), text.size()));
    return text.substr(0, text.find_last_not_of(kSpaces) + 1); // 0 if there is nothing
}

// --- Elements -------------------------------------------------------------------------------------------------------

struct Element
{
    std::string name; // in small letters. Empty if these are only letters.
    std::string_view text;
    std::vector<std::pair<std::string, std::string_view>> attributes;
    std::vector<Element> items;

    std::string_view operator[](std::string_view attribute) const noexcept
    {
        const auto found = std::ranges::find(attributes, attribute, &std::pair<std::string, std::string_view>::first);
        return found != attributes.end() ? found->second : std::string_view();
    }
};

bool IsBlock(std::string_view name) noexcept
{
    return IsAny(name, {"p",    "div", "table",  "ul",       "ol",      "li",      "dl",     "dt",
                        "dd",   "h1",  "h2",     "h3",       "h4",      "h5",      "h6",     "blockquote",
                        "pre",  "hr",  "center", "address",  "section", "article", "header", "footer",
                        "main", "nav", "form",   "fieldset", "body",    "html",    "figure", "figcaption"});
}

// Nobody has to close what he has opened, and many do not.
class Parser
{
public:
    explicit Parser(std::string_view text) noexcept : m_rest(text) {}

    Element Parse()
    {
        constexpr size_t kMost = 100'000;
        Element root{.name = "html"};
        m_open = {&root};
        for (size_t count = 0; !m_rest.empty() && count < kMost; ++count)
        {
            const size_t begin = std::min(m_rest.find('<'), m_rest.size());
            if (begin > 0)
            {
                m_open.back()->items.push_back({.text = m_rest.substr(0, begin)});
                m_rest.remove_prefix(begin);
            }
            else
            {
                ReadTag();
            }
        }
        return root;
    }

    // Everything about looks that was written in the beginning
    const std::string& Styles() const noexcept { return m_styles; }

private:
    void SkipBehind(std::string_view end)
    {
        const size_t place = m_rest.find(end);
        m_rest.remove_prefix(place == m_rest.npos ? m_rest.size() : place + end.size());
    }

    void ReadTag()
    {
        if (m_rest.starts_with("<!--"sv))
        {
            SkipBehind("-->"sv);
            return;
        }
        const char next = m_rest.size() > 1 ? m_rest[1] : ' ';
        if (next == '!' || next == '?')
        {
            SkipBehind(">"sv);
            return;
        }
        if (next != '/' && isalpha(static_cast<unsigned char>(next)) == 0)
        {
            m_open.back()->items.push_back({.text = m_rest.substr(0, 1)}); // It is only a sign.
            m_rest.remove_prefix(1);
            return;
        }
        const bool isEnd = next == '/';
        m_rest.remove_prefix(isEnd ? 2 : 1);
        const size_t length = std::min(m_rest.find_first_of(" \t\r\n\f/>"), m_rest.size());
        Element element{.name = ToLower(m_rest.substr(0, length))};
        m_rest.remove_prefix(length);
        const bool isAlone = ReadAttributes(element);
        if (isEnd)
        {
            Close(element.name);
            return;
        }
        if (IsAny(element.name, {"style", "script", "title", "textarea", "noscript", "svg", "head"}) && !isAlone &&
            element.name != "head"sv)
        {
            // What is inside is something else.
            const std::string end = "</" + element.name;
            const std::string_view before = m_rest;
            size_t place = 0;
            do
            {
                place = std::min(before.find('<', place), before.size());
            } while (place < before.size() && ToLower(before.substr(place, end.size())) != end && ++place > 0);
            m_styles += element.name == "style"sv ? before.substr(0, place) : ""sv;
            m_rest.remove_prefix(place);
            SkipBehind(">"sv);
            return;
        }
        CloseBefore(element.name);
        const bool isEmpty = isAlone || IsAny(element.name, {"br", "hr", "img", "input", "meta", "link", "col", "area",
                                                             "base", "wbr", "o:p"});
        m_open.back()->items.push_back(std::move(element));
        if (!isEmpty && m_open.size() < size_t{2} * kDeepest)
        {
            m_open.push_back(&m_open.back()->items.back());
        }
    }

    // Returns whether it is closed right away.
    bool ReadAttributes(Element& element)
    {
        while (true)
        {
            m_rest.remove_prefix(std::min(m_rest.find_first_not_of(kSpaces), m_rest.size()));
            if (m_rest.empty() || m_rest[0] == '>')
            {
                m_rest.remove_prefix(m_rest.empty() ? 0 : 1);
                return false;
            }
            if (m_rest.starts_with("/>"sv))
            {
                m_rest.remove_prefix(2);
                return true;
            }
            const size_t length = std::max<size_t>(std::min(m_rest.find_first_of("= \t\r\n\f/>", 1), m_rest.size()), 1);
            std::string name = ToLower(m_rest.substr(0, length));
            m_rest.remove_prefix(length);
            m_rest.remove_prefix(std::min(m_rest.find_first_not_of(kSpaces), m_rest.size()));
            std::string_view value;
            if (m_rest.starts_with('='))
            {
                m_rest.remove_prefix(1);
                m_rest.remove_prefix(std::min(m_rest.find_first_not_of(kSpaces), m_rest.size()));
                const bool isQuoted = m_rest.starts_with('"') || m_rest.starts_with('\'');
                const size_t end = isQuoted ? m_rest.find(m_rest[0], 1) : m_rest.find_first_of(" \t\r\n\f>");
                value = m_rest.substr(isQuoted ? 1 : 0, std::min(end, m_rest.size()) - (isQuoted ? 1 : 0));
                m_rest.remove_prefix(end == m_rest.npos ? m_rest.size() : end + (isQuoted ? 1 : 0));
            }
            element.attributes.emplace_back(std::move(name), value);
        }
    }

    // Closes the last one that is called like this, unless it is outside of the walls around here.
    void CloseUpTo(std::string_view name, std::initializer_list<std::string_view> walls)
    {
        for (size_t i = m_open.size() - 1; i > 0; --i)
        {
            if (m_open[i]->name == name)
            {
                m_open.resize(i);
                return;
            }
            if (IsAny(m_open[i]->name, walls))
            {
                return;
            }
        }
    }

    void CloseBefore(std::string_view name)
    {
        if (IsBlock(name))
        {
            CloseUpTo("p"sv, {"td", "th", "table"});
        }
        if (name == "li"sv)
        {
            CloseUpTo(name, {"ul", "ol", "td", "th", "table"});
        }
        else if (name == "td"sv || name == "th"sv)
        {
            CloseUpTo("td"sv, {"tr", "table"});
            CloseUpTo("th"sv, {"tr", "table"});
        }
        else if (name == "tr"sv)
        {
            CloseUpTo(name, {"table"});
        }
        else if (name == "dt"sv || name == "dd"sv)
        {
            CloseUpTo("dt"sv, {"dl", "td", "table"});
            CloseUpTo("dd"sv, {"dl", "td", "table"});
        }
    }

    void Close(std::string_view name)
    {
        const bool isPart = IsAny(name, {"td", "th", "tr", "tbody", "thead", "tfoot"});
        isPart ? CloseUpTo(name, {"table"}) : name == "table"sv ? CloseUpTo(name, {}) : CloseUpTo(name, {"td", "th"});
    }

    std::string_view m_rest;
    std::vector<Element*> m_open;
    std::string m_styles;
};

// --- Looks ----------------------------------------------------------------------------------------------------------

using Declarations = std::vector<std::pair<std::string, std::string_view>>; // The last one counts.

std::string_view Get(const Declarations& declarations, std::string_view name) noexcept
{
    for (auto each = declarations.rbegin(); each != declarations.rend(); ++each)
    {
        if (each->first == name)
        {
            return each->second;
        }
    }
    return {};
}

// Written like "color: red; margin: 0"
void AddDeclarations(std::string_view text, Declarations& declarations)
{
    while (!text.empty())
    {
        size_t end = 0;
        for (char quote = 0; end < text.size() && (text[end] != ';' || quote != 0); ++end)
        {
            const char letter = text[end];
            const bool isQuote = letter == '"' || letter == '\'' || letter == '(' || letter == ')';
            const char closing = letter == '(' ? ')' : letter;
            quote = !isQuote ? quote : quote == 0 && letter != ')' ? closing : quote == letter ? '\0' : quote;
        }
        const std::string_view one = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const size_t colon = one.find(':');
        if (colon != one.npos)
        {
            std::string_view value = Trim(one.substr(colon + 1));
            value = Trim(value.substr(0, value.find('!'))); // It is not important.
            declarations.emplace_back(ToLower(Trim(one.substr(0, colon))), value);
        }
    }
}

// What is written in the beginning about all elements of a kind. Only simple rules are known, such as "p.name".
class StyleSheet
{
public:
    explicit StyleSheet(std::string_view text)
    {
        constexpr size_t kMost = 2000;
        while (!text.empty() && m_rules.size() < kMost)
        {
            const size_t begin = text.find('{');
            if (begin == text.npos)
            {
                break;
            }
            std::string_view names = text.substr(0, begin);
            names.remove_prefix(names.rfind("*/"sv) == names.npos ? 0 : names.rfind("*/"sv) + 2);
            names.remove_prefix(names.rfind("-->"sv) == names.npos ? 0 : names.rfind("-->"sv) + 3);
            names = Trim(names);
            size_t end = begin + 1;
            for (int depth = 1; end < text.size() && depth > 0; ++end) // Those for other screens have others inside.
            {
                depth += text[end] == '{' ? 1 : text[end] == '}' ? -1 : 0;
            }
            if (!names.starts_with('@'))
            {
                AddRules(names, text.substr(begin + 1, end - begin - 2));
            }
            text.remove_prefix(end);
        }
        std::ranges::stable_sort(m_rules, {}, &Rule::weight);
    }

    // Everything that counts for an element, the most important at the end
    Declarations Find(const Element& element) const
    {
        Declarations declarations;
        for (const Rule& rule : m_rules)
        {
            if ((rule.name.empty() || rule.name == element.name) && (rule.id.empty() || rule.id == element["id"]) &&
                (rule.group.empty() || HasGroup(element["class"], rule.group)))
            {
                declarations.insert(declarations.end(), rule.declarations.begin(), rule.declarations.end());
            }
        }
        AddDeclarations(element["style"], declarations);
        return declarations;
    }

private:
    struct Rule
    {
        std::string name;
        std::string_view group;
        std::string_view id;
        Declarations declarations;
        int weight = 0;
    };

    static bool HasGroup(std::string_view groups, std::string_view wanted) noexcept
    {
        while (!groups.empty())
        {
            const std::string_view one = groups.substr(0, groups.find_first_of(kSpaces));
            if (one == wanted)
            {
                return true;
            }
            groups.remove_prefix(std::min(one.size() + 1, groups.size()));
        }
        return false;
    }

    void AddRules(std::string_view names, std::string_view text)
    {
        Declarations declarations;
        AddDeclarations(text, declarations);
        while (!names.empty())
        {
            const std::string_view one = Trim(names.substr(0, names.find(',')));
            names.remove_prefix(std::min(names.find(','), names.size() - 1) + 1);
            if (one.empty() || one.find_first_of(" >+~[:*\\") != one.npos)
            {
                continue;
            }
            const size_t mark = std::min(one.find_first_of(".#"), one.size());
            Rule rule{.name = ToLower(one.substr(0, mark)), .declarations = declarations};
            if (mark < one.size())
            {
                (one[mark] == '.' ? rule.group : rule.id) = one.substr(mark + 1);
            }
            rule.weight = (rule.name.empty() ? 0 : 1) + (rule.group.empty() ? 0 : 10) + (rule.id.empty() ? 0 : 100);
            m_rules.push_back(std::move(rule));
        }
    }

    std::vector<Rule> m_rules;
};

// Of a background, which can have several parts
uint32_t FindColor(std::string_view text) noexcept
{
    if (const uint32_t color = ColorFromCss(text))
    {
        return color;
    }
    while (!text.empty())
    {
        const std::string_view word = text.substr(0, text.find_first_of(kSpaces));
        if (const uint32_t color = ColorFromCss(word))
        {
            return color;
        }
        text.remove_prefix(std::min(word.size() + 1, text.size()));
    }
    return 0;
}

// In points. A share is one of the space that is there, and "em" one of the letters. Nothing if it is no length.
std::optional<float> ToLength(std::string_view text, float space, float letters) noexcept
{
    text = Trim(text);
    float number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (error != std::errc() || !std::isfinite(number))
    {
        return std::nullopt;
    }
    const std::string_view unit = text.substr(static_cast<size_t>(end - text.data()));
    const float scale = unit.starts_with("pt"sv)    ? 1
                        : unit.starts_with('%')     ? space / 100
                        : unit.starts_with("em"sv)  ? letters
                        : unit.starts_with("rem"sv) ? 12
                        : unit.starts_with("cm"sv)  ? 72 / 2.54f
                        : unit.starts_with("mm"sv)  ? 72 / 25.4f
                        : unit.starts_with("in"sv)  ? 72
                                                    : kPixel;
    return number * scale;
}

// What the elements inside take from the one around them
struct Look
{
    Letters letters = {.font = L"Segoe UI", .size = 10.5f, .color = kAutomatic};
    Side side = Side::Left;
    float left = 0;     // how far everything goes to the right
    uint32_t paper = 0; // behind it
    float lineHeight = 0;
    bool isPreformatted = false;
    int lists = 0;
};

std::wstring ToFont(std::string_view list)
{
    while (!list.empty())
    {
        std::string_view one = Trim(list.substr(0, list.find(',')));
        list.remove_prefix(std::min(list.find(','), list.size() - 1) + 1);
        while (!one.empty() && (one.front() == '"' || one.front() == '\''))
        {
            one.remove_prefix(1);
        }
        one = one.substr(0, one.find_last_not_of("\"'") + 1);
        const std::string name = ToLower(one);
        if (name == "sans-serif"sv || name == "serif"sv || name == "monospace"sv)
        {
            return name == "sans-serif"sv ? L"Arial" : name == "serif"sv ? L"Times New Roman" : L"Consolas";
        }
        // Some only mean the font of the computer.
        const bool isReal = !name.empty() && !name.starts_with('-') && name.find("system"sv) == name.npos &&
                            !name.starts_with("&quot"sv) && name != "inherit"sv && !name.starts_with("wf_"sv);
        if (isReal)
        {
            return FromHtml(one);
        }
    }
    return {};
}

void ApplyLetters(const Declarations& own, Letters& letters)
{
    const auto get = [&](std::string_view name) { return ToLower(Get(own, name)); };
    if (const std::wstring font = ToFont(Get(own, "font-family")); !font.empty())
    {
        letters.font = font;
    }
    const std::string size = get("font-size");
    constexpr std::pair<std::string_view, float> kSizes[] = {{"xx-small", 7.0f}, {"x-small", 7.5f}, {"small", 9.75f},
                                                             {"medium", 12.0f},  {"large", 13.5f},  {"x-large", 18.0f},
                                                             {"xx-large", 24.0f}};
    const auto named = std::ranges::find(kSizes, size, &std::pair<std::string_view, float>::first);
    letters.size = named != std::end(kSizes)
                       ? named->second
                       : std::clamp(ToLength(size, letters.size, letters.size).value_or(letters.size), 0.1f, 200.0f);
    const std::string weight = get("font-weight");
    constexpr float kBold = 600;
    letters.isBold = weight.empty() ? letters.isBold : weight.starts_with("bold"sv) || ToNumber(weight) >= kBold;
    const std::string style = get("font-style");
    letters.isItalic = style.empty() ? letters.isItalic : style == "italic"sv || style == "oblique"sv;
    const std::string line = get("text-decoration") + get("text-decoration-line");
    letters.isUnderlined = line.empty() ? letters.isUnderlined : line.find("underline"sv) != line.npos;
    letters.isStruck = letters.isStruck || line.find("line-through"sv) != line.npos;
    letters.isCapital = letters.isCapital || get("text-transform") == "uppercase"sv;
    const uint32_t color = ColorFromCss(Get(own, "color"));
    letters.color = color != 0 ? color : letters.color;
}

std::optional<Side> ToSide(std::string_view text)
{
    const std::string side = ToLower(Trim(text));
    return side.empty()                               ? std::nullopt
           : side == "center"sv || side == "middle"sv ? std::optional(Side::Middle)
           : side == "right"sv || side == "end"sv     ? std::optional(Side::Right)
           : side == "justify"sv                      ? std::optional(Side::Both)
           : side == "left"sv || side == "start"sv    ? std::optional(Side::Left)
                                                      : std::nullopt;
}

// Several of these can be in one, in the order top, right, bottom and left. A name with a side counts for more.
Sides<std::optional<float>> ReadSides(const Declarations& own, const std::string& name, float space, float letters)
{
    Sides<std::optional<float>> sides; // left, top, right and bottom
    std::string_view all = Get(own, name);
    std::vector<std::string_view> parts;
    while (!(all = Trim(all)).empty() && parts.size() < 4)
    {
        parts.push_back(all.substr(0, all.find_first_of(kSpaces)));
        all.remove_prefix(parts.back().size());
    }
    if (!parts.empty())
    {
        const auto at = [&](size_t index, size_t other) { return parts[index < parts.size() ? index : other]; };
        const std::string_view right = at(1, 0);
        const std::array<std::string_view, 4> texts = {parts.size() > 3 ? parts[3] : right, parts[0], right, at(2, 0)};
        std::ranges::transform(texts, sides.begin(),
                               [&](std::string_view text) { return ToLength(text, space, letters); });
    }
    constexpr std::array kNames = {"-left", "-top", "-right", "-bottom"};
    for (size_t side = 0; side < 4; ++side)
    {
        const std::optional<float> one = ToLength(Get(own, name + kNames[side]), space, letters);
        sides[side] = one ? one : sides[side];
    }
    return sides;
}

// Written like "1px solid #ccc"
Pen ToPen(std::string_view text)
{
    const std::string all = ToLower(text);
    if (all.empty() || all.find("none"sv) != all.npos || all.starts_with('0'))
    {
        return {};
    }
    Pen pen{.color = 0xff000000, .width = kPixel};
    for (std::string_view rest = all; !(rest = Trim(rest)).empty();)
    {
        const std::string_view word = rest.starts_with("rgb"sv) ? rest.substr(0, rest.find(')') + 1)
                                                                : rest.substr(0, rest.find_first_of(kSpaces));
        rest.remove_prefix(std::min(std::max<size_t>(word.size(), 1), rest.size()));
        const std::optional<float> width = ToLength(word, 0, 10);
        const uint32_t color = ColorFromCss(word);
        pen.width = width && !word.starts_with('#') ? std::clamp(*width, 0.25f, 20.0f) : pen.width;
        pen.color = color != 0 ? color : pen.color;
        pen.dashes = word == "dotted"sv ? Pen::Dashes::Dots : word == "dashed"sv ? Pen::Dashes::Dashes : pen.dashes;
    }
    return pen;
}

// --- Reading --------------------------------------------------------------------------------------------------------

// How wide something would like to be, and how narrow it can become
struct Wish
{
    float least = 0;
    float most = 0;
};

// Null if there is none.
const Element* FindFirst(const Element& element, std::string_view name) // NOLINT(misc-no-recursion)
{
    for (const Element& item : element.items)
    {
        const Element* const found = item.name == name ? &item : FindFirst(item, name);
        if (found)
        {
            return found;
        }
    }
    return nullptr;
}

class WebReader
{
public:
    WebReader(const WebPage& page, std::string_view styles) : m_page(page), m_styles(styles) {}

    std::vector<Block> Read(const Element& root)
    {
        std::vector<Block> blocks;
        ReadItems(root, {}, m_page.width, blocks, 0);
        return blocks;
    }

private:
    // --- Paragraphs -------------------------------------------------------------------------------------------------

    void EndParagraph() noexcept { m_isOpen = false; }

    // Only the largest one of several spaces between two things counts.
    void AddSpace(float space) noexcept { m_space = std::max(m_space, space); }

    Paragraph& OpenParagraph(const Look& look, std::vector<Block>& blocks)
    {
        if (!m_isOpen)
        {
            Block& block = blocks.emplace_back();
            block.paragraph = Paragraph{.end = look.letters, .side = look.side, .left = look.left};
            block.paragraph->before = blocks.size() > 1 ? m_space : 0;
            block.paragraph->lineHeight = {LineHeight::Kind::Times, std::max(look.lineHeight, 1.0f)};
            block.paper = look.paper;
            block.paragraph->end.color = InkOn(look);
            m_space = 0;
            m_isOpen = true;
            m_isAfterSpace = true;
        }
        return *blocks.back().paragraph;
    }

    static uint32_t InkOn(const Look& look) noexcept
    {
        return look.letters.color != kAutomatic ? look.letters.color : IsDark(look.paper) ? 0xffffffff : 0xff000000;
    }

    void AddText(std::string_view source, const Look& look, std::vector<Block>& blocks)
    {
        std::wstring text;
        for (const wchar_t letter : FromHtml(source))
        {
            const bool isSpace = letter == L' ' || letter == L'\t' || letter == L'\n' || letter == L'\r';
            if (look.isPreformatted)
            {
                text += letter == L'\r' ? L"" : letter == L'\t' ? L"    " : std::wstring(1, letter);
            }
            else if (!isSpace || !(m_isOpen ? m_isAfterSpace : text.empty()))
            {
                text += isSpace ? L' ' : letter;
            }
            m_isAfterSpace = isSpace;
        }
        if (text.empty())
        {
            return;
        }
        Paragraph& paragraph = OpenParagraph(look, blocks);
        Letters letters = look.letters;
        letters.color = InkOn(look);
        m_isAfterSpace = text.back() == L' ' || text.back() == L'\n';
        paragraph.pieces.push_back({.text = std::move(text), .letters = std::move(letters)});
    }

    // Everything in an element, one after the other
    void ReadItems(const Element& parent, const Look& look, float width, std::vector<Block>& blocks, int depth)
    {
        constexpr size_t kMostBlocks = 400; // More are not on a page.
        int number = static_cast<int>(ToNumber(parent["start"], 1));
        for (const Element& item : parent.items)
        {
            if (depth > kDeepest || blocks.size() > kMostBlocks)
            {
                return;
            }
            if (item.name.empty())
            {
                AddText(item.text, look, blocks);
            }
            else if (item.name == "li"sv)
            {
                ReadListItem(item, parent, number++, look, width, blocks, depth);
            }
            else
            {
                ReadElement(item, look, width, blocks, depth);
            }
        }
    }

    // How an element changes the look of what is in it
    static Look LookOf(const Element& element, const Declarations& own, const Look& around)
    {
        Look look = around;
        const std::string_view name = element.name;
        Letters& letters = look.letters;
        constexpr std::pair<std::string_view, float> kTitles[] = {{"h1", 2.0f}, {"h2", 1.5f},  {"h3", 1.17f},
                                                                  {"h4", 1.0f}, {"h5", 0.83f}, {"h6", 0.67f}};
        const auto title = std::ranges::find(kTitles, name, &std::pair<std::string_view, float>::first);
        const bool isTitle = title != std::end(kTitles);
        letters.size *= isTitle ? title->second : name == "small"sv ? 0.83f : name == "big"sv ? 1.2f : 1.0f;
        letters.isBold = letters.isBold || isTitle || IsAny(name, {"b", "strong", "th"});
        letters.isItalic = letters.isItalic || IsAny(name, {"i", "em", "cite", "address"});
        letters.isUnderlined = letters.isUnderlined || IsAny(name, {"u", "ins"});
        letters.isStruck = letters.isStruck || IsAny(name, {"s", "strike", "del"});
        look.isPreformatted = look.isPreformatted || name == "pre"sv;
        if (IsAny(name, {"pre", "code", "tt", "kbd", "samp"}))
        {
            letters.font = L"Consolas";
            letters.size *= 0.92f;
        }
        if (name == "a"sv && !element["href"].empty())
        {
            letters.color = 0xff0563c1;
            letters.isUnderlined = true;
        }
        if (name == "sub"sv || name == "sup"sv)
        {
            letters.raised = name == "sup"sv ? 0.33f : -0.14f;
            letters.smaller = 0.65f;
        }
        if (name == "font"sv)
        {
            constexpr std::array<float, 8> kSizes = {10, 7.5f, 10, 12, 13.5f, 18, 24, 36};
            const uint32_t color = ColorFromCss(element["color"]);
            letters.color = color != 0 ? color : letters.color;
            const std::wstring font = ToFont(element["face"]);
            letters.font = font.empty() ? letters.font : font;
            const std::string_view size = element["size"];
            const float number = ToNumber(size) + (size.starts_with('+') || size.starts_with('-') ? 3.0f : 0.0f);
            letters.size = size.empty() ? letters.size : kSizes[static_cast<size_t>(std::clamp(number, 1.0f, 7.0f))];
        }
        ApplyLetters(own, letters);
        const std::optional<Side> side = ToSide(Get(own, "text-align"));
        look.side = side ? *side : name == "center"sv || name == "th"sv ? Side::Middle : look.side;
        if (IsBlock(name) && name != "table"sv)
        {
            look.side = ToSide(element["align"]).value_or(look.side);
        }
        const uint32_t color = FindColor(Get(own, "background"));
        const uint32_t background = FindColor(Get(own, "background-color"));
        look.paper = background != 0 ? background : color != 0 ? color : look.paper;
        const std::string_view line = Get(own, "line-height");
        if (!line.empty())
        {
            const bool isFactor = line.find_first_not_of("0123456789. ") == line.npos;
            const float height =
                isFactor ? ToNumber(line) : ToLength(line, letters.size, letters.size).value_or(0.0f) / letters.size;
            look.lineHeight =
                std::clamp(height / 1.2f, 0.0f, 3.0f); // The letters themselves are higher than their size.
        }
        return look;
    }

    static bool IsHidden(const Element& element, const Declarations& own)
    {
        // Some of these only lead to other pages, or somebody has to press them.
        return IsAny(element.name, {"head", "meta", "link", "input", "select", "button", "object", "iframe", "map",
                                    "nav", "aside", "footer", "dialog", "template"}) ||
               ToLower(Get(own, "display")) == "none"sv || ToLower(Get(own, "visibility")) == "hidden"sv ||
               ToLower(Get(own, "mso-hide")) == "all"sv || Get(own, "max-height").starts_with('0') ||
               Get(own, "font-size").starts_with("0"sv);
    }

    void ReadElement(const Element& element, const Look& around, float width, std::vector<Block>& blocks, int depth)
    {
        const std::string_view name = element.name;
        if (name == "head"sv)
        {
            return; // The looks in it are known already.
        }
        const Declarations own = m_styles.Find(element);
        if (IsHidden(element, own))
        {
            return;
        }
        Look look = LookOf(element, own, around);
        if (name == "br"sv)
        {
            OpenParagraph(look, blocks).pieces.push_back({.text = L"\n", .letters = look.letters});
            m_isAfterSpace = true;
            return;
        }
        if (name == "img"sv)
        {
            AddPicture(element, own, look, width, blocks);
            return;
        }
        if (name == "hr"sv)
        {
            EndParagraph();
            AddLine(own, look, blocks);
            return;
        }
        if (name == "table"sv)
        {
            EndParagraph();
            ReadTable(element, own, look, width, blocks, depth);
            EndParagraph();
            return;
        }
        if (!IsBlock(name))
        {
            look.paper = around.paper; // Behind letters, it is their own.
            const uint32_t marker = FindColor(Get(own, "background-color"));
            look.letters.marker = marker != 0 && marker != around.paper ? marker : look.letters.marker;
            ReadItems(element, look, width, blocks, depth + 1);
            return;
        }

        EndParagraph();
        const float size = look.letters.size;
        Sides<std::optional<float>> margins = ReadSides(own, "margin", width, size);
        const Sides<std::optional<float>> paddings = ReadSides(own, "padding", width, size);
        const bool isQuote = name == "blockquote"sv;
        const bool isList = name == "ul"sv || name == "ol"sv;
        const bool hasSpace = name == "p"sv || isQuote || name == "pre"sv || (isList && around.lists == 0) ||
                              (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6');
        constexpr float kInside = 30;
        const float usualLeft = isQuote || isList || name == "dd"sv ? kInside : 0;
        look.lists += isList ? 1 : 0;
        const float left = margins[0].value_or(isList ? 0 : usualLeft) + paddings[0].value_or(isList ? kInside : 0);
        const float right = margins[2].value_or(isQuote ? kInside : 0) + paddings[2].value_or(0);
        look.left += std::clamp(left, 0.0f, width / 2);
        AddSpace(std::clamp(margins[1].value_or(hasSpace ? size : 0) + paddings[1].value_or(0), 0.0f, 200.0f));
        ReadItems(element, look, std::max(width - std::max(left, 0.0f) - std::max(right, 0.0f), 20.0f), blocks,
                  depth + 1);
        EndParagraph();
        AddSpace(std::clamp(margins[3].value_or(hasSpace ? size : 0) + paddings[3].value_or(0), 0.0f, 200.0f));
    }

    void ReadListItem(const Element& item, const Element& list, int number, const Look& around, float width,
                      std::vector<Block>& blocks, int depth)
    {
        const Declarations own = m_styles.Find(item);
        if (IsHidden(item, own))
        {
            return;
        }
        EndParagraph();
        const Look look = LookOf(item, own, around);
        const Declarations about = m_styles.Find(list);
        const std::string_view kind = list["type"];
        const std::string shown = ToLower(Get(own, "list-style-type")) + ToLower(Get(about, "list-style-type")) +
                                  ToLower(Get(own, "list-style")) + ToLower(Get(about, "list-style"));
        const Numbering numbering = kind == "a"sv   ? Numbering::LowerLetter
                                    : kind == "A"sv ? Numbering::UpperLetter
                                    : kind == "i"sv ? Numbering::LowerRoman
                                    : kind == "I"sv ? Numbering::UpperRoman
                                                    : Numbering::Decimal;
        if (shown.find("none"sv) == shown.npos)
        {
            constexpr float kSpace = 14;
            Paragraph& paragraph = OpenParagraph(look, blocks);
            const std::wstring sign =
                list.name == "ol"sv
                    ? WriteListNumber(static_cast<int>(ToNumber(item["value"], static_cast<float>(number))),
                                      numbering) +
                          L"."
                    : std::wstring(1, around.lists > 1 ? L'\u25e6' : L'\u2022');
            paragraph.first = -std::min(kSpace, paragraph.left);
            paragraph.tabs = {{.place = paragraph.left}};
            Letters letters = look.letters;
            letters.color = InkOn(look);
            paragraph.pieces.push_back({.text = sign + L"\t", .letters = std::move(letters)});
            // A paragraph inside goes on in the same line.
            const Element* const first = FirstBlock(item);
            if (first)
            {
                ReadItems(*first, LookOf(*first, m_styles.Find(*first), look), width, blocks, depth + 1);
                EndParagraph();
                for (const Element& other : item.items)
                {
                    if (&other != first && !other.name.empty())
                    {
                        ReadElement(other, look, width, blocks, depth + 1);
                    }
                }
                return;
            }
        }
        ReadItems(item, look, width, blocks, depth + 1);
        EndParagraph();
    }

    // The paragraph with which something begins. Null if it begins with letters.
    static const Element* FirstBlock(const Element& element) noexcept
    {
        for (const Element& item : element.items)
        {
            if (item.name.empty() && Trim(item.text).empty())
            {
                continue;
            }
            return item.name == "p"sv || item.name == "div"sv ? &item : nullptr;
        }
        return nullptr;
    }

    void AddLine(const Declarations& own, const Look& look, std::vector<Block>& blocks)
    {
        const Pen top = ToPen(Get(own, "border-top"));
        const uint32_t color = ColorFromCss(Get(own, "color"));
        AddSpace(6);
        Paragraph& paragraph = OpenParagraph(look, blocks);
        paragraph.lineHeight = {LineHeight::Kind::Exactly, 1};
        blocks.back().edges[1] =
            !top.IsNothing() ? top : Pen{.color = color != 0 ? color : 0xffc0c0c0, .width = kPixel};
        EndParagraph();
        AddSpace(6);
    }

    // --- Pictures ---------------------------------------------------------------------------------------------------

    std::shared_ptr<const Picture> FindPicture(const Element& element)
    {
        const auto [found, isNew] = m_pictures.try_emplace(element["src"]);
        if (isNew && m_page.find && !element["src"].empty())
        {
            found->second = m_page.find(element["src"]);
        }
        return found->second;
    }

    // As large as somebody wants it, but not wider than the space
    D2D1_SIZE_F MeasurePicture(const Element& element, const Declarations& own, float width)
    {
        const auto lengthOf = [&](std::string_view name) {
            const std::optional<float> length = ToLength(Get(own, name), width, 10);
            return length && *length > 0 ? length : ToLength(element[name], width, 10);
        };
        const std::shared_ptr<const Picture> picture = FindPicture(element);
        const float naturalWidth = picture ? static_cast<float>(picture->width) * kPixel : 0;
        const float naturalHeight = picture ? static_cast<float>(picture->height) * kPixel : 0;
        const float ratio = naturalWidth > 0 ? naturalHeight / naturalWidth : 0;
        const std::optional<float> wide = lengthOf("width");
        const std::optional<float> high = lengthOf("height");
        D2D1_SIZE_F size = {wide                ? *wide
                            : high && ratio > 0 ? *high / ratio
                                                : naturalWidth,
                            high                ? *high
                            : wide && ratio > 0 ? *wide * ratio
                                                : naturalHeight};
        size.height = wide && ratio > 0 && !high ? size.width * ratio : size.height;
        if (size.width > width && size.width > 0)
        {
            size = {width, size.height * width / size.width};
        }
        return size;
    }

    void AddPicture(const Element& element, const Declarations& own, const Look& look, float width,
                    std::vector<Block>& blocks)
    {
        const std::shared_ptr<const Picture> picture = FindPicture(element);
        const D2D1_SIZE_F size = MeasurePicture(element, own, width);
        constexpr float kSmallest = 12; // Some are only there to count who reads the letter, or for the space.
        if (!(size.width > 1 && size.height > 1) || (!picture && (size.width < kSmallest || size.height < kSmallest)))
        {
            return;
        }
        Paragraph& paragraph = OpenParagraph(look, blocks);
        const auto draw = [picture, size, isDark = IsDark(look.paper)](PrintedPage& page, float left, float top) {
            const Frame frame = {left, top, left + size.width, top + size.height};
            if (picture)
            {
                page.DrawPicture(picture, frame);
            }
            else
            {
                page.Fill(frame, isDark ? 0xff505050 : 0xffe4e4e4); // It is somewhere in the net.
            }
        };
        paragraph.pieces.push_back({.letters = look.letters, .draw = draw, .width = size.width, .height = size.height});
        m_isAfterSpace = false;
    }

    // --- Tables -----------------------------------------------------------------------------------------------------

    struct TableCell
    {
        const Element* element = nullptr;
        Declarations own;
        size_t column = 0;
        size_t columns = 1;
        bool isContinued = false; // from the row above
    };
    struct TableRow
    {
        const Element* element = nullptr;
        uint32_t paper = 0;
        std::vector<TableCell> cells;
    };

    std::vector<TableRow> CollectRows(const Element& table) const
    {
        std::vector<TableRow> rows;
        std::map<size_t, std::pair<size_t, size_t>> open; // cells that go on below: how many rows, and their columns
        const auto add = [&](const Element& element, const auto& self) -> void {
            constexpr size_t kMostRows = 300;
            for (const Element& item : element.items)
            {
                if (IsAny(item.name, {"tbody", "thead", "tfoot"}))
                {
                    self(item, self);
                }
                if (item.name != "tr"sv || rows.size() >= kMostRows)
                {
                    continue;
                }
                const Declarations own = m_styles.Find(item);
                if (IsHidden(item, own))
                {
                    continue;
                }
                TableRow& row = rows.emplace_back(TableRow{.element = &item, .paper = PaperOf(item, own)});
                size_t column = 0;
                const auto goOn = [&] {
                    for (auto above = open.find(column); above != open.end() && above->second.first > 0;
                         above = open.find(column))
                    {
                        row.cells.push_back({.column = column, .columns = above->second.second, .isContinued = true});
                        --above->second.first;
                        column += above->second.second;
                    }
                };
                for (const Element& cell : item.items)
                {
                    constexpr float kMostColumns = 60;
                    if (cell.name != "td"sv && cell.name != "th"sv)
                    {
                        continue;
                    }
                    goOn();
                    const auto spanOf = [&](std::string_view name) {
                        return static_cast<size_t>(std::clamp(ToNumber(cell[name], 1), 1.0f, kMostColumns));
                    };
                    if (column >= static_cast<size_t>(kMostColumns))
                    {
                        break;
                    }
                    row.cells.push_back({&cell, m_styles.Find(cell), column, spanOf("colspan")});
                    open[column] = {spanOf("rowspan") - 1, spanOf("colspan")};
                    column += spanOf("colspan");
                }
                goOn();
            }
        };
        add(table, add);
        return rows;
    }

    static uint32_t PaperOf(const Element& element, const Declarations& own) noexcept
    {
        const uint32_t color = FindColor(Get(own, "background-color"));
        const uint32_t all = color != 0 ? color : FindColor(Get(own, "background"));
        return all != 0 ? all : ColorFromCss(element["bgcolor"]);
    }

    // The attribute, or what the styles say. A share is one of the space.
    static std::string_view WidthOf(const Element& element, const Declarations& own) noexcept
    {
        const std::string_view width = Get(own, "width");
        return width.empty() || width == "auto"sv ? element["width"] : width;
    }

    Wish MeasureItems(const Element& parent, float size, int depth)
    {
        if (const auto known = m_wishes.find(&parent); known != m_wishes.end())
        {
            return known->second;
        }
        Wish wish;
        float line = 0;
        const auto endLine = [&] {
            wish.most = std::max(wish.most, line);
            line = 0;
        };
        for (const Element& item : parent.items)
        {
            constexpr float kLetter = 0.5f; // how wide most letters are, in shares of their size
            if (depth > kDeepest)
            {
                break;
            }
            if (item.name.empty())
            {
                for (std::string_view rest = item.text; !(rest = Trim(rest)).empty();)
                {
                    const std::string_view word = rest.substr(0, rest.find_first_of(kSpaces));
                    rest.remove_prefix(word.size());
                    const float width = static_cast<float>(word.starts_with('&') ? 1 : word.size()) * size * kLetter;
                    wish.least = std::max(wish.least, width);
                    line += width + size * kLetter / 2;
                }
                continue;
            }
            const Declarations own = m_styles.Find(item);
            if (IsHidden(item, own) || item.name == "br"sv)
            {
                endLine();
                continue;
            }
            constexpr float kEnough = 1000;
            const bool isPicture = item.name == "img"sv;
            const bool isTable = item.name == "table"sv;
            Letters letters{.size = size};
            ApplyLetters(own, letters);
            const Wish inside =
                isPicture ? Wish{MeasurePicture(item, own, kEnough).width, MeasurePicture(item, own, kEnough).width}
                : isTable ? MeasureTable(item, own, letters.size, depth + 1)
                          : MeasureItems(item, letters.size, depth + 1);
            const bool isAlone = isTable || IsBlock(item.name);
            isAlone ? endLine() : void();
            wish.least = std::max(wish.least, inside.least);
            line += inside.most;
            isAlone ? endLine() : void();
        }
        endLine();
        return m_wishes[&parent] = wish;
    }

    Wish MeasureTable(const Element& table, const Declarations& own, float size, int depth)
    {
        const std::string_view wanted = WidthOf(table, own);
        const std::optional<float> width = wanted.ends_with('%') ? std::nullopt : ToLength(wanted, 0, size);
        Wish wish;
        for (const TableRow& row : CollectRows(table))
        {
            Wish all;
            for (const TableCell& cell : row.cells)
            {
                const Wish one = cell.element ? MeasureCell(cell, size, depth) : Wish();
                all.least += one.least;
                all.most += one.most;
            }
            wish = {std::max(wish.least, all.least), std::max(wish.most, all.most)};
        }
        return width && *width > 0 ? Wish{std::min(wish.least, *width), *width} : wish;
    }

    Wish MeasureCell(const TableCell& cell, float size, int depth)
    {
        const std::string_view wanted = WidthOf(*cell.element, cell.own);
        const std::optional<float> width = wanted.ends_with('%') ? std::nullopt : ToLength(wanted, 0, size);
        const Wish inside = MeasureItems(*cell.element, size, depth);
        const Sides<std::optional<float>> padding = ReadSides(cell.own, "padding", 0, size);
        const float around = padding[0].value_or(1) + padding[2].value_or(1);
        return {inside.least + around, std::max(inside.most + around, width.value_or(0.0f))};
    }

    std::vector<float> FindColumns(const std::vector<TableRow>& rows, std::optional<float> width, float space,
                                   float size, int depth)
    {
        struct Column
        {
            float fixed = 0;
            float share = 0;
            Wish wish;
        };
        std::vector<Column> columns;
        for (const TableRow& row : rows)
        {
            for (const TableCell& cell : row.cells)
            {
                columns.resize(std::max(columns.size(), cell.column + cell.columns));
                if (!cell.element || cell.columns > 1)
                {
                    continue;
                }
                Column& column = columns[cell.column];
                const std::string_view wanted = WidthOf(*cell.element, cell.own);
                const float number = ToNumber(wanted);
                (wanted.ends_with('%') ? column.share : column.fixed) =
                    std::max(wanted.ends_with('%') ? column.share : column.fixed,
                             wanted.ends_with('%') ? number / 100 : ToLength(wanted, 0, size).value_or(0.0f));
                const Wish wish = MeasureCell(cell, size, depth);
                column.wish = {std::max(column.wish.least, wish.least), std::max(column.wish.most, wish.most)};
            }
        }
        // Columns that only cells over several of them have take a part of these.
        for (const TableRow& row : rows)
        {
            for (const TableCell& cell : row.cells)
            {
                if (!cell.element || cell.columns < 2)
                {
                    continue;
                }
                const Wish wish = MeasureCell(cell, size, depth);
                const auto count = static_cast<float>(cell.columns);
                for (size_t i = cell.column; i < cell.column + cell.columns; ++i)
                {
                    Column& column = columns[i];
                    column.wish = column.wish.most > 0 ? column.wish : Wish{wish.least / count, wish.most / count};
                }
            }
        }
        float wanted = 0;
        std::ranges::for_each(columns,
                              [&](const Column& column) { wanted += std::max(column.fixed, column.wish.most); });
        const float whole = std::min(width.value_or(wanted), space);
        std::vector<float> widths(columns.size());
        float left = whole;
        Wish others;
        for (size_t i = 0; i < columns.size(); ++i)
        {
            widths[i] = columns[i].fixed > 0 ? columns[i].fixed : columns[i].share * whole;
            left -= widths[i];
            others.least += widths[i] > 0 ? 0 : columns[i].wish.least;
            others.most += widths[i] > 0 ? 0 : columns[i].wish.most;
        }
        const float more = std::max(left - others.least, 0.0f);
        for (size_t i = 0; i < columns.size(); ++i)
        {
            if (widths[i] <= 0)
            {
                const Wish& wish = columns[i].wish;
                const float range = others.most - others.least;
                widths[i] = left >= others.most && others.most > 0 ? wish.most * left / others.most
                            : range > 0 ? wish.least + more * (wish.most - wish.least) / range
                                        : wish.least;
                widths[i] = std::max(widths[i], 1.0f);
            }
        }
        float sum = 0;
        std::ranges::for_each(widths, [&](float each) { sum += each; });
        const bool isWrong = sum > whole + 1 || (width && sum < whole - 1);
        std::ranges::for_each(widths, [&](float& each) { each *= isWrong && sum > 0 ? whole / sum : 1; });
        return widths;
    }

    void ReadTable(const Element& element, const Declarations& own, const Look& around, float space,
                   std::vector<Block>& blocks, int depth)
    {
        const std::vector<TableRow> rows = CollectRows(element);
        const std::string_view wanted = WidthOf(element, own);
        std::optional<float> width = ToLength(wanted, space, around.letters.size);
        width = width && *width > 1 ? width : std::nullopt;
        const float available = std::max(space - around.left, 20.0f);
        const std::vector<float> columns = FindColumns(rows, width, available, around.letters.size, depth);
        if (columns.empty())
        {
            return;
        }
        if (m_space > 0 && !blocks.empty())
        {
            // A table itself has no space above it.
            Block& block = blocks.emplace_back();
            block.paragraph = Paragraph{.lineHeight = {LineHeight::Kind::Exactly, std::max(m_space, 1.0f)}};
        }
        m_space = 0;
        const Pen line = ToNumber(element["border"]) > 0 ? Pen{.color = 0xff909090, .width = kPixel} : Pen();
        const float padding = ToLength(element["cellpadding"], 0, 10).value_or(kPixel);
        const uint32_t paper = PaperOf(element, own);
        auto table = std::make_unique<Table>();
        table->columns = columns;
        table->left = around.left;
        const std::string margin = ToLower(Get(own, "margin")) + ToLower(Get(own, "margin-left"));
        table->side =
            ToSide(element["align"]).value_or(margin.find("auto"sv) != margin.npos ? Side::Middle : around.side);
        for (const TableRow& row : rows)
        {
            Row& made = table->rows.emplace_back();
            made.height = std::clamp(ToLength(row.element->operator[]("height"), 0, 10).value_or(0.0f), 0.0f, 1000.0f);
            for (const TableCell& cell : row.cells)
            {
                float inside = 0;
                for (size_t i = cell.column; i < std::min(cell.column + cell.columns, columns.size()); ++i)
                {
                    inside += columns[i];
                }
                made.cells.push_back(cell.element
                                         ? MakeCell(cell, row, paper, line, padding, around, inside, depth)
                                         : Cell{.columns = static_cast<int>(cell.columns), .isContinued = true});
            }
        }
        blocks.push_back({.table = std::move(table)});
    }

    Cell MakeCell(const TableCell& source, const TableRow& row, uint32_t tablePaper, const Pen& line, float padding,
                  const Look& around, float width, int depth)
    {
        const Element& element = *source.element;
        Cell cell{.columns = static_cast<int>(source.columns)};
        Look look = LookOf(element, source.own, around);
        look.left = 0;
        look.side =
            element.name == "td"sv && ToSide(Get(source.own, "text-align")) == std::nullopt && element["align"].empty()
                ? ToSide(row.element->operator[]("align")).value_or(Side::Left)
                : look.side;
        look.side = ToSide(element["align"]).value_or(look.side);
        const uint32_t own = PaperOf(element, source.own);
        cell.paper = own != 0 ? own : row.paper != 0 ? row.paper : tablePaper;
        look.paper = cell.paper != 0 ? cell.paper : around.paper;
        const Sides<std::optional<float>> paddings = ReadSides(source.own, "padding", width, look.letters.size);
        constexpr std::array kSides = {"border-left", "border-top", "border-right", "border-bottom"};
        for (size_t side = 0; side < 4; ++side)
        {
            cell.margins[side] = std::clamp(paddings[side].value_or(padding), 0.0f, 200.0f);
            const std::string_view edge = Get(source.own, kSides[side]);
            const std::string_view all = Get(source.own, "border");
            cell.edges[side] = !edge.empty() ? ToPen(edge) : !all.empty() ? ToPen(all) : line;
        }
        const std::string_view down = Get(source.own, "vertical-align");
        const std::string place = ToLower(down.empty() ? element["valign"] : down);
        cell.side = place == "top"sv ? Side::Left : place == "bottom"sv ? Side::Right : Side::Middle;
        const float inside = std::max(width - cell.margins[0] - cell.margins[2], 1.0f);
        const bool wasOpen = std::exchange(m_isOpen, false);
        const float space = std::exchange(m_space, 0.0f);
        ReadItems(element, look, inside, cell.blocks, depth + 1);
        // It is already behind the whole cell.
        for (Block& block : cell.blocks)
        {
            block.paper = block.paper == look.paper ? 0 : block.paper;
        }
        m_isOpen = wasOpen;
        m_space = space;
        return cell;
    }

    const WebPage& m_page;
    const StyleSheet m_styles;
    std::map<std::string_view, std::shared_ptr<const Picture>> m_pictures; // by their address
    std::map<const Element*, Wish> m_wishes;
    float m_space = 0; // in front of the next paragraph
    bool m_isOpen = false;
    bool m_isAfterSpace = true;
};

} // namespace

std::wstring FromHtml(std::string_view text)
{
    constexpr std::pair<std::string_view, std::string_view> kNames[] = {
        {"nbsp", "#160"},    {"euro", "#8364"},   {"copy", "#169"},   {"reg", "#174"},    {"trade", "#8482"},
        {"hellip", "#8230"}, {"ndash", "#8211"},  {"mdash", "#8212"}, {"lsquo", "#8216"}, {"rsquo", "#8217"},
        {"ldquo", "#8220"},  {"rdquo", "#8221"},  {"bdquo", "#8222"}, {"sbquo", "#8218"}, {"laquo", "#171"},
        {"raquo", "#187"},   {"bull", "#8226"},   {"middot", "#183"}, {"deg", "#176"},    {"times", "#215"},
        {"agrave", "#224"},  {"egrave", "#232"},  {"eacute", "#233"}, {"igrave", "#236"}, {"ograve", "#242"},
        {"ugrave", "#249"},  {"Agrave", "#192"},  {"Egrave", "#200"}, {"Eacute", "#201"}, {"aacute", "#225"},
        {"iacute", "#237"},  {"oacute", "#243"},  {"uacute", "#250"}, {"ntilde", "#241"}, {"acirc", "#226"},
        {"ecirc", "#234"},   {"icirc", "#238"},   {"ocirc", "#244"},  {"ucirc", "#251"},  {"ccedil", "#231"},
        {"auml", "#228"},    {"euml", "#235"},    {"iuml", "#239"},   {"ouml", "#246"},   {"uuml", "#252"},
        {"Auml", "#196"},    {"Ouml", "#214"},    {"Uuml", "#220"},   {"szlig", "#223"},  {"aring", "#229"},
        {"oslash", "#248"},  {"aelig", "#230"},   {"atilde", "#227"}, {"otilde", "#245"}, {"pound", "#163"},
        {"yen", "#165"},     {"cent", "#162"},    {"sect", "#167"},   {"para", "#182"},   {"plusmn", "#177"},
        {"frac12", "#189"},  {"frac14", "#188"},  {"sup2", "#178"},   {"sup3", "#179"},   {"rarr", "#8594"},
        {"larr", "#8592"},   {"zwnj", "#8204"},   {"zwj", "#8205"},   {"shy", "#173"},    {"ensp", "#8194"},
        {"emsp", "#8195"},   {"thinsp", "#8201"}, {"iexcl", "#161"},  {"iquest", "#191"}, {"ordm", "#186"},
        {"ordf", "#170"},    {"check", "#10003"},
    };
    std::string known;
    known.reserve(text.size());
    while (!text.empty())
    {
        const size_t mark = std::min(text.find('&'), text.size());
        known += text.substr(0, mark);
        text.remove_prefix(mark);
        const size_t end = text.find_first_of("; <&", 1);
        const std::string_view name = text.empty() ? text : text.substr(1, std::min(end, text.size()) - 1);
        const auto found = std::ranges::find(kNames, name, &std::pair<std::string_view, std::string_view>::first);
        if (found != std::end(kNames))
        {
            known += "&";
            known += found->second;
            known += ";";
            text.remove_prefix(std::min(name.size() + (end < text.size() && text[end] == ';' ? 2 : 1), text.size()));
        }
        else if (!text.empty())
        {
            known += '&';
            text.remove_prefix(1);
        }
    }
    std::wstring letters = FromXml(known);
    // These only say where a word could end.
    std::erase_if(letters, [](wchar_t letter) {
        return letter == 0x200b || letter == 0x200c || letter == 0x200d || letter == 0xad || letter == 0xfeff ||
               letter == 0x34f;
    });
    return letters;
}

uint32_t ColorFromCss(std::string_view text) noexcept
{
    constexpr std::pair<std::string_view, uint32_t> kNames[] = {
        {"black", 0x000000},     {"white", 0xffffff},     {"red", 0xff0000},        {"green", 0x008000},
        {"blue", 0x0000ff},      {"yellow", 0xffff00},    {"gray", 0x808080},       {"grey", 0x808080},
        {"silver", 0xc0c0c0},    {"orange", 0xffa500},    {"navy", 0x000080},       {"purple", 0x800080},
        {"teal", 0x008080},      {"maroon", 0x800000},    {"olive", 0x808000},      {"lime", 0x00ff00},
        {"aqua", 0x00ffff},      {"cyan", 0x00ffff},      {"fuchsia", 0xff00ff},    {"magenta", 0xff00ff},
        {"pink", 0xffc0cb},      {"brown", 0xa52a2a},     {"gold", 0xffd700},       {"lightblue", 0xadd8e6},
        {"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3}, {"darkgray", 0xa9a9a9},   {"darkblue", 0x00008b},
        {"darkred", 0x8b0000},   {"darkgreen", 0x006400}, {"whitesmoke", 0xf5f5f5}, {"windowtext", 0x000000},
        {"window", 0xffffff},    {"crimson", 0xdc143c},   {"tomato", 0xff6347},     {"steelblue", 0x4682b4},
        {"dimgray", 0x696969},   {"indigo", 0x4b0082},    {"royalblue", 0x4169e1},  {"dodgerblue", 0x1e90ff},
    };
    text = Trim(text);
    if (text.starts_with("rgb"sv))
    {
        std::array<float, 4> parts = {0, 0, 0, 1};
        text.remove_prefix(std::min(text.find('('), text.size() - 1) + 1);
        for (float& part : parts)
        {
            text.remove_prefix(std::min(text.find_first_not_of(" ,/"), text.size()));
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), part);
            text.remove_prefix(static_cast<size_t>(end - text.data()));
        }
        const auto toByte = [](float part) { return static_cast<uint32_t>(std::clamp(part, 0.0f, 255.0f)); };
        return parts[3] < 0.05f ? 0 : 0xff000000 | toByte(parts[0]) << 16 | toByte(parts[1]) << 8 | toByte(parts[2]);
    }
    const bool isNumber = text.starts_with('#');
    text.remove_prefix(isNumber ? 1 : 0);
    uint32_t color = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), color, 16);
    if (error == std::errc() && end == text.data() + text.size() &&
        (text.size() == 6 || (text.size() == 3 && isNumber)))
    {
        color =
            text.size() == 6 ? color : (color >> 8 & 15) * 0x110000 | (color >> 4 & 15) * 0x1100 | (color & 15) * 0x11;
        return color | 0xff000000;
    }
    // This also is the beginning of longer ones, such as "white url(...)".
    char name[16]{};
    const size_t length = std::min(text.find_first_of(" ;"), text.size());
    for (size_t i = 0; i < length && length < std::size(name); ++i)
    {
        name[i] = static_cast<char>(tolower(static_cast<unsigned char>(text[i])));
    }
    const auto found = std::ranges::find(kNames, std::string_view(name), &std::pair<std::string_view, uint32_t>::first);
    return found != std::end(kNames) ? found->second | 0xff000000 : 0;
}

std::vector<Block> ReadWebPage(const WebPage& page)
{
    Parser parser(page.text);
    const Element root = parser.Parse();
    // Newer pages say what is in their middle. Everything around it is the same on all pages of a website.
    const Element* middle = &root;
    for (const std::string_view name : {"main"sv, "article"sv})
    {
        const Element* const found = middle == &root ? FindFirst(root, name) : nullptr;
        middle = found ? found : middle;
    }
    return WebReader(page, parser.Styles()).Read(*middle);
}

} // namespace lc
