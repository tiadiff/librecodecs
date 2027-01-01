#pragma once

// Reads texts in the language XML.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lc
{

// An element of such a text, which has to stay as long as this is used. What is not there is nothing, and so is
// everything in it. So nobody has to ask before every step.
class Xml
{
public:
    // The outermost element. Throws when there is none, or it is damaged. After so many elements, all others are left
    // out.
    static Xml Parse(std::string_view text, size_t most = SIZE_MAX);

    bool IsNothing() const noexcept { return m_name.empty(); }
    // Without what stands before a colon
    std::string_view Name() const noexcept { return m_name; }
    std::string_view operator[](std::string_view attribute) const noexcept;
    // What is written in it, until the first element
    std::string_view Text() const noexcept { return m_text; }
    // The same with the spaces around it
    std::string_view WholeText() const noexcept { return m_wholeText; }
    // What stands behind it, until the next element
    std::string_view TextBehind() const noexcept { return m_textBehind; }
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
    std::string_view m_wholeText;
    std::string_view m_textBehind;
    std::vector<Attribute> m_attributes;
    std::vector<Xml> m_items;
};

// Such a text with the letters that have to be described in it, like the & in &amp;
std::wstring FromXml(std::string_view text);

// Tells by its beginning what a text is: the name of the outermost element, without what stands before a colon. Empty
// if there are only remarks until there, or this is something else.
std::string_view NameOfRoot(std::string_view beginning) noexcept;
// Whether it could still begin, because everything until there says nothing
bool HasOnlyRemarks(std::string_view beginning) noexcept;

} // namespace lc
