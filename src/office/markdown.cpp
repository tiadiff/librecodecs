#include "pch.h"

#include "office/markdown.h"
#include "common/json.h"
#include "common/text.h"
#include "common/unpack.h"
#include "office/bytes.h"
#include "office/shapes.h"
#include "office/web_page.h"

#include <algorithm>
#include <charconv>

#include <shlwapi.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Lines = std::vector<std::string_view>;

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    text.remove_prefix(text.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
    return text;
}

std::string_view Trim(std::string_view text) noexcept
{
    constexpr std::string_view kSpaces = " \t\r\n";
    text.remove_prefix(std::min(text.find_first_not_of(kSpaces), text.size()));
    return text.substr(0, text.find_last_not_of(kSpaces) + 1); // 0 if there is nothing
}

bool IsLetter(char letter) noexcept
{
    return isalnum(static_cast<unsigned char>(letter)) != 0 || static_cast<unsigned char>(letter) >= 0x80;
}

// Letters that would mean something else in a text for a browser
std::string ToWeb(std::string_view text)
{
    std::string result;
    for (const char letter : text)
    {
        switch (letter)
        {
        case '<':
            result += "&lt;";
            break;
        case '>':
            result += "&gt;";
            break;
        case '&':
            result += "&amp;";
            break;
        default:
            result += letter;
        }
    }
    return result;
}

// --- Words ----------------------------------------------------------------------------------------------------------

