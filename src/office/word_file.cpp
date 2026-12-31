#include "pch.h"

#include "office/word_file.h"
#include "common/xml.h"
#include "office/chart.h"
#include "office/flow.h"
#include "office/shapes.h"

#include <cmath>
#include <format>
#include <set>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

// Letters without a colour of their own are black, or white if the paper is dark.
constexpr uint32_t kAutomatic = 0;

float FromTwips(std::string_view text, float usual = 0) noexcept
{
    // Newer files may have a unit behind the number.
    return text.ends_with("pt"sv) ? ToNumber(text) : text.empty() ? usual : ToNumber(text) / 20;
}

// Elements without a value are on.
bool IsOn(const Xml& element) noexcept
{
    const std::string_view value = element["val"];
    return !element.IsNothing() && value != "0"sv && value != "false"sv && value != "off"sv && value != "none"sv;
}

bool IsDark(uint32_t color) noexcept
{
    const uint32_t brightness = (color >> 16 & 255) * 3 + (color >> 8 & 255) * 6 + (color & 255);
    return color >> 24 != 0 && brightness < 10 * 96;
}

uint32_t ColorOfMarker(std::string_view name) noexcept
{
    constexpr std::pair<std::string_view, uint32_t> kColors[] = {
        {"yellow", 0xffff00},    {"green", 0x00ff00},       {"cyan", 0x00ffff},     {"magenta", 0xff00ff},
        {"blue", 0x0000ff},      {"red", 0xff0000},         {"darkBlue", 0x000080}, {"darkCyan", 0x008080},
        {"darkGreen", 0x008000}, {"darkMagenta", 0x800080}, {"darkRed", 0x800000},  {"darkYellow", 0x808000},
        {"darkGray", 0x808080},  {"lightGray", 0xc0c0c0},   {"black", 0x000000},    {"white", 0xffffff},
    };
    const auto found = std::ranges::find(kColors, name, &std::pair<std::string_view, uint32_t>::first);
    return found != std::end(kColors) ? found->second | 0xff000000 : 0;
}

// The colour behind something, which may be a pattern
uint32_t ReadPaper(const Xml& shading) noexcept
{
    const uint32_t paper = ToColor(shading["fill"]);
    const uint32_t ink = ToColor(shading["color"]);
    const std::string_view pattern = shading["val"];
    if (pattern == "solid"sv)
    {
        return ink != 0 ? ink : 0xff000000;
    }
    if (!pattern.starts_with("pct"sv))
    {
        return paper;
    }
    const float share = ToNumber(pattern.substr(3)) / 100;
    const uint32_t below = paper != 0 ? paper : 0xffffffff;
    const uint32_t above = ink != 0 ? ink : 0xff000000;
    uint32_t color = 0xff000000;
    for (const int shift : {0, 8, 16})
    {
        const auto mixed =
            static_cast<float>(below >> shift & 255) * (1 - share) + static_cast<float>(above >> shift & 255) * share;
        color |= static_cast<uint32_t>(std::clamp(mixed, 0.0f, 255.0f)) << shift;
    }
    return color;
}

Pen ReadEdge(const Xml& edge) noexcept
{
    const std::string_view kind = edge["val"];
    if (edge.IsNothing() || kind == "nil"sv || kind == "none"sv)
    {
        return {};
    }
    const uint32_t color = ToColor(edge["color"]);
    const float width = std::max(ToNumber(edge["sz"]) / 8, 0.25f); // in eighths of a point
    const bool isDouble = kind == "double"sv || kind == "triple"sv;
    return {.color = color != 0 ? color : 0xff000000,
            .width = isDouble ? 2 * width : width,
            .dashes = kind.starts_with("dot"sv)    ? Pen::Dashes::Dots
                      : kind.starts_with("dash"sv) ? Pen::Dashes::Dashes
                                                   : Pen::Dashes::None};
}

std::wstring ToRoman(int number, bool isSmall)
{
    constexpr std::pair<int, std::wstring_view> kDigits[] = {
        {1000, L"M"}, {900, L"CM"}, {500, L"D"}, {400, L"CD"}, {100, L"C"}, {90, L"XC"}, {50, L"L"},
        {40, L"XL"},  {10, L"X"},   {9, L"IX"},  {5, L"V"},    {4, L"IV"},  {1, L"I"},
    };
    std::wstring text;
    for (const auto& [value, digits] : kDigits)
    {
        for (; number >= value && text.size() < 100; number -= value)
        {
            text += digits;
        }
    }
    if (isSmall)
    {
        CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    }
    return text;
}

std::wstring ToListNumber(int number, std::string_view format)
{
    if (format == "lowerRoman"sv || format == "upperRoman"sv)
    {
        return ToRoman(number, format == "lowerRoman"sv);
    }
    if ((format == "lowerLetter"sv || format == "upperLetter"sv) && number > 0)
    {
        // After z comes aa, and then bb.
        const auto letter = static_cast<wchar_t>((format == "lowerLetter"sv ? L'a' : L'A') + (number - 1) % 26);
        return std::wstring(static_cast<size_t>(std::min((number - 1) / 26, 20)) + 1, letter);
    }
    if (format == "decimalZero"sv && number < 10)
    {
        return L"0" + std::to_wstring(number);
    }
    return format == "none"sv ? L"" : std::to_wstring(number);
}

// How a paragraph and its letters look
struct Format
{
    Paragraph paragraph;
    Letters letters;
    uint32_t paper = 0;
    Sides<Pen> edges;
    Sides<float> distances{};
    bool isCloseToSame = false;
    bool beginsPage = false;
    bool isHidden = false;
    std::string list; // the number of the list to which it belongs
    int level = 0;
    const Xml* frame = nullptr; // if it has a place of its own
};

constexpr const char* kSides[] = {"left", "top", "right", "bottom"};

class WordReader
{
public:
    explicit WordReader(const ZipFile& archive)
        : m_archive(archive), m_document(archive, FindDocument(archive), kMostElements),
          m_styles(archive, m_document.FileOfType("/styles")),
          m_numbering(archive, m_document.FileOfType("/numbering")),
          m_settings(archive, m_document.FileOfType("/settings")), m_noteTexts(archive, ""),
          m_theme(Part(archive, m_document.FileOfType("/theme")))
    {
        m_pages = FromXml(Part(archive, "docProps/app.xml").Root().Find("Pages").Text());
        for (const Xml& style : m_styles.Root().Items())
        {
            if (style.Name() == "style"sv)
            {
                m_styleById.emplace(style["styleId"], &style);
                const std::string_view isUsual = style["default"];
                if (style["type"] == "paragraph"sv && (isUsual == "1"sv || isUsual == "true"sv))
                {
                    m_usualStyle = style["styleId"];
                }
            }
        }
        for (const Xml& list : m_numbering.Root().Items())
        {
            auto& lists = list.Name() == "num"sv ? m_lists : m_abstractLists;
            lists.emplace(list[list.Name() == "num"sv ? "numId"sv : "abstractNumId"sv], &list);
        }
        const Xml& compatible = m_settings.Root().Find("compat");
        for (const Xml& setting : compatible.Items())
        {
            m_version =
                setting["name"] == "compatibilityMode"sv ? static_cast<int>(ToNumber(setting["val"])) : m_version;
        }
        m_usual.letters.color = kAutomatic;
        m_usual.paragraph.usualTab = FromTwips(m_settings.Root().Find("defaultTabStop")["val"], 36);
        const Xml& usual = m_styles.Root().Find("docDefaults");
        ApplyLetters(usual.Find("rPrDefault").Find("rPr"), m_usual);
        ApplyParagraph(usual.Find("pPrDefault").Find("pPr"), m_usual);
    }

    static std::string FindDocument(const ZipFile& archive)
    {
        const std::string name = Part::FindMain(archive);
        return archive.Find(name) ? name : "word/document.xml";
    }

    std::unique_ptr<PrintedPage> Read()
    {
        const Xml& body = m_document.Root().Find("body");
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, body.IsNothing());
        const std::vector<Section> sections = ReadSections(body);
        const Xml& setup = *sections[0].setup;
        const Xml& size = setup.Find("pgSz");
        const Xml& edges = setup.Find("pgMar");
        const Frame page = {0, 0, FromTwips(size["w"], 612), FromTwips(size["h"], 792)};
        const float binding = FromTwips(edges["gutter"]);
        const Frame margins = {std::max(FromTwips(edges["left"], 72), 0.0f) + binding,
                               std::abs(FromTwips(edges["top"], 72)),
                               page.right - std::max(FromTwips(edges["right"], 72), 0.0f),
                               page.bottom - std::abs(FromTwips(edges["bottom"], 72))};
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !(margins.Width() > 10 && margins.Height() > 10));
        const uint32_t paper = ToColor(m_document.Root().Find("background")["color"]);
        auto printed = std::make_unique<PrintedPage>(page.right, page.bottom, paper != 0 ? paper : 0xffffffff);
        const auto [top, end] =
            PutBeside(*printed, setup, page, margins, FromTwips(edges["header"], 36), FromTwips(edges["footer"], 36));
        const auto lay = [&](float bottom) {
            auto flow = std::make_unique<Flow>(m_typesetter, page, margins, top, bottom);
            for (const Section& section : sections)
            {
                flow->UseColumns(ReadColumns(section.setup->Find("cols"), margins));
                if (!flow->Put(section.blocks))
                {
                    break;
                }
            }
            return flow;
        };
        std::unique_ptr<Flow> flow = lay(end);
        if (!flow->Notes().empty())
        {
            // They leave less space for the text, and then some of them are on the next page.
            const Notes all = LayNotes(flow->Notes(), margins.Width());
            flow = lay(std::max(end - all.flow->Bottom(), top + 20));
            const Notes notes = LayNotes(flow->Notes(), margins.Width());
            const float place = end - notes.flow->Bottom();
            notes.flow->Draw(*printed, margins.left, place);
            constexpr float kLine = 144;
            printed->DrawLine({margins.left, place}, {margins.left + kLine, place}, {0xff000000, 0.5f});
        }
        flow->Draw(*printed, 0, 0);
        DrawEdges(*printed, setup.Find("pgBorders"), page, margins);
        return printed;
    }

