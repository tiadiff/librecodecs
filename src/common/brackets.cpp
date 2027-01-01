#include "pch.h"

#include "common/brackets.h"
#include "common/text.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace lc
{

class Brackets::Parser
{
public:
    explicit Parser(std::string_view text) noexcept : m_rest(text) {}

    Brackets Parse()
    {
        SkipSpaces();
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), !m_rest.starts_with('('));
        return ReadBrackets(0);
    }

private:
    void SkipSpaces() noexcept { m_rest.remove_prefix(std::min(m_rest.find_first_not_of(" \t\r\n"), m_rest.size())); }

    // Everything until the bracket that belongs to this one
    Brackets ReadBrackets(int depth) // NOLINT(misc-no-recursion)
    {
        constexpr int kDeepest = 60;
        Brackets result;
        m_rest.remove_prefix(1);
        while (true)
        {
            SkipSpaces();
            if (m_rest.empty() || m_rest[0] == ')')
            {
                m_rest.remove_prefix(m_rest.empty() ? 0 : 1);
                return result;
            }
            if (m_rest[0] != '(')
            {
                result.m_words.push_back(ReadWord());
                continue;
            }
            if (depth < kDeepest)
            {
                result.m_items.push_back(ReadBrackets(depth + 1));
            }
            else
            {
                SkipBrackets();
            }
        }
    }

    void SkipBrackets() noexcept
    {
        int open = 0;
        do
        {
            const char next = m_rest[0];
            open += next == '(' ? 1 : next == ')' ? -1 : 0;
            if (next == '(' || next == ')')
            {
                m_rest.remove_prefix(1);
            }
            else
            {
                ReadWord();
            }
            SkipSpaces();
        } while (open > 0 && !m_rest.empty());
    }

    std::string_view ReadWord() noexcept
    {
        const char first = m_rest[0];
        if (first != '"' && first != '|')
        {
            const std::string_view word = m_rest.substr(0, m_rest.find_first_of(" \t\r\n()"));
            m_rest.remove_prefix(word.size());
            return word;
        }
        // Files in it stand between two lines.
        size_t end = 1;
        while (end < m_rest.size() && m_rest[end] != first)
        {
            end += m_rest[end] == '\\' && first == '"' ? 2 : 1;
        }
        end = std::min(end, m_rest.size());
        const std::string_view word = m_rest.substr(1, end - 1);
        m_rest.remove_prefix(std::min(end + 1, m_rest.size()));
        return word;
    }

    std::string_view m_rest;
};

Brackets Brackets::Parse(std::string_view text)
{
    return Parser(text).Parse();
}

std::string_view Brackets::operator[](size_t index) const noexcept
{
    return index + 1 < m_words.size() ? m_words[index + 1] : std::string_view();
}

double Brackets::Number(size_t index, double usual) const noexcept
{
    const std::string_view word = (*this)[index];
    double number = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : usual;
}

bool Brackets::Has(std::string_view word) const noexcept
{
    return !m_words.empty() && std::find(m_words.begin() + 1, m_words.end(), word) != m_words.end();
}

const Brackets& Brackets::Find(std::string_view name) const noexcept
{
    static const Brackets kNothing;
    const auto found = std::ranges::find(m_items, name, &Brackets::Name);
    return found != m_items.end() ? *found : kNothing;
}

std::wstring FromQuotes(std::string_view word)
{
    std::string plain;
    for (size_t i = 0; i < word.size(); ++i)
    {
        const bool isSign = word[i] == '\\' && i + 1 < word.size();
        i += isSign ? 1 : 0;
        plain += isSign && word[i] == 'n' ? '\n' : word[i];
    }
    return ToWide(plain.c_str());
}

} // namespace lc