// The signs in a line: *what is important*, `programs`, and [ways to other pages](address).
std::string FromWords(std::string_view text, int depth = 0) // NOLINT(misc-no-recursion)
{
    constexpr int kDeepest = 8;
    std::string result;
    // Between two of the same signs
    const auto takeUntil = [&](std::string_view sign) -> std::optional<std::string_view> {
        const size_t begin = sign.size();
        for (size_t end = text.find(sign, begin + 1); end != text.npos; end = text.find(sign, end + 1))
        {
            const bool isLonger = end + begin < text.size() && text[end + begin] == sign[0] && begin == 1;
            const bool isWord = sign[0] == '_' && end + begin < text.size() && IsLetter(text[end + begin]);
            if (text[end - 1] != '\\' && text[end - 1] != ' ' && !isLonger && !isWord)
            {
                const std::string_view inside = text.substr(begin, end - begin);
                text.remove_prefix(end + begin);
                return inside;
            }
            end += isLonger ? 1 : 0;
        }
        return std::nullopt;
    };
    while (!text.empty())
    {
        const char letter = text[0];
        const char next = text.size() > 1 ? text[1] : ' ';
        if (letter == '\\' && ispunct(static_cast<unsigned char>(next)) != 0)
        {
            result += ToWeb(text.substr(1, 1));
            text.remove_prefix(2);
            continue;
        }
        if (letter == '`')
        {
            const size_t count = std::min(text.find_first_not_of('`'), text.size());
            const std::string sign(text.substr(0, count));
            const size_t end = text.find(sign, count);
            if (end != text.npos)
            {
                result += "<code>" + ToWeb(Trim(text.substr(count, end - count))) + "</code>";
                text.remove_prefix(end + count);
                continue;
            }
        }
        const bool isPicture = letter == '!' && next == '[';
        if (letter == '[' || isPicture)
        {
            const size_t begin = isPicture ? 2 : 1;
            // The words can have such brackets as well.
            int open = 1;
            size_t end = begin;
            for (; end < text.size() && open > 0; ++end)
            {
                open += text[end] == '[' ? 1 : text[end] == ']' ? -1 : 0;
            }
            const bool hasAddress = open == 0 && end < text.size() && (text[end] == '(' || text[end] == '[');
            const size_t close = hasAddress ? text.find(text[end] == '(' ? ')' : ']', end) : text.npos;
            if (close != text.npos && depth < kDeepest)
            {
                const std::string_view words = text.substr(begin, end - 1 - begin);
                const std::string_view address = text.substr(end + 1, close - end - 1);
                if (isPicture)
                {
                    // Those that are somewhere else are not there, and nobody asks for them.
                    result += address.starts_with("data:"sv) || address.starts_with("attachment:"sv)
                                  ? "<img src=\"" + std::string(address) + "\">"
                                  : "";
                }
                else
                {
                    const std::string inside = FromWords(words, depth + 1);
                    result += inside.empty() ? "" : "<a href=\"x\">" + inside + "</a>";
                }
                text.remove_prefix(close + 1);
                continue;
            }
        }
        if ((letter == '*' || letter == '_' || letter == '~') && next != ' ' && depth < kDeepest)
        {
            const bool isInWord = letter == '_' && !result.empty() && IsLetter(result.back());
            const std::string twice(2, letter);
            const bool isTwice = next == letter;
            const auto inside = isInWord || (letter == '~' && !isTwice)
                                    ? std::nullopt
                                    : takeUntil(isTwice ? std::string_view(twice) : text.substr(0, 1));
            if (inside)
            {
                const char* const name = letter == '~' ? "s" : isTwice ? "b" : "i";
                result += "<" + std::string(name) + ">" + FromWords(*inside, depth + 1) + "</" + name + ">";
                continue;
            }
        }
        if (text.starts_with("<!--"sv) && text.find("-->"sv) != text.npos)
        {
            text.remove_prefix(text.find("-->"sv) + 3);
            continue;
        }
        if (letter == '<')
        {
            const size_t end = text.find('>');
            const std::string_view inside = end == text.npos ? std::string_view() : text.substr(1, end - 1);
            if (inside.starts_with("http"sv) || inside.find('@') != inside.npos)
            {
                result += "<a href=\"x\">" + ToWeb(inside) + "</a>";
                text.remove_prefix(end + 1);
                continue;
            }
            const bool isTag = !inside.empty() && (inside[0] == '/' || inside[0] == '!' ||
                                                   isalpha(static_cast<unsigned char>(inside[0])) != 0);
            if (isTag)
            {
                result += text.substr(0, end + 1);
                text.remove_prefix(end + 1);
                continue;
            }
        }
        // An "&" can belong to a sign with a name.
        const auto end =
            std::find_if(text.begin() + 1, text.end(), [](char each) { return !IsLetter(each) && each != '#'; });
        const auto name = static_cast<size_t>(end - text.begin());
        const bool isName = letter == '&' && name > 1 && name < text.size() && text[name] == ';';
        result += isName ? "&" : ToWeb(text.substr(0, 1));
        text.remove_prefix(1);
    }
    return result;
}

// --- Lines ----------------------------------------------------------------------------------------------------------

size_t SpacesBefore(std::string_view line) noexcept
{
    size_t count = 0;
    for (const char letter : line)
    {
        if (letter != ' ' && letter != '\t')
        {
            break;
        }
        count += letter == '\t' ? 4 : 1;
    }
    return count;
}

std::string_view WithoutSpaces(std::string_view line, size_t most) noexcept
{
    for (size_t count = 0; count < most && !line.empty() && (line[0] == ' ' || line[0] == '\t');)
    {
        count += line[0] == '\t' ? 4 : 1;
        line.remove_prefix(1);
    }
    return line;
}

bool IsRule(std::string_view line) noexcept
{
    line = Trim(line);
    const auto isSame = [&](char letter) { return letter == line[0] || letter == ' '; };
    return !line.empty() && (line[0] == '-' || line[0] == '*' || line[0] == '_') && std::ranges::all_of(line, isSame) &&
           std::ranges::count(line, line[0]) >= 3;
}

// Such as "- " or "12. ". 0 if there is none.
size_t LengthOfMark(std::string_view line) noexcept
{
    if (line.size() > 1 && (line[0] == '-' || line[0] == '*' || line[0] == '+') && (line[1] == ' ' || line[1] == '\t'))
    {
        return 2;
    }
    const size_t digits = std::min(line.find_first_not_of("0123456789"), line.size());
    const bool isNumber = digits > 0 && digits < 10 && digits + 1 < line.size() &&
                          (line[digits] == '.' || line[digits] == ')') && line[digits + 1] == ' ';
    return isNumber ? digits + 2 : 0;
}

