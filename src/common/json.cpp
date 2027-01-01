#include "pch.h"

#include "common/json.h"
#include "common/text.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace lc
{

class Json::Parser
{
public:
    explicit Parser(std::string_view text) noexcept : m_rest(text) {}

    Json Read(int depth)
    {
        constexpr int kDeepest = 100;
        constexpr int kMostValues = 4'000'000;
        Require(depth < kDeepest && ++m_values < kMostValues);
        SkipSpace();
        Require(!m_rest.empty());
        const char* const begin = m_rest.data();
        const char first = m_rest.front();
        Json value;
        if (first == '"')
        {
            value.m_text = ReadText();
            // An empty text also is something.
            value.m_text = value.m_text.empty() ? std::string_view(begin, 2) : value.m_text;
            return value;
        }
        if (first == '{' || first == '[')
        {
            ReadItems(value, first == '{', depth);
        }
        else
        {
            m_rest.remove_prefix(std::min(m_rest.find_first_of(",]} \t\r\n"), m_rest.size()));
        }
        value.m_text = {begin, static_cast<size_t>(m_rest.data() - begin)};
        Require(!value.m_text.empty());
        value.m_text = value.m_text == "null" ? std::string_view() : value.m_text;
        return value;
    }

private:
    static void Require(bool isRight) { THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), !isRight); }

    void SkipSpace() noexcept { m_rest.remove_prefix(std::min(m_rest.find_first_not_of(" \t\r\n"), m_rest.size())); }

    bool Take(char character) noexcept
    {
        SkipSpace();
        const bool isNext = m_rest.starts_with(character);
        m_rest.remove_prefix(isNext ? 1 : 0);
        return isNext;
    }

    std::string_view ReadText()
    {
        Require(Take('"'));
        size_t end = m_rest.find_first_of("\\\"");
        while (end < m_rest.size() && m_rest[end] == '\\')
        {
            end = m_rest.find_first_of("\\\"", end + 2); // A quote behind it belongs to the text.
        }
        Require(end < m_rest.size());
        const std::string_view text = m_rest.substr(0, end);
        m_rest.remove_prefix(end + 1);
        return text;
    }

    void ReadItems(Json& value, bool isObject, int depth)
    {
        const char end = isObject ? '}' : ']';
        m_rest.remove_prefix(1);
        for (bool isDone = Take(end); !isDone;)
        {
            const std::string_view name = isObject ? ReadText() : std::string_view();
            Require(!isObject || Take(':'));
            value.m_items.push_back(Read(depth + 1));
            value.m_items.back().m_name = name;
            isDone = !Take(',');
            Require(!isDone || Take(end));
        }
    }

    std::string_view m_rest;
    int m_values = 0;
};

Json Json::Parse(std::string_view text)
{
    return Parser(text).Read(0);
}

const Json& Json::operator[](std::string_view name) const noexcept
{
    static const Json kNothing;
    const auto found = std::ranges::find(m_items, name, &Json::m_name);
    return found != m_items.end() ? *found : kNothing;
}

const Json& Json::operator[](size_t index) const noexcept
{
    static const Json kNothing;
    return index < m_items.size() ? m_items[index] : kNothing;
}

double Json::Number(double usual) const noexcept
{
    double number = 0;
    const auto [end, error] = std::from_chars(m_text.data(), m_text.data() + m_text.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : usual;
}

size_t Json::Index(size_t usual) const noexcept
{
    size_t index = 0;
    const auto [end, error] = std::from_chars(m_text.data(), m_text.data() + m_text.size(), index);
    return error == std::errc() ? index : usual;
}

std::string FromJson(std::string_view text)
{
    if (text == "\"\"") // That is how an empty one is kept.
    {
        return {};
    }
    std::wstring letters; // written with numbers, of which some need two
    std::string plain;
    const auto finish = [&] {
        plain += ToUtf8(letters);
        letters.clear();
    };
    while (!text.empty())
    {
        const size_t sign = std::min(text.find('\\'), text.size());
        if (sign > 0)
        {
            finish();
            plain += text.substr(0, sign);
        }
        const char kind = sign + 1 < text.size() ? text[sign + 1] : '\0';
        text.remove_prefix(std::min(sign + 2, text.size()));
        if (kind == 'u')
        {
            uint32_t letter = 0;
            std::from_chars(text.data(), text.data() + std::min<size_t>(text.size(), 4), letter, 16);
            letters += static_cast<wchar_t>(letter);
            text.remove_prefix(std::min<size_t>(text.size(), 4));
        }
        else if (kind != '\0')
        {
            finish();
            constexpr std::string_view kSigns = "nrtbf";
            constexpr std::string_view kMeant = "\n\r\t\b\f";
            const size_t known = kSigns.find(kind);
            plain += known != kSigns.npos ? kMeant[known] : kind;
        }
    }
    finish();
    return plain;
}

} // namespace lc
