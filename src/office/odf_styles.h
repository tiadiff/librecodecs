#pragma once

// How things look in OpenDocument files, which are those of LibreOffice and of many others. Hardly anything says so
// itself. It has the name of a style, which is based on another one. The first version of the format, by OpenOffice.org
// 1, is almost the same. Only some names are different, and a style has one group for everything instead of several.

#include "common/xml.h"
#include "office/format.h"

#include <map>

namespace lc
{

// Lengths have a unit, such as "2.5cm". Everything else, such as a share, is the usual one.
float ToPoints(std::string_view text, float usual = 0) noexcept;
// "50%" is 0.5.
std::optional<float> ToShare(std::string_view text) noexcept;
// Written like "0.5pt solid #000000"
Pen ToPen(std::string_view text) noexcept;
// The part of a style that is called like this, such as "text-properties"
const Xml& FindGroup(const Xml& style, std::string_view group) noexcept;

// All styles that say something about one thing, the closest one first
class OdfStyle
{
public:
    void Add(const Xml& style) { m_styles.push_back(&style); }
    void Add(const OdfStyle& others)
    {
        m_styles.insert(m_styles.end(), others.m_styles.begin(), others.m_styles.end());
    }
    const std::vector<const Xml*>& All() const noexcept { return m_styles; }
    bool IsNothing() const noexcept { return m_styles.empty(); }

    // What the first one says that says anything. The group is an element such as "graphic-properties".
    std::string_view Get(std::string_view group, std::string_view attribute) const noexcept;
    // An element in there, such as the places of the tabs
    const Xml& Find(std::string_view group, std::string_view name) const noexcept;
    // What the styles say about themselves
    std::string_view About(std::string_view attribute) const noexcept;

private:
    std::vector<const Xml*> m_styles;
};

class OdfStyles
{
public:
    // The elements have to stay. Those that a program has made for single things come first, and those with a name that
    // people see are the other ones.
    OdfStyles(const Xml& automatic, const Xml& named);

    // Without what is usual for everything of this kind
    OdfStyle Find(std::string_view family, std::string_view name) const;
    OdfStyle Usual(std::string_view family) const;
    // Something else that has a name, such as a gradient or the numbers of a list
    const Xml& FindNamed(std::string_view element, std::string_view name) const noexcept;

    void AddFonts(const Xml& fonts);
    // The farthest one comes first, because the others change what it says.
    void Apply(const OdfStyle& style, Format& format) const;
    void ApplyLetters(const Xml& properties, Format& format) const;
    void ApplyParagraph(const Xml& properties, Format& format) const;

private:
    using Key = std::pair<std::string_view, std::string_view>; // the family and the name

    std::wstring FontOf(std::string_view name) const;

    std::map<Key, const Xml*> m_automatic;
    std::map<Key, const Xml*> m_named;
    std::map<std::string_view, const Xml*> m_usual;
    std::map<Key, const Xml*> m_others; // by their element
    std::map<std::string_view, std::string_view> m_fonts;
};

} // namespace lc