size_t LevelOfTitle(std::string_view line) noexcept
{
    const size_t level = std::min(line.find_first_not_of('#'), line.size());
    return level > 0 && level <= 6 && (level == line.size() || line[level] == ' ' || line[level] == '\t') ? level : 0;
}

Lines SplitRow(std::string_view line)
{
    line = Trim(line);
    line.remove_prefix(line.starts_with('|') ? 1 : 0);
    line.remove_suffix(line.ends_with('|') ? 1 : 0);
    Lines cells;
    size_t begin = 0;
    for (size_t i = 0; i <= line.size(); ++i)
    {
        if (i == line.size() || (line[i] == '|' && (i == 0 || line[i - 1] != '\\')))
        {
            cells.push_back(Trim(line.substr(begin, i - begin)));
            begin = i + 1;
        }
    }
    return cells;
}

// The line below the titles of a table, such as | --- | :--: |
bool IsBelowTitles(std::string_view line) noexcept
{
    line = Trim(line);
    return line.find('-') != line.npos && line.find_first_not_of("|-: \t") == line.npos && line.find('|') != line.npos;
}

class MarkdownReader
{
public:
    static std::string Read(std::string_view text)
    {
        Lines lines;
        while (!text.empty())
        {
            std::string_view line = text.substr(0, text.find('\n'));
            text.remove_prefix(std::min(line.size() + 1, text.size()));
            line.remove_suffix(line.ends_with('\r') ? 1 : 0);
            lines.push_back(line);
        }
        MarkdownReader reader;
        reader.ReadBlocks(lines, 0);
        return std::move(reader.m_web);
    }

private:
    void ReadBlocks(std::span<const std::string_view> lines, int depth) // NOLINT(misc-no-recursion)
    {
        constexpr int kDeepest = 12;
        for (size_t i = 0; i < lines.size() && depth < kDeepest;)
        {
            const std::string_view line = lines[i];
            const std::string_view words = Trim(line);
            if (words.empty())
            {
                ++i;
            }
            else if (words.starts_with("```"sv) || words.starts_with("~~~"sv))
            {
                i = ReadProgram(lines, i);
            }
            else if (const size_t level = LevelOfTitle(words))
            {
                std::string_view title = Trim(words.substr(level));
                title = Trim(title.substr(0, title.find_last_not_of('#') + 1));
                AddTitle(title, level);
                ++i;
            }
            else if (IsRule(line))
            {
                m_web += "<hr>";
                ++i;
            }
            else if (words[0] == '>')
            {
                i = ReadQuote(lines, i, depth);
            }
            else if (LengthOfMark(words) > 0)
            {
                i = ReadList(lines, i, depth);
            }
            else if (SpacesBefore(line) >= 4)
            {
                m_web += "<pre>";
                for (; i < lines.size() && (SpacesBefore(lines[i]) >= 4 || Trim(lines[i]).empty()); ++i)
                {
                    m_web += ToWeb(WithoutSpaces(lines[i], 4)) + "\n";
                }
                m_web += "</pre>";
            }
            else if (words.starts_with("<!--"sv))
            {
                i = SkipRemark(lines, i);
            }
            else if (words[0] == '<' && words.size() > 1 &&
                     (isalpha(static_cast<unsigned char>(words[1])) != 0 || words[1] == '/' || words[1] == '!') &&
                     !words.starts_with("<http"sv))
            {
                for (; i < lines.size() && !Trim(lines[i]).empty(); ++i)
                {
                    m_web += std::string(lines[i]) + "\n";
                }
            }
            else if (words.find('|') != words.npos && i + 1 < lines.size() && IsBelowTitles(lines[i + 1]))
            {
                i = ReadTable(lines, i);
            }
            else
            {
                i = ReadParagraph(lines, i);
            }
        }
    }

