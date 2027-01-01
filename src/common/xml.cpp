#include "pch.h"

#include "common/xml.h"
#include "common/text.h"

#include <algorithm>
#include <charconv>

namespace lc
{

using namespace std::string_view_literals;

static constexpr std::string_view kSpaces = " \t\r\n";

static std::string_view WithoutPrefix(std::string_view name) noexcept
{
    return name.substr(name.find(':') + 1); // 0 if there is none
}

class Xml::Parser
{
public:
    Parser(std::string_view text, size_t most) noexcept : m_rest(text), m_most(most) {}

    Xml Read()
    {
        TakeText();
        THROW_HR_IF(E_INVALIDARG, m_rest.empty() || m_rest.starts_with("</"sv));
        return TakeElement(0);
    }

private:
    void Skip(size_t length) noexcept { m_rest.remove_prefix(std::min(length, m_rest.size())); }
    void SkipSpaces() noexcept { Skip(m_rest.find_first_not_of(kSpaces)); }
    std::string_view TakeUntil(std::string_view end) noexcept
    {
        const std::string_view text = m_rest.substr(0, m_rest.find(end));
        Skip(text.size() + end.size());
        return text;
    }

    // Everything before the next element or the end of this one, of which the first piece counts
    std::string_view TakeText() noexcept
    {
        std::string_view first;
        const auto keep = [&](std::string_view text) {
            const size_t begin = std::min(text.find_first_not_of(kSpaces), text.size());
            text.remove_prefix(begin);
            first = first.empty() ? text.substr(0, text.find_last_not_of(kSpaces) + 1) : first;
        };
        while (true)
        {
            const size_t length = std::min(m_rest.find('<'), m_rest.size());
            keep(m_rest.substr(0, length));
            Skip(length);
            if (m_rest.starts_with("<!--"sv))
            {
                TakeUntil("-->"sv);
            }
            else if (m_rest.starts_with("<![CDATA["sv))
            {
                Skip(9);
                keep(TakeUntil("]]>"sv));
            }
            else if (m_rest.starts_with("<?"sv))
            {
                TakeUntil("?>"sv);
            }
            else if (m_rest.starts_with("<!"sv))
            {
                const std::string_view tag = m_rest.substr(0, m_rest.find('>'));
                TakeUntil(tag.find('[') != tag.npos ? "]>"sv : ">"sv);
            }
            else
            {
                return first;
            }
        }
    }

    // The next letter is the one with which it begins.
    Xml TakeElement(int depth)
    {
        constexpr int kDeepest = 200;
        THROW_HR_IF(E_INVALIDARG, depth > kDeepest);
        --m_most;
        Skip(1);
        Xml element;
        const std::string_view name = m_rest.substr(0, m_rest.find_first_of(" \t\r\n/>"));
        Skip(name.size());
        element.m_name = WithoutPrefix(name);
        THROW_HR_IF(E_INVALIDARG, element.m_name.empty());
        for (SkipSpaces(); !m_rest.empty() && m_rest[0] != '>' && m_rest[0] != '/'; SkipSpaces())
        {
            const std::string_view key = m_rest.substr(0, m_rest.find_first_of("= \t\r\n/>"));
            Skip(std::max<size_t>(key.size(), 1));
            SkipSpaces();
            if (!m_rest.starts_with('='))
            {
                continue;
            }
            Skip(1);
            SkipSpaces();
            const char quote = m_rest.empty() ? 0 : m_rest[0];
            if (quote == '"' || quote == '\'')
            {
                Skip(1);
                element.m_attributes.push_back({WithoutPrefix(key), TakeUntil({&quote, 1})});
            }
        }
        const bool isEmpty = m_rest.starts_with('/');
        TakeUntil(">"sv);
        if (isEmpty)
        {
            return element;
        }
        element.m_wholeText = m_rest.substr(0, m_rest.find('<'));
        element.m_text = TakeText();
        while (!m_rest.empty() && !m_rest.starts_with("</"sv))
        {
            element.m_items.push_back(TakeElement(depth + 1));
            element.m_items.back().m_textBehind = m_rest.substr(0, m_rest.find('<'));
            TakeText();
            m_rest = m_most > 0 ? m_rest : std::string_view();
        }
        TakeUntil(">"sv);
        return element;
    }

