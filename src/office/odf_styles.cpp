#include "pch.h"

#include "office/odf_styles.h"
#include "office/package.h"

#include <charconv>
#include <cmath>

namespace lc
{

using namespace std::string_view_literals;

static constexpr int kDeepest = 30;

float ToPoints(std::string_view text, float usual) noexcept
{
    float number = 0;
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    const std::string_view unit = text.substr(static_cast<size_t>(end - text.data()));
    if (error != std::errc() || !std::isfinite(number))
    {
        return usual;
    }
    constexpr float kInch = 72;
    constexpr std::pair<std::string_view, float> kUnits[] = {
        {"pt", 1.0f},    {"cm", kInch / 2.54f}, {"mm", kInch / 25.4f}, {"in", kInch},
        {"inch", kInch}, {"pc", 12.0f},         {"px", 0.75f},
    };
    const auto found = std::ranges::find(kUnits, unit, &std::pair<std::string_view, float>::first);
    return found != std::end(kUnits) ? number * found->second : number == 0 && unit.empty() ? 0 : usual;
}

std::optional<float> ToShare(std::string_view text) noexcept
{
    float number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    const bool isShare = error == std::errc() && std::isfinite(number) && text.ends_with('%');
    return isShare ? std::optional(number / 100) : std::nullopt;
}

Pen ToPen(std::string_view text) noexcept
{
    Pen pen{.color = 0xff000000, .width = 0.5f};
    while (!text.empty())
    {
        const std::string_view word = text.substr(0, text.find(' '));
        text.remove_prefix(std::min(word.size() + 1, text.size()));
        if (word == "none"sv || word == "hidden"sv)
        {
            return {};
        }
        if (word.starts_with('#'))
        {
            pen.color = ToColor(word);
        }
        else if (word == "dotted"sv || word == "dashed"sv)
        {
            pen.dashes = word == "dotted"sv ? Pen::Dashes::Dots : Pen::Dashes::Dashes;
        }
        else
        {
            pen.width = std::clamp(ToPoints(word, pen.width), 0.25f, 100.0f);
        }
    }
    return pen;
}

// --- Styles ---------------------------------------------------------------------------------------------------------

const Xml& FindGroup(const Xml& style, std::string_view group) noexcept
{
    const Xml& found = style.Find(group);
    return found.IsNothing() ? style.Find("properties") : found;
}

std::string_view OdfStyle::Get(std::string_view group, std::string_view attribute) const noexcept
{
    for (const Xml* const style : m_styles)
    {
        if (const std::string_view value = FindGroup(*style, group)[attribute]; !value.empty())
        {
            return value;
        }
    }
    return {};
}

const Xml& OdfStyle::Find(std::string_view group, std::string_view name) const noexcept
{
    static const Xml kNothing;
    for (const Xml* const style : m_styles)
    {
        if (const Xml& found = FindGroup(*style, group).Find(name); !found.IsNothing())
        {
            return found;
        }
    }
    return kNothing;
}

std::string_view OdfStyle::About(std::string_view attribute) const noexcept
{
    for (const Xml* const style : m_styles)
    {
        if (const std::string_view value = (*style)[attribute]; !value.empty())
        {
            return value;
        }
    }
    return {};
}

static std::string_view FamilyOf(const Xml& style) noexcept
{
    const std::string_view family = style["family"];
    return family == "graphics"sv ? "graphic"sv : family;
}

OdfStyles::OdfStyles(const Xml& automatic, const Xml& named)
{
    for (const auto& [parent, styles] : {std::pair(&automatic, &m_automatic), std::pair(&named, &m_named)})
    {
        for (const Xml& style : parent->Items())
        {
            if (style.Name() == "style"sv)
            {
                styles->try_emplace({FamilyOf(style), style["name"]}, &style);
            }
            else if (style.Name() == "default-style"sv)
            {
                m_usual.try_emplace(FamilyOf(style), &style);
            }
            else
            {
                m_others.try_emplace({style.Name(), style["name"]}, &style);
            }
        }
    }
}

OdfStyle OdfStyles::Find(std::string_view family, std::string_view name) const
{
    OdfStyle style;
    for (int depth = 0; depth < kDeepest && !name.empty(); ++depth)
    {
        const auto automatic = depth == 0 ? m_automatic.find({family, name}) : m_automatic.end();
        const auto named = m_named.find({family, name});
        const Xml* const found = automatic != m_automatic.end() ? automatic->second
                                 : named != m_named.end()       ? named->second
                                                                : nullptr;
        if (!found)
        {
            break;
        }
        style.Add(*found);
        name = (*found)["parent-style-name"];
    }
    return style;
}

OdfStyle OdfStyles::Usual(std::string_view family) const
{
    OdfStyle style;
    if (const auto found = m_usual.find(family); found != m_usual.end())
    {
        style.Add(*found->second);
    }
    return style;
}

const Xml& OdfStyles::FindNamed(std::string_view element, std::string_view name) const noexcept
{
    static const Xml kNothing;
    const auto found = m_others.find({element, name});
    return found != m_others.end() ? *found->second : kNothing;
}

void OdfStyles::AddFonts(const Xml& fonts)
{
    for (const Xml& font : fonts.Items())
    {
        m_fonts.try_emplace(font["name"], font["font-family"]);
    }
}

// The first one of a list. Names with spaces have marks around them.
std::wstring OdfStyles::FontOf(std::string_view name) const
{
    const auto found = m_fonts.find(name);
    std::wstring family = FromXml(found != m_fonts.end() ? found->second : name);
    family.resize(std::min(family.find(L','), family.size()));
    std::erase_if(family, [](wchar_t letter) { return letter == L'\'' || letter == L'"'; });
    return family;
}

void OdfStyles::Apply(const OdfStyle& style, Format& format) const
{
    for (auto each = style.All().rbegin(); each != style.All().rend(); ++each)
    {
        ApplyLetters(FindGroup(**each, "text-properties"), format);
        ApplyParagraph(FindGroup(**each, "paragraph-properties"), format);
    }
}

void OdfStyles::ApplyLetters(const Xml& properties, Format& format) const
{
    Letters& letters = format.letters;
    for (const auto& [name, value] : properties.Attributes())
    {
        if (value.empty())
        {
            continue;
        }
        if (name == "font-name"sv || (name == "font-family"sv && properties["font-name"].empty()))
        {
            letters.font = FontOf(value);
        }
        else if (name == "font-name-asian"sv)
        {
            letters.eastern = FontOf(value);
        }
        else if (name == "font-size"sv)
        {
            const std::optional<float> share = ToShare(value);
            letters.size = std::clamp(share ? letters.size * *share : ToPoints(value, letters.size), 0.5f, 2000.0f);
        }
        else if (name == "font-weight"sv)
        {
            constexpr float kBold = 600;
            letters.isBold = value == "bold"sv || ToNumber(value) >= kBold;
        }
        else if (name == "font-style"sv)
        {
            letters.isItalic = value == "italic"sv || value == "oblique"sv;
        }
        else if (name == "text-underline-style"sv || name == "text-underline"sv)
        {
            letters.isUnderlined = value != "none"sv;
        }
        else if (name == "text-line-through-style"sv || name == "text-line-through-type"sv ||
                 name == "text-crossing-out"sv)
        {
            letters.isStruck = value != "none"sv;
        }
        else if (name == "color"sv)
        {
            letters.color = ToColor(value);
        }
        else if (name == "background-color"sv)
        {
            letters.marker = ToColor(value);
        }
        else if (name == "font-variant"sv)
        {
            letters.isSmallCapital = value == "small-caps"sv;
        }
        else if (name == "text-transform"sv)
        {
            letters.isCapital = value == "uppercase"sv;
        }
        else if (name == "letter-spacing"sv)
        {
            letters.between = std::clamp(ToPoints(value), -20.0f, 200.0f);
        }
        else if (name == "display"sv)
        {
            format.isHidden = value == "none"sv;
        }
        else if (name == "text-position"sv)
        {
            // How far above the line, and how large
            const size_t space = value.find(' ');
            const std::string_view place = value.substr(0, space);
            letters.raised = place == "super"sv ? 0.33f : place == "sub"sv ? -0.08f : ToShare(place).value_or(0.0f);
            const std::string_view size = space != value.npos ? value.substr(space + 1) : std::string_view();
            letters.smaller = std::clamp(ToShare(size).value_or(letters.raised != 0 ? 0.58f : 1.0f), 0.1f, 1.0f);
            letters.smaller = letters.raised == 0 ? 1 : letters.smaller;
        }
    }
    if (properties["use-window-font-color"] == "true"sv)
    {
        letters.color = kAutomatic;
    }
}

void OdfStyles::ApplyParagraph(const Xml& properties, Format& format) const
{
    Paragraph& paragraph = format.paragraph;
    constexpr std::array kSides = {"-left"sv, "-top"sv, "-right"sv, "-bottom"sv};
    const auto sideOf = [&](std::string_view name) {
        const auto found = std::ranges::find_if(kSides, [&](std::string_view side) { return name.ends_with(side); });
        return static_cast<size_t>(found - kSides.begin()); // 4 if it means all of them
    };
    for (const auto& [name, value] : properties.Attributes())
    {
        if (value.empty())
        {
            continue;
        }
        const size_t side = sideOf(name);
        if (name.starts_with("margin"sv))
        {
            const std::array places = {&paragraph.left, &paragraph.before, &paragraph.right, &paragraph.after};
            for (size_t each = 0; each < 4; ++each)
            {
                *places[each] = side == 4 || side == each ? ToPoints(value, *places[each]) : *places[each];
            }
        }
        else if (name == "text-indent"sv)
        {
            paragraph.first = ToPoints(value, paragraph.first);
        }
        else if (name == "text-align"sv)
        {
            paragraph.side = value == "center"sv                      ? Side::Middle
                             : value == "end"sv || value == "right"sv ? Side::Right
                             : value == "justify"sv                   ? Side::Both
                                                                      : Side::Left;
        }
        else if (name == "line-height"sv)
        {
            const std::optional<float> share = ToShare(value);
            const float length = ToPoints(value);
            paragraph.lineHeight = share        ? LineHeight{LineHeight::Kind::Times, std::clamp(*share, 0.1f, 10.0f)}
                                   : length > 0 ? LineHeight{LineHeight::Kind::Exactly, length}
                                                : LineHeight{};
        }
        else if (name == "line-height-at-least"sv)
        {
            paragraph.lineHeight = {LineHeight::Kind::AtLeast, std::max(ToPoints(value), 0.0f)};
        }
        else if (name == "background-color"sv)
        {
            format.paper = ToColor(value);
        }
        else if (name == "border"sv ||
                 (name.starts_with("border-"sv) && side < 4 && !name.starts_with("border-line"sv)))
        {
            for (size_t each = 0; each < 4; ++each)
            {
                format.edges[each] = side == 4 || side == each ? ToPen(value) : format.edges[each];
            }
        }
        else if (name.starts_with("padding"sv))
        {
            for (size_t each = 0; each < 4; ++each)
            {
                format.distances[each] = side == 4 || side == each ? ToPoints(value) : format.distances[each];
            }
        }
        else if (name == "break-before"sv)
        {
            format.beginsPage = value == "page"sv;
        }
        else if (name == "contextual-spacing"sv)
        {
            format.isCloseToSame = value == "true"sv;
        }
        else if (name == "tab-stop-distance"sv)
        {
            paragraph.usualTab = std::max(ToPoints(value, paragraph.usualTab), 1.0f);
        }
        else if (name == "writing-mode"sv)
        {
            paragraph.isRightToLeft = value.starts_with("rl"sv);
        }
    }
    const Xml& tabs = properties.Find("tab-stops");
    if (!tabs.IsNothing())
    {
        paragraph.tabs.clear();
        for (const Xml& tab : tabs.Items())
        {
            const std::string_view kind = tab["type"];
            const std::wstring leader = FromXml(tab["leader-text"]);
            const bool hasLeader = !tab["leader-style"].empty() && tab["leader-style"] != "none"sv;
            paragraph.tabs.push_back({.place = ToPoints(tab["position"]),
                                      .side = kind == "center"sv                      ? Side::Middle
                                              : kind == "right"sv || kind == "char"sv ? Side::Right
                                                                                      : Side::Left,
                                      .leader = !hasLeader       ? L'\0'
                                                : leader.empty() ? L'.'
                                                                 : leader[0]});
        }
        std::ranges::stable_sort(paragraph.tabs, {}, &Tab::place);
    }
}

} // namespace lc