    // Such as a licence, which nobody sees. Its lines can be empty, and only its end is the end of it.
    size_t SkipRemark(std::span<const std::string_view> lines, size_t i)
    {
        constexpr std::string_view kEnd = "-->";
        size_t end = lines[i].find(kEnd, lines[i].find("<!--"sv) + 4);
        while (end == std::string_view::npos && ++i < lines.size())
        {
            end = lines[i].find(kEnd);
        }
        const std::string_view rest = i < lines.size() ? Trim(lines[i].substr(end + kEnd.size())) : std::string_view();
        m_web += rest.empty() ? "" : std::string(rest) + "\n";
        return i + 1;
    }

    void AddTitle(std::string_view title, size_t level)
    {
        const std::string name = "h" + std::to_string(level);
        m_web += "<" + name + ">" + FromWords(title) + "</" + name + ">";
    }

    size_t ReadProgram(std::span<const std::string_view> lines, size_t i)
    {
        const std::string_view fence = Trim(lines[i]).substr(0, 3);
        const size_t before = SpacesBefore(lines[i]);
        m_web += "<pre>";
        for (++i; i < lines.size() && !Trim(lines[i]).starts_with(fence); ++i)
        {
            m_web += ToWeb(WithoutSpaces(lines[i], before)) + "\n";
        }
        m_web += "</pre>";
        return i + 1;
    }

    size_t ReadQuote(std::span<const std::string_view> lines, size_t i, int depth) // NOLINT(misc-no-recursion)
    {
        Lines inside;
        for (; i < lines.size() && !Trim(lines[i]).empty(); ++i)
        {
            std::string_view line = lines[i];
            const std::string_view words = Trim(line);
            line = words[0] == '>' ? words.substr(words.starts_with("> "sv) ? 2 : 1) : line;
            inside.push_back(line);
        }
        m_web += "<blockquote>";
        // GitHub has signs for remarks, such as [!NOTE].
        const std::string_view first = Trim(inside.front());
        if (first.starts_with("[!"sv) && first.ends_with(']') && first.size() > 4)
        {
            std::string kind(first.substr(2, first.size() - 3));
            std::ranges::transform(kind.begin() + 1, kind.end(), kind.begin() + 1,
                                   [](unsigned char letter) { return static_cast<char>(tolower(letter)); });
            m_web += "<p><b>" + ToWeb(kind) + "</b></p>";
            inside.erase(inside.begin());
        }
        ReadBlocks(inside, depth + 1);
        m_web += "</blockquote>";
        return i;
    }

    size_t ReadList(std::span<const std::string_view> lines, size_t i, int depth) // NOLINT(misc-no-recursion)
    {
        const size_t before = SpacesBefore(lines[i]);
        const std::string_view first = Trim(lines[i]);
        const bool isNumbered = isdigit(static_cast<unsigned char>(first[0])) != 0;
        m_web += isNumbered ? "<ol>" : "<ul>";
        while (i < lines.size())
        {
            const std::string_view words = Trim(lines[i]);
            const size_t mark = LengthOfMark(words);
            const bool isSame = mark > 0 && (isdigit(static_cast<unsigned char>(words[0])) != 0) == isNumbered;
            if (!isSame || SpacesBefore(lines[i]) > before + 3 || IsRule(lines[i]))
            {
                break;
            }
            // Everything that stands farther inside belongs to it.
            const size_t inside = SpacesBefore(lines[i]) + mark;
            std::string_view text = Trim(words.substr(mark));
            std::string box;
            if (text.starts_with("[ ] "sv) || text.starts_with("[x] "sv) || text.starts_with("[X] "sv))
            {
                box = text[1] == ' ' ? "&#9744; " : "&#9745; ";
                text.remove_prefix(4);
            }
            Lines own = {text};
            for (++i; i < lines.size(); ++i)
            {
                const std::string_view next = Trim(lines[i]);
                const bool isBelow = SpacesBefore(lines[i]) >= std::min<size_t>(inside, before + 2);
                const bool isAfterSpace = Trim(lines[i - 1]).empty();
                if (!next.empty() && !isBelow && (isAfterSpace || LengthOfMark(next) > 0 || LevelOfTitle(next) > 0))
                {
                    break;
                }
                own.push_back(WithoutSpaces(lines[i], inside));
            }
            m_web += "<li>" + box;
            const size_t begin = m_web.size();
            ReadBlocks(own, depth + 1);
            // A paragraph that is alone in it does not need any space.
            constexpr std::string_view kBegin = "<p>";
            if (m_web.compare(begin, kBegin.size(), kBegin) == 0)
            {
                m_web.erase(begin, kBegin.size());
                const size_t end = m_web.find("</p>", begin);
                m_web.erase(std::min(end, m_web.size()), 4);
            }
            m_web += "</li>";
        }
        m_web += isNumbered ? "</ol>" : "</ul>";
        return i;
    }

