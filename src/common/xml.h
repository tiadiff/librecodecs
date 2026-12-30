#pragma once

// Reads texts in the language XML.

#include <string_view>
#include <vector>

namespace lc
{

// An element of such a text, which has to stay as long as this is used. What is not there is nothing, and so is
// everything in it. So nobody has to ask before every step.
class Xml
{
public:
    // The outermost element. Throws when there is none, or it is damaged.
    static Xml Parse(std::string_view text);

    bool IsNothing() const noexcept { return m_name.empty(); }
    // Without what stands before a colon
    std::string_view Name() const noexcept { return m_name; }
    std::string_view operator[](std::string_view attribute) const noexcept;
    // What is written in it, until the first element
    std::string_view Text() const noexcept { return m_text; }
    const std::vector<Xml>& Items() const noexcept { return m_items; }
    // The first one in it that is called like this
    const Xml& Find(std::string_view name) const noexcept;

    struct Attribute
    {
        std::string_view name;
        std::string_view value;
    };
    const std::vector<Attribute>& Attributes() const noexcept { return m_attributes; }

private:
    class Parser;

    std::string_view m_name;
    std::string_view m_text;
    std::vector<Attribute> m_attributes;
    std::vector<Xml> m_items;
};

} // namespace lc
