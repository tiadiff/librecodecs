#include "pch.h"

#include "common/xml.h"

#include <algorithm>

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
    explicit Parser(std::string_view text) noexcept : m_rest(text) {}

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
        element.m_text = TakeText();
        while (!m_rest.empty() && !m_rest.starts_with("</"sv))
        {
            element.m_items.push_back(TakeElement(depth + 1));
            TakeText();
        }
        TakeUntil(">"sv);
        return element;
    }

    std::string_view m_rest;
};

Xml Xml::Parse(std::string_view text)
{
    return Parser(text).Read();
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

} // namespace lc