    size_t ReadTable(std::span<const std::string_view> lines, size_t i)
    {
        const Lines sides = SplitRow(lines[i + 1]);
        m_web += "<table border=1 cellspacing=0 cellpadding=5>";
        for (size_t row = i; i < lines.size() && lines[i].find('|') != std::string_view::npos; ++i)
        {
            if (i == row + 1)
            {
                continue;
            }
            m_web += "<tr>";
            const Lines cells = SplitRow(lines[i]);
            for (size_t column = 0; column < std::min(cells.size(), sides.size()); ++column)
            {
                const std::string_view side = sides[column];
                const bool isRight = side.ends_with(':');
                const char* const align = isRight && side.starts_with(':') ? "center" : isRight ? "right" : "left";
                const std::string name = i == row ? "th" : "td";
                m_web += "<" + name + " align=" + align + ">" + FromWords(cells[column]) + "</" + name + ">";
            }
            m_web += "</tr>";
        }
        m_web += "</table>";
        return i;
    }

    size_t ReadParagraph(std::span<const std::string_view> lines, size_t i)
    {
        std::string words;
        for (; i < lines.size(); ++i)
        {
            const std::string_view line = Trim(lines[i]);
            const bool isUnder = !words.empty() && !line.empty() &&
                                 (line.find_first_not_of('=') == line.npos || line.find_first_not_of('-') == line.npos);
            if (isUnder)
            {
                AddTitle(words, line[0] == '=' ? 1 : 2);
                return i + 1;
            }
            const bool isOther = line.empty() || line.starts_with("```"sv) || line[0] == '>' ||
                                 LevelOfTitle(line) > 0 || (!words.empty() && (IsRule(line) || LengthOfMark(line) > 0));
            if (isOther)
            {
                break;
            }
            words += words.empty() ? "" : " ";
            words += line;
            words += lines[i].ends_with("  "sv) || line.ends_with('\\') ? "<br>" : "";
        }
        const std::string web = FromWords(words);
        // Only pictures from the web can be in it, such as signs that tell how a program is.
        const bool isEmpty = web.find_first_not_of(" ") == web.npos;
        m_web += isEmpty ? "" : "<p>" + web + "</p>";
        return i;
    }

    std::string m_web;
};

// --- Pages ----------------------------------------------------------------------------------------------------------

constexpr const char* kLooks =
    "<style>body{font-family:'Segoe UI';font-size:10.5pt;color:#1f2328}a{color:#0969da;text-decoration:none}"
    "code{background:#eceef1}pre{background:#f3f4f6;padding:7pt;font-size:9pt}blockquote{color:#59636e}"
    "h1{font-size:20pt}h2{font-size:15.5pt}h3{font-size:12.5pt}h4{font-size:11pt}"
    "pre.out{background:#ffffff}pre.error{background:#fdeded}</style>";

using FindPicture = std::function<std::shared_ptr<const Picture>(std::string_view address)>;

