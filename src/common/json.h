#pragma once

// Reads texts in the format JSON.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lc
{

// A value in such a text, which has to stay as long as this is used. What is not there is nothing, and so is everything
// in it. So nobody has to ask before every step.
class Json
{
public:
    // Throws when it is damaged.
    static Json Parse(std::string_view text);

    // What an object calls like this, or what comes at this place of a list.
    const Json& operator[](std::string_view name) const noexcept;
    const Json& operator[](size_t index) const noexcept;
    // Everything in a list or an object
    const std::vector<Json>& Items() const noexcept { return m_items; }

    // What it is called in an object
    std::string_view Name() const noexcept { return m_name; }
    bool IsNothing() const noexcept { return m_text.empty(); }
    bool IsTrue() const noexcept { return m_text == "true"; }
    double Number(double usual = 0) const noexcept;
    // For what is counted
    size_t Index(size_t usual = SIZE_MAX) const noexcept;
    // Without quotes, but special letters stay as they are written.
    std::string_view Text() const noexcept { return m_text; }

private:
    class Parser;

    std::string_view m_name; // in an object
    std::string_view m_text; // everything that belongs to this value
    std::vector<Json> m_items;
};

// A text without the signs that stand for some letters, such as \n for the end of a line. In UTF-8.
std::string FromJson(std::string_view text);

} // namespace lc
