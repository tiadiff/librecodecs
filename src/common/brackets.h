#pragma once

// Reads texts that consist of words in brackets, such as (at 10 20). Programs for circuits write them.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lc
{

// A pair of brackets with everything in it. The text has to stay as long as this is used. What is not there is nothing,
// and so is everything in it, so nobody has to ask before every step.
class Brackets
{
public:
    // The outermost ones. Throws when there are none. Of a damaged text, what comes before the damage.
    static Brackets Parse(std::string_view text);

    bool IsNothing() const noexcept { return m_words.empty(); }
    // The first word, which says what this is
    std::string_view Name() const noexcept { return m_words.empty() ? std::string_view() : m_words[0]; }
    // The words behind it, without quotes. Those that are not there are empty.
    std::string_view operator[](size_t index) const noexcept;
    double Number(size_t index, double usual = 0) const noexcept;
    bool Has(std::string_view word) const noexcept;
    size_t Count() const noexcept { return m_words.empty() ? 0 : m_words.size() - 1; }

    const std::vector<Brackets>& Items() const noexcept { return m_items; }
    // The first ones in it that are called like this
    const Brackets& Find(std::string_view name) const noexcept;

private:
    class Parser;

    std::vector<std::string_view> m_words;
    std::vector<Brackets> m_items;
};

// A word that was in quotes, in which some letters are written with a sign in front
std::wstring FromQuotes(std::string_view word);

} // namespace lc