// Those that are somewhere else would only leave a grey area behind.
std::string WithoutFarPictures(std::string web)
{
    for (size_t begin = web.find("<img"sv); begin != web.npos; begin = web.find("<img"sv, begin))
    {
        const size_t end = std::min(web.find('>', begin), web.size() - 1);
        const std::string_view tag = std::string_view(web).substr(begin, end - begin);
        const bool isHere = tag.find("data:"sv) != tag.npos || tag.find("own:"sv) != tag.npos;
        if (isHere)
        {
            begin = end;
        }
        else
        {
            web.erase(begin, end + 1 - begin);
        }
    }
    return web;
}

std::unique_ptr<PictureReader> DrawPage(const std::string& web, const FindPicture& find)
{
    constexpr Frame kPaper = {0, 0, 595.3f, 841.9f}; // A4
    constexpr float kMargin = 44;
    const std::string text = kLooks + WithoutFarPictures(web);
    const std::vector<Block> blocks = ReadWebPage({.text = text, .width = kPaper.right - 2 * kMargin, .find = find});
    Require(!blocks.empty());
    auto page = std::make_unique<PrintedPage>(kPaper.right, kPaper.bottom);
    Typesetter typesetter;
    Flow flow(typesetter, kPaper, {kMargin, kMargin, kPaper.right - kMargin, kPaper.bottom - kMargin}, kMargin,
              kPaper.bottom - kMargin);
    flow.Put(blocks);
    flow.Draw(*page, 0, 0);
    return page;
}

// Some programs write the title and other things into the first lines, between two rows of minus signs.
std::string_view WithoutHead(std::string_view text, std::string& title)
{
    if (!text.starts_with("---"sv))
    {
        return text;
    }
    const size_t first = text.find('\n');
    const size_t end = first == text.npos ? first : text.find("\n---"sv, first);
    if (end == text.npos)
    {
        return text;
    }
    const std::string_view head = text.substr(first, end - first);
    const size_t place = head.find("\ntitle:"sv);
    if (place != head.npos)
    {
        std::string_view name = head.substr(place + 7);
        name = Trim(name.substr(0, name.find('\n')));
        name = name.size() > 1 && (name[0] == '"' || name[0] == '\'') ? name.substr(1, name.size() - 2) : name;
        title = name;
    }
    const size_t behind = text.find('\n', end + 1);
    return behind == text.npos ? std::string_view() : text.substr(behind + 1);
}

// Everything in a list, or only one text
std::string JoinTexts(const Json& value)
{
    if (value.Items().empty())
    {
        return FromJson(value.Text());
    }
    std::string text;
    std::ranges::for_each(value.Items(), [&](const Json& line) { text += FromJson(line.Text()); });
    return text;
}

// Programs for a console change the colour of their letters with signs that nobody else understands.
std::string WithoutColors(const std::string& text)
{
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '\x1b' && i + 1 < text.size() && text[i + 1] == '[')
        {
            i = std::min(text.find('m', i), text.size() - 1);
            continue;
        }
        plain += text[i];
    }
    return plain;
}

class NotebookReader
{
public:
    std::string Read(const Json& root)
    {
        const Json& older = root["worksheets"][size_t{0}]["cells"];
        for (const Json& cell : root["cells"].IsNothing() ? older.Items() : root["cells"].Items())
        {
            constexpr size_t kEnough = 60'000; // letters, which are more than a page
            if (m_web.size() > kEnough)
            {
                break;
            }
            const std::string_view kind = cell["cell_type"].Text();
            const std::string text = JoinTexts(cell["source"].IsNothing() ? cell["input"] : cell["source"]);
            if (kind == "markdown"sv)
            {
                m_web += FromMarkdown(text);
            }
            else if (kind == "heading"sv)
            {
                m_web += FromMarkdown("# " + text);
            }
            else if (!Trim(text).empty())
            {
                m_web += "<pre>" + ToWeb(Shorten(text)) + "</pre>";
            }
            for (const Json& output : cell["outputs"].Items())
            {
                AddOutput(output);
            }
        }
        return std::move(m_web);
    }