private:
    static constexpr size_t kMostElements = 150'000; // far more than there can be on a page
    static constexpr int kDeepest = 30;

    struct Section
    {
        std::vector<Block> blocks;
        const Xml* setup = nullptr;
    };

    // What everything around a paragraph means for it
    struct Surroundings
    {
        const Part& part; // to which its pictures belong
        Format usual;     // before it has a style
        uint32_t paper = 0;
        int depth = 0;
    };

    // The notes below the text
    struct Notes
    {
        std::shared_ptr<std::vector<Block>> blocks;
        std::shared_ptr<Flow> flow;
    };

    Notes LayNotes(const std::vector<int>& numbers, float width)
    {
        if (m_noteTexts.Name().empty())
        {
            m_noteTexts = Part(m_archive, m_document.FileOfType("/footnotes"), kMostElements);
        }
        const Notes notes = {std::make_shared<std::vector<Block>>(), std::make_shared<Flow>(m_typesetter, width)};
        for (const int number : numbers)
        {
            for (const Xml& note : m_noteTexts.Root().Items())
            {
                if (static_cast<int>(ToNumber(note["id"])) == number)
                {
                    m_note = number;
                    m_isFull = false;
                    ReadBlocks(note, {m_noteTexts, m_usual, 0, 0}, *notes.blocks);
                }
            }
        }
        notes.flow->Put(*notes.blocks);
        return notes;
    }

    static void DrawEdges(PrintedPage& page, const Xml& edges, const Frame& paper, const Frame& margins)
    {
        const bool isFromPage = edges["offsetFrom"] == "page"sv;
        const auto distanceOf = [&](const char* name) { return ToNumber(edges.Find(name)["space"]); };
        const Frame frame = isFromPage
                                ? Frame{distanceOf("left"), distanceOf("top"), paper.right - distanceOf("right"),
                                        paper.bottom - distanceOf("bottom")}
                                : Frame{margins.left - distanceOf("left"), margins.top - distanceOf("top"),
                                        margins.right + distanceOf("right"), margins.bottom + distanceOf("bottom")};
        const auto [left, top, right, bottom] = frame;
        page.DrawLine({left, top}, {left, bottom}, ReadEdge(edges.Find("left")));
        page.DrawLine({left, top}, {right, top}, ReadEdge(edges.Find("top")));
        page.DrawLine({right, top}, {right, bottom}, ReadEdge(edges.Find("right")));
        page.DrawLine({left, bottom}, {right, bottom}, ReadEdge(edges.Find("bottom")));
    }

    // --- Styles
    // --------------------------------------------------------------------------------------------------------

    void ApplyFont(const Xml& fonts, Letters& letters) const
    {
        const auto read = [&](std::string_view name, std::string_view named,
                              bool isEastern) -> std::optional<std::wstring> {
            const std::string_view theme = fonts[named];
            if (!theme.empty() && !m_theme.IsNothing())
            {
                return m_theme.Font(theme.starts_with("major"sv), isEastern);
            }
            return fonts[name].empty() ? std::nullopt : std::optional(FromXml(fonts[name]));
        };
        const std::optional<std::wstring> font = read("ascii"sv, "asciiTheme"sv, false);
        const std::optional<std::wstring> other = read("hAnsi"sv, "hAnsiTheme"sv, false);
        letters.font = font ? *font : other ? *other : letters.font;
        letters.eastern = read("eastAsia"sv, "eastAsiaTheme"sv, true).value_or(letters.eastern);
    }

    void ApplyLetters(const Xml& properties, Format& format) const
    {
        Letters& letters = format.letters;
        const Xml& style = properties.Find("rStyle");
        if (!style.IsNothing())
        {
            ApplyStyle(style["val"], format);
        }
        for (const Xml& property : properties.Items())
        {
            const std::string_view name = property.Name();
            const std::string_view value = property["val"];
            if (name == "rFonts"sv)
            {
                ApplyFont(property, letters);
            }
            else if (name == "b"sv)
            {
                letters.isBold = IsOn(property);
            }
            else if (name == "i"sv)
            {
                letters.isItalic = IsOn(property);
            }
            else if (name == "caps"sv)
            {
                letters.isCapital = IsOn(property);
            }
            else if (name == "smallCaps"sv)
            {
                letters.isSmallCapital = IsOn(property);
            }
            else if (name == "strike"sv || name == "dstrike"sv)
            {
                letters.isStruck = IsOn(property);
            }
            else if (name == "u"sv)
            {
                letters.isUnderlined = IsOn(property);
            }
            else if (name == "vanish"sv)
            {
                format.isHidden = IsOn(property);
            }
            else if (name == "rtl"sv)
            {
                letters.isRightToLeft = IsOn(property);
            }
            else if (name == "color"sv)
            {
                letters.color = ToColor(value);
            }
            else if (name == "sz"sv)
            {
                letters.size = std::max(ToNumber(value, 20) / 2, 0.5f);
            }
            else if (name == "highlight"sv)
            {
                letters.marker = ColorOfMarker(value);
            }
            else if (name == "shd"sv)
            {
                letters.marker = ReadPaper(property);
            }
            else if (name == "spacing"sv)
            {
                letters.between = FromTwips(value);
            }
            else if (name == "vertAlign"sv)
            {
                constexpr float kSmaller = 0.65f;
                letters.raised = value == "superscript"sv ? 0.33f : value == "subscript"sv ? -0.14f : 0;
                letters.smaller = letters.raised != 0 ? kSmaller : 1;
            }
            else if (name == "position"sv)
            {
                letters.raised = ToNumber(value) / 2 / letters.size;
            }
        }
    }

    void ApplySpacing(const Xml& spacing, Paragraph& paragraph) const
    {
        constexpr float kAutomaticSpace = 14; // as browsers do it
        const auto isOn = [&](const char* name) { return spacing[name] == "1"sv || spacing[name] == "true"sv; };
        const auto isGiven = [&](const char* name) { return !spacing[name].empty(); };
        paragraph.isBeforeAutomatic = isGiven("beforeAutospacing") ? isOn("beforeAutospacing")
                                                                   : paragraph.isBeforeAutomatic && !isGiven("before");
        paragraph.isAfterAutomatic =
            isGiven("afterAutospacing") ? isOn("afterAutospacing") : paragraph.isAfterAutomatic && !isGiven("after");
        paragraph.before =
            paragraph.isBeforeAutomatic ? kAutomaticSpace : FromTwips(spacing["before"], paragraph.before);
        paragraph.after = paragraph.isAfterAutomatic ? kAutomaticSpace : FromTwips(spacing["after"], paragraph.after);
        if (!spacing["line"].empty())
        {
            const std::string_view rule = spacing["lineRule"];
            const float value = std::abs(FromTwips(spacing["line"]));
            paragraph.lineHeight = rule == "exact"sv     ? LineHeight{LineHeight::Kind::Exactly, value}
                                   : rule == "atLeast"sv ? LineHeight{LineHeight::Kind::AtLeast, value}
                                                         : LineHeight{LineHeight::Kind::Times, value / 12};
        }
    }

    static void ApplyIndent(const Xml& indent, Paragraph& paragraph) noexcept
    {
        const auto read = [&](const char* name, const char* other, float usual) {
            return FromTwips(indent[name].empty() ? indent[other] : indent[name], usual);
        };
        paragraph.left = read("left", "start", paragraph.left);
        paragraph.right = read("right", "end", paragraph.right);
        paragraph.first = FromTwips(indent["firstLine"], paragraph.first);
        paragraph.first = indent["hanging"].empty() ? paragraph.first : -FromTwips(indent["hanging"]);
    }

    static void ApplyTabs(const Xml& tabs, Paragraph& paragraph)
    {
        for (const Xml& tab : tabs.Items())
        {
            const float place = FromTwips(tab["pos"]);
            const std::string_view kind = tab["val"];
            const std::string_view leader = tab["leader"];
            std::erase_if(paragraph.tabs, [&](const Tab& other) { return std::abs(other.place - place) < 0.1f; });
            if (kind != "clear"sv && kind != "bar"sv)
            {
                paragraph.tabs.push_back({.place = place,
                                          .side = kind == "center"sv ? Side::Middle
                                                  : kind == "right"sv || kind == "end"sv || kind == "decimal"sv
                                                      ? Side::Right
                                                      : Side::Left,
                                          .leader = leader == "dot"sv          ? L'.'
                                                    : leader == "hyphen"sv     ? L'-'
                                                    : leader == "underscore"sv ? L'_'
                                                    : leader == "middleDot"sv  ? L'·'
                                                                               : wchar_t{0}});
            }
        }
        std::ranges::sort(paragraph.tabs, {}, &Tab::place);
    }

    void ApplyParagraph(const Xml& properties, Format& format) const
    {
        Paragraph& paragraph = format.paragraph;
        // A list says how far to the right its paragraphs begin, but they may say something else.
        const Xml& list = properties.Find("numPr");
        if (!list.IsNothing())
        {
            const Xml& id = list.Find("numId");
            format.list = id.IsNothing() ? format.list : std::string(id["val"]);
            const Xml& level = list.Find("ilvl");
            format.level =
                level.IsNothing() ? format.level : std::clamp(static_cast<int>(ToNumber(level["val"])), 0, 8);
            const Xml& look = FindLevel(format.list, format.level).Find("pPr");
            ApplyTabs(look.Find("tabs"), paragraph);
            ApplyIndent(look.Find("ind"), paragraph);
        }
        for (const Xml& property : properties.Items())
        {
            const std::string_view name = property.Name();
            const std::string_view value = property["val"];
            if (name == "jc"sv)
            {
                paragraph.side = value == "center"sv                            ? Side::Middle
                                 : value == "right"sv || value == "end"sv       ? Side::Right
                                 : value == "both"sv || value == "distribute"sv ? Side::Both
                                                                                : Side::Left;
            }
            else if (name == "ind"sv)
            {
                ApplyIndent(property, paragraph);
            }
            else if (name == "spacing"sv)
            {
                ApplySpacing(property, paragraph);
            }
            else if (name == "tabs"sv)
            {
                ApplyTabs(property, paragraph);
            }
            else if (name == "shd"sv)
            {
                format.paper = ReadPaper(property);
            }
            else if (name == "pBdr"sv)
            {
                for (size_t side = 0; side < 4; ++side)
                {
                    const Xml& edge = property.Find(kSides[side]);
                    if (!edge.IsNothing())
                    {
                        format.edges[side] = ReadEdge(edge);
                        format.distances[side] = ToNumber(edge["space"]);
                    }
                }
            }
            else if (name == "contextualSpacing"sv)
            {
                format.isCloseToSame = IsOn(property);
            }
            else if (name == "pageBreakBefore"sv)
            {
                format.beginsPage = IsOn(property);
            }
            else if (name == "framePr"sv)
            {
                format.frame = &property;
            }
            else if (name == "bidi"sv)
            {
                paragraph.isRightToLeft = IsOn(property);
            }
            else if (name == "snapToGrid"sv)
            {
                paragraph.grid = IsOn(property) ? paragraph.grid : 0;
            }
        }
    }

    // First what a style is based on, and then what it changes
    void ApplyStyle(std::string_view id, Format& format, int depth = 0) const
    {
        const auto found = m_styleById.find(id);
        if (found == m_styleById.end() || depth > kDeepest)
        {
            return;
        }
        const Xml& style = *found->second;
        ApplyStyle(style.Find("basedOn")["val"], format, depth + 1);
        ApplyParagraph(style.Find("pPr"), format);
        ApplyLetters(style.Find("rPr"), format);
    }

    // --- Lists
    // ---------------------------------------------------------------------------------------------------------

    const Xml& FindAbstractList(std::string_view id, int depth = 0) const
    {
        static const Xml kNothing;
        const auto list = m_lists.find(id);
        const auto found = list != m_lists.end() ? m_abstractLists.find(list->second->Find("abstractNumId")["val"])
                                                 : m_abstractLists.end();
        if (found == m_abstractLists.end())
        {
            return kNothing;
        }
        // Some only refer to a style, which has the real one.
        const auto style = m_styleById.find(found->second->Find("numStyleLink")["val"]);
        return style != m_styleById.end() && depth < kDeepest
                   ? FindAbstractList(style->second->Find("pPr").Find("numPr").Find("numId")["val"], depth + 1)
                   : *found->second;
    }

    const Xml& FindLevel(std::string_view id, int level) const
    {
        static const Xml kNothing;
        const auto isIt = [&](const Xml& each) { return static_cast<int>(ToNumber(each["ilvl"], -1)) == level; };
        const auto list = m_lists.find(id);
        if (list == m_lists.end())
        {
            return kNothing;
        }
        for (const Xml& change : list->second->Items())
        {
            if (change.Name() == "lvlOverride"sv && isIt(change) && !change.Find("lvl").IsNothing())
            {
                return change.Find("lvl");
            }
        }
        const std::vector<Xml>& levels = FindAbstractList(id).Items();
        const auto found =
            std::ranges::find_if(levels, [&](const Xml& each) { return each.Name() == "lvl"sv && isIt(each); });
        return found != levels.end() ? *found : kNothing;
    }

    // Puts the number or the dot of a list in front of a paragraph.
    void AddNumber(Format format, Paragraph& paragraph)
    {
        const Xml& level = FindLevel(format.list, format.level);
        if (level.IsNothing())
        {
            return;
        }
        const auto startOf = [&](int each) {
            return static_cast<int>(ToNumber(FindLevel(format.list, each).Find("start")["val"], 1));
        };
        auto& numbers = m_numbers[&FindAbstractList(format.list)].values;
        const auto index = static_cast<size_t>(format.level);
        const auto list = m_lists.find(format.list);
        if (list != m_lists.end() && m_begunLists.insert(list->second).second)
        {
            // Some begin again with a number of their own.
            for (const Xml& change : list->second->Items())
            {
                const auto changed = static_cast<size_t>(std::clamp(ToNumber(change["ilvl"]), 0.0f, 8.0f));
                const Xml& start = change.Find("startOverride");
                numbers[changed] =
                    start.IsNothing() ? numbers[changed] : static_cast<int>(ToNumber(start["val"], 1)) - 1;
            }
        }
        numbers[index] = numbers[index] == kNotBegun ? startOf(format.level) : numbers[index] + 1;
        std::fill(numbers.begin() + format.level + 1, numbers.end(), kNotBegun);

        std::wstring text = FromXml(level.Find("lvlText")["val"]);
        const bool isSymbol = level.Find("numFmt")["val"] == "bullet"sv;
        for (int each = 0; each <= format.level && !isSymbol; ++each)
        {
            const std::wstring mark = L"%" + std::to_wstring(each + 1);
            const size_t place = text.find(mark);
            int& number = numbers[static_cast<size_t>(each)];
            number = number == kNotBegun ? startOf(each) : number;
            if (place != text.npos)
            {
                const std::string_view kind = FindLevel(format.list, each).Find("numFmt")["val"];
                text.replace(place, mark.size(), ToListNumber(number, IsOn(level.Find("isLgl")) ? "decimal"sv : kind));
            }
        }
        format.letters.isUnderlined = false;
        ApplyLetters(level.Find("rPr"), format);
        const std::string_view behind = level.Find("suff")["val"];
        text += behind == "nothing"sv ? L"" : behind == "space"sv ? L" " : L"\t";
        paragraph.pieces.push_back({.text = std::move(text), .letters = format.letters});
    }

    // --- Paragraphs
    // ------------------------------------------------------------------------------------------------------

    void ReadParagraph(const Xml& element, const Surroundings& around, std::vector<Block>& blocks)
    {
        Format format = around.usual;
        const Xml& properties = element.Find("pPr");
        const std::string_view named = properties.Find("pStyle")["val"];
        const std::string_view style = m_styleById.contains(named) ? named : std::string_view(m_usualStyle);
        ApplyStyle(style, format);
        ApplyParagraph(properties, format);
        const uint32_t paper = format.paper != 0 ? format.paper : around.paper;
        m_automatic = IsDark(paper) ? 0xffffffff : 0xff000000;

        Format end = format;
        ApplyLetters(properties.Find("rPr"), end);
        Block block{.paragraph = format.paragraph,
                    .paper = format.paper,
                    .edges = format.edges,
                    .distances = format.distances,
                    .style = std::string(style),
                    .isCloseToSame = format.isCloseToSame,
                    .beginsPage = format.beginsPage};
        block.paragraph->end = end.letters;
        if (!format.list.empty() && format.list != "0")
        {
            AddNumber(end, *block.paragraph);
        }
        const bool wasInField = !m_fields.empty();
        ReadRuns(element, format, around, block);
        const bool isNowhere = end.isHidden && block.paragraph->pieces.empty() && block.floats.empty();
        for (Piece& piece : block.paragraph->pieces)
        {
            piece.letters.color = piece.letters.color == kAutomatic ? m_automatic : piece.letters.color;
        }
        if (isNowhere && !wasInField)
        {
            return;
        }
        if (format.frame)
        {
            AddToFrame(std::move(block), *format.frame);
            return;
        }
        FinishFrame();
        std::ranges::move(m_frames, std::back_inserter(block.floats));
        m_frames.clear();
        blocks.push_back(std::move(block));
    }

    // Paragraphs that are beside the others, like a very large letter at the beginning of a chapter. If they have the
    // same place, they belong together.
    void AddToFrame(Block block, const Xml& frame)
    {
        const auto isSame = [](const Xml::Attribute& one, const Xml::Attribute& other) {
            return one.name == other.name && one.value == other.value;
        };
        if (m_frame && !std::ranges::equal(m_frame->Attributes(), frame.Attributes(), isSame))
        {
            FinishFrame();
        }
        m_frame = &frame;
        m_framed.push_back(std::move(block));
    }

    static Floating::Place ReadPlace(std::string_view from, std::string_view side, std::string_view distance)
    {
        return {.from = from == "page"sv     ? Floating::From::Page
                        : from == "margin"sv ? Floating::From::Margins
                                             : Floating::From::Text,
                .side = side == "center"sv                        ? std::optional(Side::Middle)
                        : side == "right"sv || side == "bottom"sv ? std::optional(Side::Right)
                        : side.empty() || side == "inline"sv      ? std::nullopt
                                                                  : std::optional(Side::Left),
                .distance = FromTwips(distance)};
    }

    // If there is no other paragraph on this page, an empty one has to do.
    void PutFrames(std::vector<Block>& blocks)
    {
        FinishFrame();
        if (!m_frames.empty())
        {
            Block block{.paragraph = Paragraph{.lineHeight = {LineHeight::Kind::Exactly, 0}}};
            block.floats = std::exchange(m_frames, {});
            blocks.push_back(std::move(block));
        }
    }

    void FinishFrame()
    {
        if (!m_frame)
        {
            return;
        }
        const Xml& about = *std::exchange(m_frame, nullptr);
        const auto blocks = std::make_shared<std::vector<Block>>(std::exchange(m_framed, {}));
        // Without a width, it is as wide as the letters.
        const auto lay = [&](float width) {
            const auto flow = std::make_shared<Flow>(m_typesetter, std::max(width, 1.0f));
            flow->Put(*blocks);
            return flow;
        };
        const float wanted = FromTwips(about["w"]);
        const float width = wanted > 0 ? wanted : std::min(lay(m_width)->Width() + 0.5f, m_width);
        const auto flow = lay(width);
        const std::string_view wrap = about["wrap"];
        const std::string_view rule = about["hRule"];
        const float across = FromTwips(about["hSpace"]);
        const float down = FromTwips(about["vSpace"]);
        m_frames.push_back({
            .draw = [blocks, flow](PrintedPage& page, float left, float top) { flow->Draw(page, left, top); },
            .width = width,
            .height = rule == "exact"sv ? FromTwips(about["h"]) : std::max(flow->Bottom(), FromTwips(about["h"])),
            .across = ReadPlace(about["hAnchor"], about["xAlign"], about["x"]),
            .down = ReadPlace(about["vAnchor"], about["yAlign"], about["y"]),
            .text = wrap == "through"sv                         ? Floating::Text::IsBelowOrAbove
                    : wrap == "notBeside"sv || wrap == "none"sv ? Floating::Text::HasNoSpaceBeside
                                                                : Floating::Text::GoesAround,
            .margins = {across, down, across, down},
        });
    }

    // Everything that can have letters in it
    void ReadRuns(const Xml& parent, const Format& format, const Surroundings& around, Block& block)
    {
        for (const Xml& item : parent.Items())
        {
            const std::string_view name = item.Name();
            if (m_isFull)
            {
                return;
            }
            if (name == "r"sv)
            {
                ReadRun(item, format, around, block);
            }
            else if (name == "fldSimple"sv)
            {
                const std::wstring result = ResultOf(item["instr"]);
                if (!result.empty())
                {
                    AddText(result, format, block);
                }
                else
                {
                    ReadRuns(item, format, around, block);
                }
            }
            else if (name == "oMath"sv || name == "oMathPara"sv)
            {
                Format math = format;
                math.letters.font = L"Cambria Math";
                math.letters.isItalic = true;
                ReadMath(item, math, block);
            }
            else if (name == "hyperlink"sv || name == "ins"sv || name == "smartTag"sv || name == "sdt"sv ||
                     name == "sdtContent"sv || name == "bdo"sv || name == "dir"sv || name == "customXml"sv ||
                     name == "moveTo"sv)
            {
                ReadRuns(item, format, around, block);
            }
            else if (name == "AlternateContent"sv)
            {
                ReadRuns(item.Find("Choice").IsNothing() ? item.Find("Fallback") : item.Find("Choice"), format, around,
                         block);
            }
        }
    }

    // In fields, only what they result in is seen, and not how they were calculated.
    bool IsSeen() const noexcept
    {
        return std::ranges::all_of(m_fields, [](const Field& field) { return field.isResult && !field.isReplaced; });
    }

    // What is not in the file, or only from another page
    std::wstring ResultOf(std::string_view field) const
    {
        field.remove_prefix(std::min(field.find_first_not_of(' '), field.size()));
        const std::string_view name = field.substr(0, field.find_first_of(" \\"));
        return name == "PAGE"sv ? L"1" : name == "NUMPAGES"sv ? m_pages : L"";
    }

    void AddText(std::wstring text, const Format& format, Block& block)
    {
        if (format.isHidden || text.empty())
        {
            return;
        }
        m_hasLetters = m_hasLetters || text.find_first_not_of(L" \t\n\xa0") != text.npos;
        block.paragraph->pieces.push_back({.text = std::move(text), .letters = format.letters});
    }

    void ReadRun(const Xml& run, const Format& around, const Surroundings& surroundings, Block& block)
    {
        Format format = around;
        ApplyLetters(run.Find("rPr"), format);
        std::wstring text;
        const auto finish = [&] { AddText(std::exchange(text, {}), format, block); };
        for (const Xml& item : run.Items())
        {
            const std::string_view name = item.Name();
            if (name == "fldChar"sv)
            {
                finish();
                ReadField(item["fldCharType"], format, block);
                continue;
            }
            if (name == "instrText"sv && !m_fields.empty())
            {
                m_fields.back().what += item.WholeText();
                continue;
            }
            if (!IsSeen())
            {
                continue;
            }
            if (name == "t"sv)
            {
                text += FromXml(item.WholeText());
            }
            else if (name == "tab"sv || name == "ptab"sv)
            {
                text += L'\t';
            }
            else if (name == "br"sv || name == "cr"sv)
            {
                if (item["type"] == "page"sv && (m_hasLetters || !block.floats.empty()))
                {
                    finish();
                    m_isFull = true;
                    return;
                }
                text += L'\n';
            }
            else if (name == "noBreakHyphen"sv)
            {
                text += L'\x2011';
            }
            else if (name == "sym"sv)
            {
                finish();
                Format symbol = format;
                symbol.letters.font = FromXml(item["font"]);
                uint32_t letter = 0;
                const std::string_view digits = item["char"];
                std::from_chars(digits.data(), digits.data() + digits.size(), letter, 16);
                AddText(std::wstring(1, static_cast<wchar_t>(letter)), symbol, block);
            }
            else if (name == "footnoteReference"sv || name == "endnoteReference"sv)
            {
                finish();
                AddText(std::to_wstring(++m_notes), format, block);
                if (name == "footnoteReference"sv && !block.paragraph->pieces.empty())
                {
                    block.paragraph->pieces.back().note = static_cast<int>(ToNumber(item["id"]));
                    m_noteNumbers[block.paragraph->pieces.back().note] = m_notes;
                }
            }
            else if (name == "footnoteRef"sv)
            {
                text += std::to_wstring(m_noteNumbers[m_note]);
            }
            else if (name == "drawing"sv)
            {
                finish();
                ReadDrawing(item, format, surroundings, block);
            }
            else if (name == "pict"sv || name == "object"sv)
            {
                finish();
                ReadOldDrawing(item, format, surroundings, block);
            }
            else if (name == "AlternateContent"sv)
            {
                finish();
                const Xml& choice = item.Find("Choice");
                const Xml& drawing = choice.Find("drawing");
                if (drawing.IsNothing())
                {
                    ReadOldDrawing(item.Find("Fallback").Find("pict"), format, surroundings, block);
                }
                else
                {
                    ReadDrawing(drawing, format, surroundings, block);
                }
            }
            else if (name == "ruby"sv)
            {
                finish();
                ReadRuns(item.Find("rubyBase"), around, surroundings, block);
            }
        }
        finish();
    }

    void ReadField(std::string_view kind, const Format& format, Block& block)
    {
        if (kind == "begin"sv)
        {
            m_fields.emplace_back();
        }
        else if (m_fields.empty())
        {
            return;
        }
        else if (kind == "separate"sv)
        {
            Field& field = m_fields.back();
            field.isResult = true;
            const std::wstring result = ResultOf(field.what);
            if (!result.empty() && IsSeen())
            {
                AddText(result, format, block);
                field.isReplaced = true;
            }
        }
        else if (kind == "end"sv)
        {
            const Field field = std::move(m_fields.back());
            m_fields.pop_back();
            if (!field.isResult && IsSeen())
            {
                AddText(ResultOf(field.what), format, block);
            }
        }
    }

    // Formulas are written in a line.
    void ReadMath(const Xml& parent, const Format& format, Block& block, int depth = 0)
    {
        for (const Xml& item : parent.Items())
        {
            const std::string_view name = item.Name();
            if (depth > kDeepest || name.ends_with("Pr"sv))
            {
                continue;
            }
            Format changed = format;
            if (name == "t"sv)
            {
                AddText(FromXml(item.WholeText()), format, block);
                continue;
            }
            if (name == "den"sv)
            {
                AddText(L"/", format, block);
            }
            else if (name == "sup"sv || name == "sub"sv)
            {
                changed.letters.raised = name == "sup"sv ? 0.4f : -0.15f;
                changed.letters.smaller = 0.7f;
            }
            else if (name == "rad"sv)
            {
                AddText(L"√", format, block);
            }
            else if (name == "nary"sv)
            {
                const std::wstring sign = FromXml(item.Find("naryPr").Find("chr")["val"]);
                AddText(sign.empty() ? L"∫" : sign, format, block);
            }
            else if (name == "d"sv)
            {
                AddText(L"(", format, block);
            }
            ReadMath(item, changed, block, depth + 1);
            if (name == "d"sv)
            {
                AddText(L")", format, block);
            }
        }
    }

    // --- Drawings
    // --------------------------------------------------------------------------------------------------------

    void ReadDrawing(const Xml& drawing, const Format& format, const Surroundings& around, Block& block)
    {
        const Xml& inside = drawing.Find("inline");
        const Xml& anchor = inside.IsNothing() ? drawing.Find("anchor") : inside;
        const Xml& size = anchor.Find("extent");
        const float width = FromUnits(size["cx"]);
        const float height = FromUnits(size["cy"]);
        const Xml& content = anchor.Find("graphic").Find("graphicData");
        if (content.Items().empty() || format.isHidden)
        {
            return;
        }
        m_hasLetters = true;
        const auto draw = [this, &content, &part = around.part, depth = around.depth, width,
                           height](PrintedPage& page, float left, float top) {
            const Frame frame = {left, top, left + width, top + height};
            for (const Xml& item : content.Items())
            {
                DrawGraphic(page, item, part, frame, depth + 1);
            }
        };
        if (!inside.IsNothing())
        {
            const Xml& more = inside.Find("effectExtent"); // for shadows and thick lines
            const float left = FromUnits(more["l"]);
            const float top = FromUnits(more["t"]);
            block.paragraph->pieces.push_back(
                {.letters = format.letters,
                 .draw = [=](PrintedPage& page, float x, float y) { draw(page, x + left, y + top); },
                 .width = width + left + FromUnits(more["r"]),
                 .height = height + top + FromUnits(more["b"])});
            return;
        }
        const auto readPlace = [](const Xml& place) {
            const std::string_view from = place["relativeFrom"];
            const std::string_view side = place.Find("align").Text();
            return Floating::Place{.from = from == "page"sv                                   ? Floating::From::Page
                                           : from == "margin"sv || from.ends_with("Margin"sv) ? Floating::From::Margins
                                                                                              : Floating::From::Text,
                                   .side = side == "center"sv                        ? std::optional(Side::Middle)
                                           : side == "right"sv || side == "bottom"sv ? std::optional(Side::Right)
                                           : side.empty()                            ? std::nullopt
                                                                                     : std::optional(Side::Left),
                                   .distance = FromUnits(place.Find("posOffset").Text())};
        };
        const auto has = [&](const char* name) { return !anchor.Find(name).IsNothing(); };
        block.floats.push_back({
            .draw = draw,
            .width = width,
            .height = height,
            .across = readPlace(anchor.Find("positionH")),
            .down = readPlace(anchor.Find("positionV")),
            .text = has("wrapTopAndBottom")                                       ? Floating::Text::HasNoSpaceBeside
                    : has("wrapSquare") || has("wrapTight") || has("wrapThrough") ? Floating::Text::GoesAround
                                                                                  : Floating::Text::IsBelowOrAbove,
            .isBehind = anchor["behindDoc"] == "1"sv || anchor["behindDoc"] == "true"sv,
            .margins = {FromUnits(anchor["distL"]), FromUnits(anchor["distT"]), FromUnits(anchor["distR"]),
                        FromUnits(anchor["distB"])},
        });
    }

    void DrawGraphic(PrintedPage& page, const Xml& item, const Part& part, const Frame& frame, int depth)
    {
        const std::string_view name = item.Name();
        const Artist artist = {m_archive, part, m_theme};
        if (depth > kDeepest)
        {
            return;
        }
        if (name == "pic"sv)
        {
            const auto outside = page.Turned();
            page.Turn(TurnAround(item.Find("spPr").Find("xfrm"), frame, outside));
            DrawPicture(page, item, artist, frame);
            page.Turn(outside);
        }
        else if (name == "chart"sv)
        {
            DrawChart(page, item, artist, m_typesetter, frame);
        }
        else if (name == "wsp"sv)
        {
            const Xml& properties = item.Find("spPr");
            const auto outside = page.Turned();
            page.Turn(TurnAround(properties.Find("xfrm"), frame, outside));
            Shape shape = ReadShape(properties, item.Find("style"), artist, frame);
            page.Fill(shape.outline, shape.paint, frame);
            page.Draw(shape.outline, shape.pen);
            DrawTextBox(page, item.Find("txbx").Find("txbxContent"), item.Find("bodyPr"), part, frame,
                        shape.paint.color, depth);
            page.Turn(outside);
        }
        else if (name == "wgp"sv || name == "grpSp"sv || name == "wpc"sv)
        {
            // What is in a group has places of its own, which have to be translated.
            const Xml& place = item.Find("grpSpPr").Find("xfrm");
            const auto numberOf = [&](const char* element, const char* attribute) {
                return FromUnits(place.Find(element)[attribute]);
            };
            const float wide = numberOf("chExt", "cx");
            const float high = numberOf("chExt", "cy");
            const float scaleX = wide > 0 ? frame.Width() / wide : 1;
            const float scaleY = high > 0 ? frame.Height() / high : 1;
            const float left = frame.left - scaleX * numberOf("chOff", "x");
            const float top = frame.top - scaleY * numberOf("chOff", "y");
            for (const Xml& child : item.Items())
            {
                const Xml& own =
                    child.Name() == "grpSp"sv ? child.Find("grpSpPr").Find("xfrm") : child.Find("spPr").Find("xfrm");
                if (own.IsNothing())
                {
                    continue;
                }
                const float x = left + scaleX * FromUnits(own.Find("off")["x"]);
                const float y = top + scaleY * FromUnits(own.Find("off")["y"]);
                DrawGraphic(page, child, part,
                            {x, y, x + scaleX * FromUnits(own.Find("ext")["cx"]),
                             y + scaleY * FromUnits(own.Find("ext")["cy"])},
                            depth + 1);
            }
        }
    }

    void DrawTextBox(PrintedPage& page, const Xml& content, const Xml& properties, const Part& part, const Frame& frame,
                     uint32_t paper, int depth)
    {
        if (content.IsNothing())
        {
            return;
        }
        const auto inset = [&](const char* name, float usual) {
            return properties[name].empty() ? usual : FromUnits(properties[name]);
        };
        const Frame inside = {frame.left + inset("lIns", 7.2f), frame.top + inset("tIns", 3.6f),
                              frame.right - inset("rIns", 7.2f), frame.bottom - inset("bIns", 3.6f)};
        const std::string_view anchor = properties["anchor"];
        DrawText(page, content, part, inside,
                 anchor == "ctr"sv ? Side::Middle
                 : anchor == "b"sv ? Side::Right
                                   : Side::Left,
                 paper, depth);
    }

    void DrawText(PrintedPage& page, const Xml& content, const Part& part, const Frame& frame, Side side,
                  uint32_t paper, int depth)
    {
        // This happens while another paragraph is on its way.
        const auto fields = std::exchange(m_fields, {});
        const bool wasFull = std::exchange(m_isFull, false);
        std::vector<Block> blocks;
        ReadBlocks(content, {part, m_usual, paper, depth}, blocks);
        m_fields = fields;
        m_isFull = wasFull;
        Flow flow(m_typesetter, std::max(frame.Width(), 1.0f));
        flow.Put(blocks);
        const float unused = std::max(frame.Height() - flow.Bottom(), 0.0f);
        flow.Draw(page, frame.left, frame.top + (side == Side::Middle ? unused / 2 : side == Side::Right ? unused : 0));
    }

    // Word 2007 and older versions describe drawings in another language, called VML, with styles like those of a
    // website.
    static std::map<std::string_view, std::string_view> ReadStyle(std::string_view style)
    {
        std::map<std::string_view, std::string_view> values;
        while (!style.empty())
        {
            std::string_view entry = style.substr(0, style.find(';'));
            style.remove_prefix(std::min(entry.size() + 1, style.size()));
            entry.remove_prefix(std::min(entry.find_first_not_of(" \t\r\n"), entry.size()));
            const size_t colon = entry.find(':');
            if (colon != entry.npos)
            {
                values[entry.substr(0, colon)] = entry.substr(colon + 1);
            }
        }
        return values;
    }

    static float ToLength(std::string_view text) noexcept
    {
        const float number = ToNumber(text);
        return text.ends_with("in"sv)   ? number * 72
               : text.ends_with("cm"sv) ? number * 72 / 2.54f
               : text.ends_with("mm"sv) ? number * 72 / 25.4f
               : text.ends_with("px"sv) ? number * 0.75f
                                        : number;
    }

    void ReadOldDrawing(const Xml& picture, const Format& format, const Surroundings& around, Block& block)
    {
        for (const Xml& shape : picture.Items())
        {
            const auto style = ReadStyle(shape["style"]);
            const auto valueOf = [&](const char* name) {
                const auto found = style.find(name);
                return found != style.end() ? found->second : std::string_view();
            };
            const float width = ToLength(valueOf("width"));
            const float height = ToLength(valueOf("height"));
            if (shape.Name() == "shapetype"sv || !(width > 0 && height > 0) || format.isHidden)
            {
                continue;
            }
            m_hasLetters = true;
            const auto draw = [this, &shape, &part = around.part, depth = around.depth, width,
                               height](PrintedPage& page, float left, float top) {
                DrawOldShape(page, shape, part, {left, top, left + width, top + height}, depth + 1);
            };
            if (valueOf("position") != "absolute"sv)
            {
                block.paragraph->pieces.push_back(
                    {.letters = format.letters, .draw = draw, .width = width, .height = height});
                continue;
            }
            const auto readPlace = [&](std::string_view side, std::string_view from, std::string_view distance) {
                return Floating::Place{.from = from == "page"sv     ? Floating::From::Page
                                               : from == "margin"sv ? Floating::From::Margins
                                                                    : Floating::From::Text,
                                       .side = side == "center"sv                        ? std::optional(Side::Middle)
                                               : side == "right"sv || side == "bottom"sv ? std::optional(Side::Right)
                                               : side == "left"sv || side == "top"sv     ? std::optional(Side::Left)
                                                                                         : std::nullopt,
                                       .distance = ToLength(distance)};
            };
            const std::string_view wrap = shape.Find("wrap")["type"];
            block.floats.push_back({
                .draw = draw,
                .width = width,
                .height = height,
                .across = readPlace(valueOf("mso-position-horizontal"), valueOf("mso-position-horizontal-relative"),
                                    valueOf("margin-left")),
                .down = readPlace(valueOf("mso-position-vertical"), valueOf("mso-position-vertical-relative"),
                                  valueOf("margin-top")),
                .text = wrap == "topAndBottom"sv           ? Floating::Text::HasNoSpaceBeside
                        : wrap.empty() || wrap == "none"sv ? Floating::Text::IsBelowOrAbove
                                                           : Floating::Text::GoesAround,
                .isBehind = valueOf("z-index").starts_with('-'),
            });
        }
    }

    void DrawOldShape(PrintedPage& page, const Xml& shape, const Part& part, const Frame& frame, int depth)
    {
        if (depth > kDeepest)
        {
            return;
        }
        const std::string_view name = shape.Name();
        if (name == "group"sv)
        {
            const auto readPair = [&](const char* attribute) {
                const std::string_view text = shape[attribute];
                const size_t comma = std::min(text.find(','), text.size());
                return std::pair(ToNumber(text.substr(0, comma)),
                                 ToNumber(text.substr(std::min(comma + 1, text.size()))));
            };
            const auto [wide, high] = readPair("coordsize");
            const auto [x, y] = readPair("coordorigin");
            const float scaleX = wide > 0 ? frame.Width() / wide : 1;
            const float scaleY = high > 0 ? frame.Height() / high : 1;
            for (const Xml& child : shape.Items())
            {
                const auto style = ReadStyle(child["style"]);
                const auto numberOf = [&](const char* key) {
                    const auto found = style.find(key);
                    return found != style.end() ? ToNumber(found->second) : 0.0f;
                };
                const float left = frame.left + scaleX * (numberOf("left") - x);
                const float top = frame.top + scaleY * (numberOf("top") - y);
                DrawOldShape(page, child, part,
                             {left, top, left + scaleX * numberOf("width"), top + scaleY * numberOf("height")},
                             depth + 1);
            }
            return;
        }
        const auto isOff = [&](const char* attribute) {
            return shape[attribute] == "f"sv || shape[attribute] == "false"sv;
        };
        const auto colorOf = [&](const char* attribute, uint32_t usual) {
            const std::string_view text = shape[attribute];
            const uint32_t color = ToColor(text.substr(0, text.find(' ')));
            return color != 0 ? color : text.empty() ? usual : text.starts_with("white"sv) ? 0xffffffff : usual;
        };
        const Xml& image = shape.Find("imagedata");
        const bool isShape = name == "rect"sv || name == "roundrect"sv || name == "oval"sv ||
                             (name == "shape"sv && image.IsNothing() && !shape["fillcolor"].empty());
        const uint32_t paper = isShape && !isOff("filled") ? colorOf("fillcolor", 0xffffffff) : 0;
        if (isShape)
        {
            page.Fill(frame, paper);
            page.Draw(Outline::Around(frame), {.color = isOff("stroked") ? 0 : colorOf("strokecolor", 0xff000000),
                                               .width = std::max(ToLength(shape["strokeweight"]), 0.75f)});
        }
        if (!image.IsNothing())
        {
            page.DrawPicture(LoadPicture(m_archive, part.FileOf(image)), frame);
        }
        const Xml& content = shape.Find("textbox").Find("txbxContent");
        if (!content.IsNothing())
        {
            DrawText(page, content, part,
                     {frame.left + 7.2f, frame.top + 3.6f, frame.right - 7.2f, frame.bottom - 3.6f}, Side::Left, paper,
                     depth);
        }
    }

    // --- Tables
    // ----------------------------------------------------------------------------------------------------------

    // The four sides of a cell, and what is between cells
    struct Edges
    {
        std::array<std::optional<Pen>, 6> pens; // left, top, right, bottom, inside across and inside down

        void Apply(const Xml& described)
        {
            constexpr const char* kNames[] = {"left", "top", "right", "bottom", "insideH", "insideV"};
            for (size_t i = 0; i < pens.size(); ++i)
            {
                const Xml& edge = described.Find(kNames[i]).IsNothing() && (i == 0 || i == 2)
                                      ? described.Find(i == 0 ? "start" : "end")
                                      : described.Find(kNames[i]);
                pens[i] = edge.IsNothing() ? pens[i] : std::optional(ReadEdge(edge));
            }
        }

        // For a cell that may be at the edges of what they are meant for
        void ApplyTo(Sides<Pen>& edges, const Sides<bool>& isAtEdge) const
        {
            for (size_t side = 0; side < 4; ++side)
            {
                const std::optional<Pen>& pen = isAtEdge[side] ? pens[side] : pens[side % 2 == 0 ? 5 : 4];
                edges[side] = pen.value_or(edges[side]);
            }
        }
    };

    struct TableStyle
    {
        std::vector<const Xml*> chain; // what it is based on comes first
        bool hasFirstRow = false;
        bool hasLastRow = false;
        bool hasFirstColumn = false;
        bool hasLastColumn = false;
        bool hasBands = false;
        bool hasColumnBands = false;
    };

    TableStyle FindTableStyle(const Xml& properties) const
    {
        TableStyle style;
        std::string_view id = properties.Find("tblStyle")["val"];
        for (auto found = m_styleById.find(id); found != m_styleById.end() && style.chain.size() < kDeepest;
             found = m_styleById.find(id))
        {
            style.chain.insert(style.chain.begin(), found->second);
            id = found->second->Find("basedOn")["val"];
        }
        const Xml& look = properties.Find("tblLook");
        uint32_t bits = 0;
        const std::string_view digits = look["val"];
        std::from_chars(digits.data(), digits.data() + digits.size(), bits, 16);
        const auto isOn = [&](const char* name, uint32_t bit) {
            const std::string_view value = look[name];
            return value.empty() ? (bits & bit) != 0 : value == "1"sv || value == "true"sv;
        };
        style.hasFirstRow = isOn("firstRow", 0x20);
        style.hasLastRow = isOn("lastRow", 0x40);
        style.hasFirstColumn = isOn("firstColumn", 0x80);
        style.hasLastColumn = isOn("lastColumn", 0x100);
        style.hasBands = !isOn("noHBand", 0x200);
        style.hasColumnBands = !isOn("noVBand", 0x400);
        return style;
    }

    // Everything that a table says about one cell
    struct CellLook
    {
        Format format;
        Sides<Pen> edges;
        Sides<float> margins = {5.4f, 0, 5.4f, 0};
        uint32_t paper = 0;
        Side side = Side::Left;
    };

    static void ApplyMargins(const Xml& described, Sides<float>& margins) noexcept
    {
        for (size_t side = 0; side < 4; ++side)
        {
            const Xml& margin = described.Find(kSides[side]).IsNothing() && side % 2 == 0
                                    ? described.Find(side == 0 ? "start" : "end")
                                    : described.Find(kSides[side]);
            margins[side] = margin["type"] == "nil"sv ? 0 : FromTwips(margin["w"], margins[side]);
        }
    }

    static void ApplyCell(const Xml& properties, CellLook& look, const Sides<bool>& isAtEdge)
    {
        const Xml& shading = properties.Find("shd");
        look.paper = shading.IsNothing() ? look.paper : ReadPaper(shading);
        Edges edges;
        edges.Apply(properties.Find("tcBorders"));
        edges.ApplyTo(look.edges, isAtEdge);
        ApplyMargins(properties.Find("tcMar"), look.margins);
        const std::string_view side = properties.Find("vAlign")["val"];
        look.side = side == "center"sv   ? Side::Middle
                    : side == "bottom"sv ? Side::Right
                    : side.empty()       ? look.side
                                         : Side::Left;
    }

    CellLook LookOf(const TableStyle& style, const Xml& properties, size_t row, size_t rows, size_t column, size_t last,
                    size_t columns) const
    {
        CellLook look{.format = m_usual};
        const Sides<bool> isAtEdge = {column == 0, row == 0, last >= columns, row + 1 == rows};
        Edges edges;
        for (const Xml* const each : style.chain)
        {
            const Xml& general = each->Find("tblPr");
            edges.Apply(general.Find("tblBorders"));
            ApplyMargins(general.Find("tblCellMar"), look.margins);
            ApplyParagraph(each->Find("pPr"), look.format);
            ApplyLetters(each->Find("rPr"), look.format);
        }
        edges.Apply(properties.Find("tblBorders"));
        edges.ApplyTo(look.edges, isAtEdge);
        ApplyMargins(properties.Find("tblCellMar"), look.margins);
        for (const Xml* const each : style.chain)
        {
            ApplyCell(each->Find("tcPr"), look, isAtEdge);
        }

        // Some cells are special, and those that are farther below in this list are more so.
        const bool isFirstRow = style.hasFirstRow && row == 0;
        const bool isLastRow = style.hasLastRow && row + 1 == rows && rows > 1;
        const bool isFirstColumn = style.hasFirstColumn && column == 0;
        const bool isLastColumn = style.hasLastColumn && last >= columns;
        const size_t band = row - (style.hasFirstRow ? 1 : 0);
        const size_t columnBand = column - (style.hasFirstColumn ? 1 : 0);
        const bool isOdd = band % 2 == 0;
        const bool isInMiddle = !isFirstRow && !isLastRow;
        const std::tuple<const char*, bool, Sides<bool>> kinds[] = {
            {"band1Vert",
             style.hasColumnBands && !isFirstColumn && !isLastColumn && columnBand % 2 == 0,
             {true, row == 0, true, row + 1 == rows}},
            {"band2Vert",
             style.hasColumnBands && !isFirstColumn && !isLastColumn && columnBand % 2 == 1,
             {true, row == 0, true, row + 1 == rows}},
            {"band1Horz", style.hasBands && isInMiddle && isOdd, {column == 0, true, last >= columns, true}},
            {"band2Horz", style.hasBands && isInMiddle && !isOdd, {column == 0, true, last >= columns, true}},
            {"firstCol", isFirstColumn, {true, row == 0, true, row + 1 == rows}},
            {"lastCol", isLastColumn, {true, row == 0, true, row + 1 == rows}},
            {"firstRow", isFirstRow, {column == 0, true, last >= columns, true}},
            {"lastRow", isLastRow, {column == 0, true, last >= columns, true}},
        };
        for (const auto& [kind, isIt, isAtEdgeOfKind] : kinds)
        {
            for (const Xml* const each : isIt ? std::span(style.chain) : std::span<const Xml* const>())
            {
                for (const Xml& special : each->Items())
                {
                    if (special.Name() == "tblStylePr"sv && special["type"] == kind)
                    {
                        ApplyParagraph(special.Find("pPr"), look.format);
                        ApplyLetters(special.Find("rPr"), look.format);
                        ApplyCell(special.Find("tcPr"), look, isAtEdgeOfKind);
                    }
                }
            }
        }
        return look;
    }

    // Everything with this name, also if somebody has put something around it
    static void Collect(const Xml& parent, std::string_view name, std::vector<const Xml*>& found, int depth = 0)
    {
        for (const Xml& item : parent.Items())
        {
            if (item.Name() == name)
            {
                found.push_back(&item);
            }
            else if (depth < 5 && (item.Name() == "sdt"sv || item.Name() == "sdtContent"sv || item.Name() == "ins"sv ||
                                   item.Name() == "customXml"sv))
            {
                Collect(item, name, found, depth + 1);
            }
        }
    }

    void ReadTable(const Xml& element, const Surroundings& around, std::vector<Block>& blocks, float width)
    {
        constexpr size_t kMostRows = 200; // More are not on a page.
        const Xml& properties = element.Find("tblPr");
        const TableStyle style = FindTableStyle(properties);
        // What is beside the text does not belong to the first cell.
        FinishFrame();
        std::vector<Floating> frames = std::exchange(m_frames, {});
        auto table = std::make_unique<Table>();
        for (const Xml& column : element.Find("tblGrid").Items())
        {
            if (column.Name() == "gridCol"sv)
            {
                table->columns.push_back(FromTwips(column["w"]));
            }
        }
        std::vector<const Xml*> rows;
        Collect(element, "tr"sv, rows);
        const size_t count = rows.size();
        rows.resize(std::min(rows.size(), kMostRows));
        for (size_t row = 0; row < rows.size(); ++row)
        {
            const Xml& about = rows[row]->Find("trPr");
            const Xml& height = about.Find("trHeight");
            Row result{.skipped = static_cast<int>(std::clamp(ToNumber(about.Find("gridBefore")["val"]), 0.0f, 100.0f)),
                       .height = FromTwips(height["val"]),
                       .isExact = height["hRule"] == "exact"sv};
            std::vector<const Xml*> cells;
            Collect(*rows[row], "tc"sv, cells);
            size_t column = static_cast<size_t>(result.skipped);
            for (const Xml* const cell : cells)
            {
                const Xml& own = cell->Find("tcPr");
                const auto span =
                    static_cast<size_t>(std::clamp(ToNumber(own.Find("gridSpan")["val"], 1), 1.0f, 100.0f));
                const size_t last = column + span;
                while (table->columns.size() < last)
                {
                    table->columns.push_back(FromTwips(own.Find("tcW")["w"]) / static_cast<float>(span));
                }
                CellLook look = LookOf(style, properties, row, count, column, last, table->columns.size());
                ApplyCell(own, look, {true, true, true, true});
                const Xml& merged = own.Find("vMerge");
                Cell made{.columns = static_cast<int>(span),
                          .isContinued = !merged.IsNothing() && merged["val"] != "restart"sv,
                          .paper = look.paper,
                          .edges = look.edges,
                          .margins = look.margins,
                          .side = look.side};
                if (!made.isContinued)
                {
                    const uint32_t paper = look.paper != 0 ? look.paper : around.paper;
                    ReadBlocks(*cell, {around.part, look.format, paper, around.depth + 1}, made.blocks,
                               WidthOf(*table, column, last) - look.margins[0] - look.margins[2]);
                }
                result.cells.push_back(std::move(made));
                column = last;
            }
            table->rows.push_back(std::move(result));
        }
        m_frames = std::move(frames);
        FindWidths(*table, properties, width);

        // Old versions put the letters at the margin of the page, and new ones the edge of the table.
        constexpr int kNewest = 15;
        const CellLook usual = LookOf(style, properties, 0, count, 0, 1, table->columns.size());
        const std::string_view side = properties.Find("jc")["val"];
        const Xml& place = properties.Find("tblpPr");
        if (!place.IsNothing())
        {
            AddFloating(std::move(table), place, usual.margins[0]);
            return;
        }
        table->side = side == "center"sv                     ? Side::Middle
                      : side == "right"sv || side == "end"sv ? Side::Right
                                                             : Side::Left;
        table->left = FromTwips(properties.Find("tblInd")["w"]) - (m_version < kNewest ? usual.margins[0] : 0);
        blocks.push_back({.table = std::move(table)});
    }

    // Tables can also have a place of their own, with the text around them.
    void AddFloating(std::unique_ptr<Table> table, const Xml& place, float margin)
    {
        const float width = WidthOf(*table, 0, table->columns.size());
        const auto blocks = std::make_shared<std::vector<Block>>();
        blocks->push_back({.table = std::move(table)});
        const auto flow = std::make_shared<Flow>(m_typesetter, width);
        flow->Put(*blocks);
        const auto distanceOf = [&](const char* name) { return FromTwips(place[name]); };
        Floating floating{
            .draw = [blocks, flow](PrintedPage& page, float left, float top) { flow->Draw(page, left, top); },
            .width = width,
            .height = flow->Bottom(),
            .across = ReadPlace(place["horzAnchor"], place["tblpXSpec"], place["tblpX"]),
            .down = ReadPlace(place["vertAnchor"], place["tblpYSpec"], place["tblpY"]),
            .text = Floating::Text::GoesAround,
            .margins = {distanceOf("leftFromText"), distanceOf("topFromText"), distanceOf("rightFromText"),
                        distanceOf("bottomFromText")},
        };
        floating.across.distance -= floating.across.from == Floating::From::Page ? 0 : margin;
        m_frames.push_back(std::move(floating));
    }

    static float WidthOf(const Table& table, size_t begin, size_t end)
    {
        float width = 0;
        for (size_t i = begin; i < std::min(end, table.columns.size()); ++i)
        {
            width += table.columns[i];
        }
        return std::max(width, 1.0f);
    }

    static void FindWidths(Table& table, const Xml& properties, float width)
    {
        const Xml& wanted = properties.Find("tblW");
        const bool isShare = wanted["type"] == "pct"sv;
        const float share = ToNumber(wanted["w"]) / (wanted["w"].ends_with('%') ? 100.0f : 5000.0f);
        const float total = WidthOf(table, 0, table.columns.size());
        const bool isUnknown = total < 5 * static_cast<float>(table.columns.size());
        const float target = isShare && share > 0 ? share * width : isUnknown || total > width * 1.15f ? width : total;
        for (float& column : table.columns)
        {
            column = isUnknown ? target / static_cast<float>(table.columns.size()) : column * target / total;
        }
    }

    // --- The whole document
    // ----------------------------------------------------------------------------------------------

    void ReadBlocks(const Xml& parent, const Surroundings& around, std::vector<Block>& blocks, float width = 0)
    {
        if (around.depth > kDeepest)
        {
            return;
        }
        for (const Xml& item : parent.Items())
        {
            const std::string_view name = item.Name();
            if (m_isFull)
            {
                return;
            }
            if (name == "p"sv)
            {
                ReadParagraph(item, around, blocks);
            }
            else if (name == "tbl"sv)
            {
                ReadTable(item, around, blocks, width > 0 ? width : m_width);
            }
            else if (name == "sdt"sv || name == "sdtContent"sv || name == "ins"sv || name == "customXml"sv ||
                     name == "moveTo"sv)
            {
                ReadBlocks(item, {around.part, around.usual, around.paper, around.depth + 1}, blocks, width);
            }
            else if (name == "AlternateContent"sv)
            {
                ReadBlocks(item.Find("Choice"), {around.part, around.usual, around.paper, around.depth + 1}, blocks,
                           width);
            }
        }
    }

    // The next description of a page behind so many others, if there was too much to read
    const Xml& FindSetup(size_t skipped)
    {
        constexpr std::string_view kBegin = "<w:sectPr";
        const std::string_view text = m_document.Text();
        size_t place = text.find(kBegin);
        for (; skipped > 0 && place != text.npos; --skipped)
        {
            place = text.find(kBegin, place + 1);
        }
        m_lateSetup = place != text.npos ? Xml::Parse(text.substr(place), 1000) : Xml();
        return m_lateSetup;
    }

    std::vector<Section> ReadSections(const Xml& body)
    {
        constexpr size_t kMostBlocks = 500; // More are not on a page.
        std::vector<const Xml*> setups;
        for (const Xml& item : body.Items())
        {
            const Xml& setup = item.Name() == "sectPr"sv ? item : item.Find("pPr").Find("sectPr");
            if (!setup.IsNothing())
            {
                setups.push_back(&setup);
            }
        }
        if (setups.empty() || body.Items().back().Name() != "sectPr"sv)
        {
            setups.push_back(&FindSetup(setups.size()));
        }
        const Xml& first = *setups[0];
        m_width = FromTwips(first.Find("pgSz")["w"], 612) - FromTwips(first.Find("pgMar")["left"], 72) -
                  FromTwips(first.Find("pgMar")["right"], 72);
        const Xml& grid = first.Find("docGrid");
        const std::string_view kind = grid["type"];
        const bool hasGrid = kind == "lines"sv || kind == "linesAndChars"sv || kind == "snapToChars"sv;
        m_usual.paragraph.grid = hasGrid ? FromTwips(grid["linePitch"]) : 0;

        std::vector<Section> sections(1);
        size_t next = 0;
        size_t count = 0;
        const Surroundings around = {m_document, m_usual, ToColor(m_document.Root().Find("background")["color"]), 0};
        const float whole = m_width;
        const auto widthOf = [&](const Xml& setup) {
            const float columns = std::max(ToNumber(setup.Find("cols")["num"], 1), 1.0f);
            return (whole - 36 * (columns - 1)) / columns;
        };
        m_width = widthOf(first);
        for (const Xml& item : body.Items())
        {
            if (m_isFull || ++count > kMostBlocks)
            {
                break;
            }
            if (item.Name() == "sectPr"sv)
            {
                continue;
            }
            ReadItem(item, around, sections.back().blocks);
            if (!item.Find("pPr").Find("sectPr").IsNothing() && next + 1 < setups.size())
            {
                sections.back().setup = setups[next++];
                if (setups[next]->Find("type")["val"] != "continuous"sv && m_hasLetters)
                {
                    m_isFull = true;
                    break;
                }
                sections.emplace_back();
                m_width = widthOf(*setups[next]);
            }
        }
        PutFrames(sections.back().blocks);
        sections.back().setup = sections.back().setup ? sections.back().setup : setups[next];
        return sections;
    }

    // One of the things in the body
    void ReadItem(const Xml& item, const Surroundings& around, std::vector<Block>& blocks)
    {
        if (item.Name() == "p"sv)
        {
            const size_t before = blocks.size();
            const bool hadLetters = m_hasLetters;
            ReadParagraph(item, around, blocks);
            if (hadLetters && blocks.size() > before && blocks.back().beginsPage)
            {
                // What is beside the text still belongs to this page.
                std::ranges::move(blocks.back().floats, std::back_inserter(m_frames));
                blocks.pop_back();
                PutFrames(blocks);
                m_isFull = true;
            }
        }
        else if (item.Name() == "tbl"sv)
        {
            ReadTable(item, around, blocks, m_width);
            m_hasLetters = true;
        }
        else
        {
            ReadBlocks(item, around, blocks);
        }
    }

    static std::vector<std::pair<float, float>> ReadColumns(const Xml& columns, const Frame& margins)
    {
        const auto count = static_cast<size_t>(std::clamp(ToNumber(columns["num"], 1), 1.0f, 20.0f));
        const float space = FromTwips(columns["space"], 36);
        std::vector<std::pair<float, float>> result;
        float left = margins.left;
        const bool isEqual = columns["equalWidth"] != "0"sv && columns["equalWidth"] != "false"sv;
        for (const Xml& column : isEqual ? std::span<const Xml>() : std::span(columns.Items()))
        {
            const float width = FromTwips(column["w"]);
            result.emplace_back(left, left + width);
            left += width + FromTwips(column["space"]);
        }
        const float width = (margins.Width() - space * static_cast<float>(count - 1)) / static_cast<float>(count);
        for (size_t i = 0; i < count && result.size() < count; ++i)
        {
            const float begin = margins.left + (width + space) * static_cast<float>(i);
            result.emplace_back(begin, begin + std::max(width, 1.0f));
        }
        return result;
    }

    // What is above and below the text on every page. If that is high, it leaves less space for the text. Returns where
    // that begins and ends.
    std::pair<float, float> PutBeside(PrintedPage& page, const Xml& setup, const Frame& paper, const Frame& margins,
                                      float above, float below)
    {
        std::pair<float, float> space = {margins.top, margins.bottom};
        const bool isFirstOther = IsOn(setup.Find("titlePg"));
        for (const char* const kind : {"headerReference", "footerReference"})
        {
            const auto found = std::ranges::find_if(setup.Items(), [&](const Xml& item) {
                return item.Name() == kind && item["type"] == (isFirstOther ? "first"sv : "default"sv);
            });
            if (found == setup.Items().end())
            {
                continue;
            }
            const Part& part = m_parts.emplace_back(m_archive, m_document.FileOf(*found));
            const bool isAbove = kind == "headerReference"sv;
            const bool wasFull = std::exchange(m_isFull, false);
            std::vector<Block> blocks;
            ReadBlocks(part.Root(), {part, m_usual, 0, 0}, blocks);
            m_isFull = wasFull;
            const auto lay = [&](float top) {
                Flow flow(m_typesetter, paper, margins, top, Flow::kEndless);
                flow.Put(blocks);
                return flow;
            };
            const float height = lay(0).Bottom();
            const float top = isAbove ? above : paper.bottom - below - height;
            lay(top).Draw(page, 0, 0);
            space.first = isAbove ? std::max(space.first, top + height) : space.first;
            space.second = isAbove ? space.second : std::max(std::min(space.second, top), space.first + 20);
        }
        return space;
    }

    struct Field
    {
        std::string what;
        bool isResult = false;
        bool isReplaced = false;
    };
    static constexpr int kNotBegun = INT_MIN;
    struct Numbers // of a list, for each of its levels
    {
        std::array<int, 9> values;

        Numbers() { values.fill(kNotBegun); }
    };

    const ZipFile& m_archive;
    Part m_document;
    Part m_styles;
    Part m_numbering;
    Part m_settings;
    std::deque<Part> m_parts; // headers and footers
    Part m_noteTexts;
    Theme m_theme;
    Typesetter m_typesetter;
    std::map<std::string_view, const Xml*> m_styleById;
    std::map<std::string_view, const Xml*> m_lists;
    std::map<std::string_view, const Xml*> m_abstractLists;
    std::map<const Xml*, Numbers> m_numbers;
    std::set<const Xml*> m_begunLists;
    std::string m_usualStyle;
    Format m_usual;
    std::wstring m_pages;
    Xml m_lateSetup;
    int m_version = 12;
    float m_width = 468; // of the text
    int m_notes = 0;
    int m_note = 0; // the one that is written now
    std::map<int, int> m_noteNumbers;
    uint32_t m_automatic = 0xff000000;
    std::vector<Field> m_fields;
    const Xml* m_frame = nullptr; // the place of the paragraphs that come now
    std::vector<Block> m_framed;
    std::vector<Floating> m_frames; // finished ones, which belong to the next paragraph
    bool m_hasLetters = false;      // on this page
    bool m_isFull = false;          // Everything else is on the next page.
};

} // namespace

bool IsWordFile(const ZipFile& archive) noexcept
{
    try
    {
        return archive.Find(WordReader::FindDocument(archive)) &&
               WordReader::FindDocument(archive).find("document") != std::string::npos;
    }
    CATCH_LOG();
    return false;
}

std::unique_ptr<PictureReader> OpenWordFile(const ZipFile& archive)
{
    return WordReader(archive).Read();
}

} // namespace lc