    std::string_view m_rest;
    size_t m_most;
};

Xml Xml::Parse(std::string_view text, size_t most)
{
    return Parser(text, std::max<size_t>(most, 1)).Read();
}

std::string_view Xml::operator[](std::string_view attribute) const noexcept
{
    const auto found = std::ranges::find(m_attributes, attribute, &Attribute::name);
    return found != m_attributes.end() ? found->value : std::string_view();
}

const Xml& Xml::Find(std::string_view name) const noexcept
{
    static const Xml nothing;
    const auto found = std::ranges::find(m_items, name, &Xml::Name);
    return found != m_items.end() ? *found : nothing;
}

std::wstring FromXml(std::string_view text)
{
    std::string plain;
    plain.reserve(text.size());
    while (!text.empty())
    {
        const size_t mark = std::min(text.find('&'), text.size());
        plain += text.substr(0, mark);
        text.remove_prefix(mark);
        const size_t end = text.find_first_not_of("#0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ", 1);
        if (text.empty() || end == text.npos || text[end] != ';')
        {
            plain += text.substr(0, 1); // Nobody has described it.
            text.remove_prefix(std::min<size_t>(text.size(), 1));
            continue;
        }
        const std::string_view name = text.substr(1, end - 1);
        text.remove_prefix(end + 1);
        if (name.starts_with('#'))
        {
            const bool isHexadecimal = name.starts_with("#x"sv) || name.starts_with("#X"sv);
            const std::string_view digits = name.substr(isHexadecimal ? 2 : 1);
            uint32_t letter = 0;
            std::from_chars(digits.data(), digits.data() + digits.size(), letter, isHexadecimal ? 16 : 10);
            const bool isLong = letter >= 0x10000 && letter < 0x110000;
            const wchar_t halves[] = {static_cast<wchar_t>(0xd800 + ((letter - 0x10000) >> 10)),
                                      static_cast<wchar_t>(0xdc00 + (letter & 0x3ff))};
            const auto single = static_cast<wchar_t>(letter);
            plain += isLong ? ToUtf8({halves, 2}) : letter > 0 && letter < 0x10000 ? ToUtf8({&single, 1}) : "";
            continue;
        }
        plain += name == "amp"sv    ? "&"
                 : name == "lt"sv   ? "<"
                 : name == "gt"sv   ? ">"
                 : name == "quot"sv ? "\""
                 : name == "apos"sv ? "'"
                                    : " ";
    }
    return ToWide(plain.c_str());
}

std::string_view NameOfRoot(std::string_view beginning) noexcept
{
    for (size_t place = beginning.find('<'); place != beginning.npos; place = beginning.find('<', place + 1))
    {
        const std::string_view rest = beginning.substr(place + 1);
        if (rest.starts_with("!--"sv))
        {
            place = beginning.find("-->"sv, place);
            if (place == beginning.npos)
            {
                break;
            }
        }
        else if (!rest.starts_with('?') && !rest.starts_with('!'))
        {
            const size_t end = rest.find_first_of(" \t\r\n/>");
            const std::string_view name = rest.substr(0, end);
            return end == rest.npos ? std::string_view() : name.substr(name.find(':') + 1); // 0 if there is none
        }
    }
    return {};
}

bool HasOnlyRemarks(std::string_view beginning) noexcept
{
    constexpr std::string_view kEnd = "-->";
    const auto skipSpaces = [&] {
        beginning.remove_prefix(std::min(beginning.find_first_not_of(" \t\r\n"), beginning.size()));
    };
    beginning.remove_prefix(beginning.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
    skipSpaces();
    const bool isRemark = beginning.starts_with('<');
    while (beginning.starts_with("<!--"sv))
    {
        const size_t end = beginning.find(kEnd);
        beginning.remove_prefix(end != beginning.npos ? end + kEnd.size() : beginning.size());
        skipSpaces();
    }
    // An ordinary text can also begin with a remark.
    return isRemark && (beginning.empty() || beginning.starts_with('<')) && NameOfRoot(beginning).empty();
}

} // namespace lc