    std::shared_ptr<const Picture> Find(std::string_view address) const
    {
        constexpr std::string_view kOwn = "own:";
        if (!address.starts_with(kOwn))
        {
            return address.starts_with("data:"sv) ? LoadInside(address) : nullptr;
        }
        size_t index = 0;
        std::from_chars(address.data() + kOwn.size(), address.data() + address.size(), index);
        constexpr int kEnough = 1600;
        return index < m_pictures.size() ? LoadPicture(FromBase64(m_pictures[index]), kEnough) : nullptr;
    }

private:
    // Of a long program, the beginning is enough.
    static std::string Shorten(const std::string& text)
    {
        constexpr size_t kMost = 4000;
        return text.substr(0, kMost);
    }

    void AddOutput(const Json& output)
    {
        const Json& data = output["data"].IsNothing() ? output : output["data"];
        for (const std::string_view kind : {"image/png"sv, "image/jpeg"sv, "png"sv, "jpeg"sv})
        {
            if (!data[kind].IsNothing())
            {
                m_web += "<p><img src=\"own:" + std::to_string(m_pictures.size()) + "\"></p>";
                m_pictures.push_back(JoinTexts(data[kind]));
                return;
            }
        }
        if (!data["text/html"].IsNothing())
        {
            m_web += "<div>" + JoinTexts(data["text/html"]) + "</div>";
            return;
        }
        const bool isError = output["output_type"].Text() == "error"sv;
        const std::string plain = isError ? FromJson(output["ename"].Text()) + ": " + FromJson(output["evalue"].Text())
                                  : !data["text"].IsNothing() ? JoinTexts(data["text"])
                                                              : JoinTexts(data["text/plain"]);
        if (!Trim(plain).empty())
        {
            const std::string letters = ToWeb(Shorten(WithoutColors(plain)));
            m_web += (isError ? "<pre class=error>" : "<pre class=out>") + letters + "</pre>";
        }
    }

    std::string m_web;
    std::vector<std::string> m_pictures;
};

} // namespace

std::string FromMarkdown(std::string_view text)
{
    return MarkdownReader::Read(text);
}

bool IsMarkdown(std::span<const uint8_t> beginning, const wchar_t* name) noexcept
{
    const wchar_t* const ending = name ? PathFindExtensionW(name) : L"";
    const bool isNamed = std::ranges::any_of(std::array{L".md", L".markdown", L".mdown", L".mkd"},
                                             [&](const wchar_t* each) { return _wcsicmp(ending, each) == 0; });
    return isNamed && std::ranges::find(beginning, uint8_t{0}) == beginning.end();
}

std::unique_ptr<PictureReader> OpenMarkdown(const std::vector<uint8_t>& file)
{
    constexpr size_t kMost = 60'000; // More does not fit on a page.
    std::string title;
    const std::string_view text = WithoutHead(ToText(file).substr(0, kMost), title);
    const std::string head = title.empty() ? "" : "<h1>" + ToWeb(title) + "</h1>";
    return DrawPage(head + FromMarkdown(text), [](std::string_view address) { return LoadInside(address); });
}

bool IsNotebook(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text = Trim(ToText(beginning));
    return text.starts_with('{') &&
           (text.find("\"cells\""sv) != text.npos || text.find("\"nbformat\""sv) != text.npos) &&
           (text.find("\"cell_type\""sv) != text.npos || text.find("\"nbformat"sv) != text.npos ||
            text.find("\"metadata\""sv) != text.npos);
}

std::unique_ptr<PictureReader> OpenNotebook(const std::vector<uint8_t>& file)
{
    const Json root = Json::Parse(ToText(file));
    NotebookReader reader;
    const std::string web = reader.Read(root);
    return DrawPage(web, [&](std::string_view address) { return reader.Find(address); });
}

} // namespace lc
