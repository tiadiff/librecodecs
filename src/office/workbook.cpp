#include "pch.h"

#include "office/workbook.h"
#include "common/text.h"
#include "office/chart.h"
#include "office/flow.h"
#include "office/number_format.h"
#include "office/shapes.h"

#include <charconv>
#include <cmath>
#include <set>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr float kPoints = 0.75f; // of a pixel, in which Excel counts
constexpr uint32_t kBlack = 0xff000000;
constexpr uint32_t kGrid = 0xffd9d9d9;

// Of a cell, counted from 0
struct Place
{
    int row = 0;
    int column = 0;

    auto operator<=>(const Place&) const = default;
};

// Written like "AB12"
Place ToPlace(std::string_view name) noexcept
{
    Place place;
    size_t i = 0;
    for (; i < name.size() && isalpha(static_cast<uint8_t>(name[i])) && place.column < 100'000; ++i)
    {
        place.column = place.column * 26 + (toupper(name[i]) - 'A' + 1);
    }
    std::from_chars(name.data() + i, name.data() + name.size(), place.row);
    return {place.row - 1, place.column - 1};
}

struct Area
{
    Place first;
    Place last;

    bool Has(const Place& place) const noexcept
    {
        return place.row >= first.row && place.row <= last.row && place.column >= first.column &&
               place.column <= last.column;
    }
};

// Written like "A1:C5"
Area ToArea(std::string_view name) noexcept
{
    const size_t colon = name.find(':');
    const Place first = ToPlace(name.substr(0, colon));
    return {first, colon == name.npos ? first : ToPlace(name.substr(colon + 1))};
}

std::wstring NameOfColumn(int column)
{
    std::wstring name;
    for (int rest = column + 1; rest > 0; rest = (rest - 1) / 26)
    {
        name.insert(name.begin(), static_cast<wchar_t>(L'A' + (rest - 1) % 26));
    }
    return name;
}

bool IsTrue(std::string_view value, bool usual = false) noexcept
{
    return value.empty() ? usual : value == "1"sv || value == "true"sv;
}

int ToInteger(std::string_view text, int usual = 0) noexcept
{
    int number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() ? number : usual;
}

// How a cell looks
struct Look
{
    Letters letters;
    uint32_t paper = 0;
    Sides<Pen> edges;
    std::string format = "General";
    std::string_view side;
    std::string_view height; // where it is between top and bottom
    bool isWrapped = false;
    int indent = 0;
    int turned = 0; // in degrees, or 255 for letters below each other
};

struct Content
{
    const Xml* element = nullptr;
    int style = 0;
};

class WorkbookReader
{
public:
    explicit WorkbookReader(const ZipFile& archive)
        : m_archive(archive), m_book(archive, FindBook(archive)),
          m_styles(archive, m_book.FileOfType("/styles"), kMostElements),
          m_texts(archive, m_book.FileOfType("/sharedStrings"), kMostElements), m_sheet(archive, ""),
          m_drawingPart(archive, ""), m_theme(Part(archive, m_book.FileOfType("/theme")))
    {
        for (const Xml& entry : m_styles.Root().Find("numFmts").Items())
        {
            m_formats[ToInteger(entry["numFmtId"])] = ToUtf8(FromXml(entry["formatCode"]));
        }
        m_isFrom1904 = IsTrue(m_book.Root().Find("workbookPr")["date1904"]);
        const std::vector<Xml>& fonts = m_styles.Root().Find("fonts").Items();
        m_usual.font = L"Calibri";
        m_usual.size = 11;
        if (!fonts.empty())
        {
            ReadLetters(fonts[0], m_usual);
        }
        // Columns are as wide as so many digits.
        m_digit = std::max(std::round(m_typesetter.WidthOf(L"0", m_usual) / kPoints), 1.0f);
    }

    static std::string FindBook(const ZipFile& archive)
    {
        const std::string name = Part::FindMain(archive);
        return archive.Find(name) ? name : "xl/workbook.xml";
    }

    std::unique_ptr<PrintedPage> Read()
    {
        OpenSheet();
        ReadCells();
        ReadTables();
        FindSizes();

        FindDrawings();

        const float left = m_hasTitles ? kTitleWidth : 0;
        const float top = m_hasTitles ? kTitleHeight : 0;
        // A small table becomes larger, and only the beginning of a large one is seen. Charts need more space.
        constexpr float kNarrowest = 210;
        constexpr float kWidest = 560;
        constexpr float kWidestWithDrawings = 800;
        D2D1_POINT_2F end = {EndOf(m_columns), EndOf(m_rows)};
        for (const Drawing& drawing : m_drawings)
        {
            constexpr float kMore = 6;
            end = {std::max(end.x, drawing.frame.right + kMore), std::max(end.y, drawing.frame.bottom + kMore)};
        }
        const float width = std::clamp(left + end.x, kNarrowest, m_drawings.empty() ? kWidest : kWidestWithDrawings);
        const float height = std::clamp(top + end.y, width * 0.55f, width);
        auto page = std::make_unique<PrintedPage>(width, height);
        m_visible = {0, 0, width - left, height - top};
        const auto moved = D2D1::Matrix3x2F::Translation(left, top);
        page->Turn(moved);
        DrawPaper(*page);
        DrawEdges(*page);
        DrawCells(*page);
        DrawDrawings(*page);
        page->Turn(D2D1::Matrix3x2F::Identity());
        if (m_hasTitles)
        {
            DrawTitles(*page, width, height);
        }
        return page;
    }

private:
    static constexpr size_t kMostElements = 400'000;
    static constexpr int kMostRows = 200; // that could be seen
    static constexpr int kMostColumns = 100;
    static constexpr float kTitleWidth = 22; // of the numbers at the left, and of the letters above
    static constexpr float kTitleHeight = 13;

    struct Drawing
    {
        const Xml* anchor = nullptr;
        Frame frame;
    };

    // --- What is in the file -----------------------------------------------------------------------------------------

    // The one that was open when somebody stored it
    void OpenSheet()
    {
        const std::vector<Xml>& sheets = m_book.Root().Find("sheets").Items();
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, sheets.empty());
        const auto active = static_cast<size_t>(
            std::max(ToInteger(m_book.Root().Find("bookViews").Find("workbookView")["activeTab"]), 0));
        const auto isSeen = [](const Xml& sheet) { return sheet["state"].empty() || sheet["state"] == "visible"sv; };
        std::vector<const Xml*> order;
        if (active < sheets.size() && isSeen(sheets[active]))
        {
            order.push_back(&sheets[active]);
        }
        for (const Xml& sheet : sheets)
        {
            if (isSeen(sheet))
            {
                order.push_back(&sheet);
            }
        }
        for (const Xml* const sheet : order)
        {
            // If there is nothing in it, another one has to do.
            Part part(m_archive, m_book.FileOf(*sheet), kMostElements);
            const bool hasCells = !part.Root().Find("sheetData").Items().empty();
            const bool isWorthIt = hasCells || part.Text().find("<drawing ") != std::string_view::npos;
            if (m_sheet.Root().IsNothing() || isWorthIt)
            {
                m_sheet = std::move(part);
            }
            if (isWorthIt)
            {
                break;
            }
        }
        const Xml& view = m_sheet.Root().Find("sheetViews").Find("sheetView");
        m_hasGrid = IsTrue(view["showGridLines"], true);
        m_hasTitles = IsTrue(view["showRowColHeaders"], true);
    }

    // If a table is very long, what comes behind it was left out.
    const Xml& FindBehind(const char* name)
    {
        const Xml& found = m_sheet.Root().Find(name);
        if (!found.IsNothing())
        {
            return found;
        }
        const std::string_view text = m_sheet.Text();
        const size_t place = text.rfind("<" + std::string(name));
        return place == text.npos ? found : m_late.emplace_back(Xml::Parse(text.substr(place), 20'000));
    }

    void ReadCells()
    {
        for (const Xml& area : FindBehind("mergeCells").Items())
        {
            const Area merged = ToArea(area["ref"]);
            if (merged.first.row < kMostRows && merged.first.column < kMostColumns)
            {
                m_merged.push_back(merged);
            }
        }
        int nextRow = 0;
        for (const Xml& row : m_sheet.Root().Find("sheetData").Items())
        {
            const int index = row["r"].empty() ? nextRow : ToInteger(row["r"]) - 1;
            nextRow = index + 1;
            if (index < 0 || index >= kMostRows)
            {
                if (index >= kMostRows)
                {
                    break;
                }
                continue;
            }
            m_rowElements[index] = &row;
            int nextColumn = 0;
            for (const Xml& cell : row.Items())
            {
                const int column = cell["r"].empty() ? nextColumn : ToPlace(cell["r"]).column;
                nextColumn = column + 1;
                if (column < 0 || column >= kMostColumns)
                {
                    continue;
                }
                const int style = ToInteger(cell["s"]);
                m_cells[{index, column}] = {&cell, style};
                const bool hasValue = !cell.Find("v").IsNothing() || !cell.Find("is").IsNothing();
                if (hasValue || HasPaperOrEdges(style))
                {
                    m_last.row = std::max(m_last.row, index);
                    m_last.column = std::max(m_last.column, column);
                }
            }
        }
        for (const Area& area : m_merged)
        {
            if (m_cells.contains(area.first))
            {
                m_last.row = std::max(m_last.row, std::min(area.last.row, kMostRows - 1));
                m_last.column = std::max(m_last.column, std::min(area.last.column, kMostColumns - 1));
            }
        }
    }

    bool HasPaperOrEdges(int style)
    {
        const Look& look = LookOf(style);
        return look.paper != 0 || std::ranges::any_of(look.edges, [](const Pen& pen) { return !pen.IsNothing(); });
    }

    // --- Styles ------------------------------------------------------------------------------------------------------

    uint32_t ReadColor(const Xml& color, uint32_t usual = 0) const
    {
        if (color.IsNothing() || IsTrue(color["auto"]))
        {
            return usual;
        }
        uint32_t result = usual;
        if (!color["rgb"].empty())
        {
            const std::string_view text = color["rgb"];
            result = ToColor(text.substr(text.size() > 6 ? text.size() - 6 : 0));
        }
        else if (!color["theme"].empty())
        {
            constexpr const char* kThemeColors[] = {"lt1",     "dk1",     "lt2",     "dk2",     "accent1", "accent2",
                                                    "accent3", "accent4", "accent5", "accent6", "hlink",   "folHlink"};
            const auto index = static_cast<size_t>(std::clamp(ToInteger(color["theme"]), 0, 11));
            result = m_theme.ColorOf(kThemeColors[index]);
        }
        else if (!color["indexed"].empty())
        {
            result = ColorOfPalette(ToInteger(color["indexed"]), usual);
        }
        return ChangeTint(result, ToNumber(color["tint"]));
    }

    uint32_t ColorOfPalette(int index, uint32_t usual) const
    {
        constexpr std::array<uint32_t, 56> kPalette = {
            0x000000, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0xff00ff, 0x00ffff, 0x800000, 0x008000,
            0x000080, 0x808000, 0x800080, 0x008080, 0xc0c0c0, 0x808080, 0x9999ff, 0x993366, 0xffffcc, 0xccffff,
            0x660066, 0xff8080, 0x0066cc, 0xccccff, 0x000080, 0xff00ff, 0xffff00, 0x00ffff, 0x800080, 0x800000,
            0x008080, 0x0000ff, 0x00ccff, 0xccffff, 0xccffcc, 0xffff99, 0x99ccff, 0xff99cc, 0xcc99ff, 0xffcc99,
            0x3366ff, 0x33cccc, 0x99cc00, 0xffcc00, 0xff9900, 0xff6600, 0x666699, 0x969696, 0x003366, 0x339966,
            0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333,
        };
        const std::vector<Xml>& own = m_styles.Root().Find("colors").Find("indexedColors").Items();
        if (index >= 0 && static_cast<size_t>(index) < own.size())
        {
            const std::string_view text = own[static_cast<size_t>(index)]["rgb"];
            return ToColor(text.substr(text.size() > 6 ? text.size() - 6 : 0));
        }
        // The first eight colours are there twice.
        const int place = index < 8 ? index : index - 8;
        return place >= 0 && place < static_cast<int>(kPalette.size())
                   ? kPalette[static_cast<size_t>(place)] | 0xff000000
                   : usual;
    }

    static uint32_t ChangeTint(uint32_t color, float tint) noexcept
    {
        uint32_t result = color & 0xff000000;
        for (const int shift : {0, 8, 16})
        {
            const auto channel = static_cast<float>(color >> shift & 255);
            const float changed = tint < 0 ? channel * (1 + tint) : channel + (255 - channel) * tint;
            result |= static_cast<uint32_t>(std::clamp(changed, 0.0f, 255.0f) + 0.5f) << shift;
        }
        return result;
    }

    void ReadLetters(const Xml& font, Letters& letters) const
    {
        const auto isOn = [&](const char* name) {
            return !font.Find(name).IsNothing() && IsTrue(font.Find(name)["val"], true);
        };
        const Xml& name = font.Find("name").IsNothing() ? font.Find("rFont") : font.Find("name");
        letters.font = name["val"].empty() ? letters.font : FromXml(name["val"]);
        letters.size = ToNumber(font.Find("sz")["val"], letters.size);
        letters.isBold = isOn("b");
        letters.isItalic = isOn("i");
        letters.isStruck = isOn("strike");
        letters.isUnderlined = !font.Find("u").IsNothing() && font.Find("u")["val"] != "none"sv;
        letters.color = ReadColor(font.Find("color"), kBlack);
        const std::string_view raised = font.Find("vertAlign")["val"];
        letters.raised = raised == "superscript"sv ? 0.33f : raised == "subscript"sv ? -0.14f : 0;
        letters.smaller = letters.raised != 0 ? 0.65f : 1;
    }

    uint32_t ReadPaper(const Xml& fill) const
    {
        const Xml& pattern = fill.Find("patternFill");
        const std::string_view kind = pattern["patternType"];
        if (pattern.IsNothing())
        {
            const std::vector<Xml>& stops = fill.Find("gradientFill").Items();
            return stops.empty() ? 0 : ReadColor(stops[0].Find("color"));
        }
        if (kind.empty() || kind == "none"sv)
        {
            return 0;
        }
        const uint32_t ink = ReadColor(pattern.Find("fgColor"), kBlack);
        if (kind == "solid"sv)
        {
            return ink;
        }
        // Dots and lines look like a colour in between.
        constexpr std::pair<std::string_view, float> kShares[] = {{"gray125", 0.125f},
                                                                  {"gray0625", 0.0625f},
                                                                  {"lightGray", 0.25f},
                                                                  {"mediumGray", 0.5f},
                                                                  {"darkGray", 0.75f}};
        const auto found = std::ranges::find(kShares, kind, &std::pair<std::string_view, float>::first);
        const float share = found != std::end(kShares) ? found->second : 0.3f;
        const uint32_t paper = ReadColor(pattern.Find("bgColor"), 0xffffffff);
        uint32_t result = 0xff000000;
        for (const int shift : {0, 8, 16})
        {
            const float mixed =
                static_cast<float>(paper >> shift & 255) * (1 - share) + static_cast<float>(ink >> shift & 255) * share;
            result |= static_cast<uint32_t>(mixed + 0.5f) << shift;
        }
        return result;
    }

    Pen ReadEdge(const Xml& edge) const
    {
        const std::string_view style = edge["style"];
        if (style.empty() || style == "none"sv)
        {
            return {};
        }
        const bool isThick = style == "thick"sv || style == "double"sv;
        const bool isMedium = style.starts_with("medium"sv) || style == "slantDashDot"sv;
        const bool isBroken = style.find("ash"sv) != style.npos;
        return {.color = ReadColor(edge.Find("color"), kBlack),
                .width = isThick             ? 2.0f
                         : isMedium          ? 1.5f
                         : style == "hair"sv ? 0.4f
                                             : 0.75f,
                .dashes = isBroken              ? Pen::Dashes::Dashes
                          : style == "dotted"sv ? Pen::Dashes::Dots
                                                : Pen::Dashes::None};
    }

    const Look& LookOf(int style)
    {
        const auto known = m_looks.find(style);
        if (known != m_looks.end())
        {
            return known->second;
        }
        Look look{.letters = m_usual};
        const Xml& root = m_styles.Root();
        const auto entryOf = [&](const char* list, std::string_view index) -> const Xml& {
            static const Xml kNothing;
            const std::vector<Xml>& items = root.Find(list).Items();
            const int number = ToInteger(index, -1);
            return number >= 0 && static_cast<size_t>(number) < items.size() ? items[static_cast<size_t>(number)]
                                                                             : kNothing;
        };
        const std::vector<Xml>& formats = root.Find("cellXfs").Items();
        if (style >= 0 && static_cast<size_t>(style) < formats.size())
        {
            const Xml& format = formats[static_cast<size_t>(style)];
            const Xml& font = entryOf("fonts", format["fontId"]);
            if (!font.IsNothing())
            {
                ReadLetters(font, look.letters);
            }
            look.paper = ReadPaper(entryOf("fills", format["fillId"]));
            const Xml& border = entryOf("borders", format["borderId"]);
            constexpr const char* kSides[] = {"left", "top", "right", "bottom"};
            for (size_t side = 0; side < 4; ++side)
            {
                look.edges[side] = ReadEdge(border.Find(kSides[side]));
            }
            const int number = ToInteger(format["numFmtId"]);
            const auto own = m_formats.find(number);
            look.format = own != m_formats.end() ? own->second : std::string(UsualNumberFormat(number));
            const Xml& alignment = format.Find("alignment");
            look.side = alignment["horizontal"];
            look.height = alignment["vertical"];
            look.isWrapped = IsTrue(alignment["wrapText"]) || look.height == "justify"sv;
            look.indent = std::clamp(ToInteger(alignment["indent"]), 0, 50);
            look.turned = ToInteger(alignment["textRotation"]);
        }
        return m_looks.emplace(style, std::move(look)).first->second;
    }

    // --- Tables with a style of their own
    // ------------------------------------------------------------------------------

    struct StyledTable
    {
        Area area;
        uint32_t color = 0;
        bool hasTitles = true;
        bool isStrong = false; // whether the titles are on a dark background
        bool hasStripes = true;
        bool isColored = false; // also where there are no stripes
    };

    void ReadTables()
    {
        for (const Xml& reference : FindBehind("tableParts").Items())
        {
            const Part part(m_archive, m_sheet.FileOf(reference));
            const Xml& table = part.Root();
            const Xml& about = table.Find("tableStyleInfo");
            std::string_view name = about["name"];
            constexpr std::string_view kBegin = "TableStyle";
            if (table.IsNothing() || !name.starts_with(kBegin))
            {
                continue;
            }
            name.remove_prefix(kBegin.size());
            const size_t digits = name.find_first_of("0123456789");
            const int number = ToInteger(name.substr(std::min(digits, name.size())), 1);
            const int accent = (number - 1) % 7;
            const uint32_t color =
                accent == 0 ? kBlack : m_theme.ColorOf("accent" + std::string(1, static_cast<char>('0' + accent)));
            m_tables.push_back({.area = ToArea(table["ref"]),
                                .color = color,
                                .hasTitles = table["headerRowCount"] != "0"sv,
                                .isStrong = !name.starts_with("Light"sv) || (number > 7 && number < 15),
                                .hasStripes = IsTrue(about["showRowStripes"]),
                                .isColored = name.starts_with("Medium"sv) && number > 7 && number < 15});
        }
    }

    // What such a table changes in a cell that says nothing about it
    void ApplyTables(const Place& place, Look& look) const
    {
        for (const StyledTable& table : m_tables)
        {
            if (!table.area.Has(place))
            {
                continue;
            }
            const int row = place.row - table.area.first.row;
            if (table.hasTitles && row == 0)
            {
                look.paper = look.paper != 0 ? look.paper : table.isStrong ? table.color : 0;
                look.letters.isBold = true;
                look.letters.color = table.isStrong && look.letters.color == kBlack ? 0xffffffff : look.letters.color;
                look.edges[3] = look.edges[3].IsNothing() ? Pen{table.color, 0.75f} : look.edges[3];
                continue;
            }
            const bool isStripe = table.hasStripes && (row - (table.hasTitles ? 1 : 0)) % 2 == 0;
            const float tint = isStripe ? (table.isColored ? 0.6f : 0.8f) : 0.8f;
            const bool isColored = isStripe || table.isColored;
            look.paper = look.paper != 0 ? look.paper : isColored ? ChangeTint(table.color, tint) : 0;
            if (place.row == table.area.last.row)
            {
                look.edges[3] = look.edges[3].IsNothing() ? Pen{table.color, 0.75f} : look.edges[3];
            }
        }
    }

    Look FinalLook(const Place& place, int style)
    {
        Look look = LookOf(style);
        ApplyTables(place, look);
        return look;
    }

    // --- Where everything is
    // -------------------------------------------------------------------------------------------

    static float EndOf(const std::vector<float>& places) noexcept { return places.empty() ? 0 : places.back(); }

    void FindSizes()
    {
        const Xml& usual = m_sheet.Root().Find("sheetFormatPr");
        const auto toWidth = [&](float digits) {
            return std::trunc((256 * digits + std::trunc(128 / m_digit)) / 256 * m_digit) * kPoints;
        };
        constexpr float kUsualDigits = 9.140625f; // with the space around them
        const float usualWidth = toWidth(ToNumber(usual["defaultColWidth"], kUsualDigits));
        std::array<float, kMostColumns> widths{};
        widths.fill(usualWidth);
        for (const Xml& column : m_sheet.Root().Find("cols").Items())
        {
            const int first = std::max(ToInteger(column["min"]) - 1, 0);
            const int last = std::min(ToInteger(column["max"]), kMostColumns);
            for (int i = first; i < last; ++i)
            {
                const bool isHidden = IsTrue(column["hidden"]);
                widths[static_cast<size_t>(i)] = isHidden                  ? 0
                                                 : column["width"].empty() ? usualWidth
                                                                           : toWidth(ToNumber(column["width"]));
            }
        }
        // Some more than there are, so that a small table is not cut off.
        constexpr int kMore = 1;
        m_columns = {0};
        for (int i = 0; i <= std::min(m_last.column + kMore, kMostColumns - 1); ++i)
        {
            m_columns.push_back(m_columns.back() + widths[static_cast<size_t>(i)]);
        }

        const float usualHeight = std::max(ToNumber(usual["defaultRowHeight"], 15), 1.0f);
        m_rows = {0};
        constexpr float kEnough = 1200; // Nobody sees what is below.
        for (int i = 0; i <= std::min(m_last.row + kMore, kMostRows - 1) && m_rows.back() < kEnough; ++i)
        {
            const auto found = m_rowElements.find(i);
            const Xml* const row = found != m_rowElements.end() ? found->second : nullptr;
            float height = usualHeight;
            if (row && IsTrue((*row)["hidden"]))
            {
                height = 0;
            }
            else if (row && !(*row)["ht"].empty())
            {
                height = ToNumber((*row)["ht"]);
            }
            else if (row)
            {
                height = std::max(height, NeededHeight(i));
            }
            m_rows.push_back(m_rows.back() + height);
        }
    }

    // Programs that do not know how high letters are leave it to Excel.
    float NeededHeight(int row)
    {
        float height = 0;
        for (auto cell = m_cells.lower_bound({row, 0}); cell != m_cells.end() && cell->first.row == row; ++cell)
        {
            const Look& look = LookOf(cell->second.style);
            if (cell->first.column + 1 >= static_cast<int>(m_columns.size()) || FindMerged(cell->first))
            {
                continue;
            }
            float needed = m_typesetter.HeightOf(look.letters) + 0.5f;
            if (look.isWrapped)
            {
                const auto column = static_cast<size_t>(cell->first.column);
                const Paragraph paragraph = MakeParagraph(*cell->second.element, look);
                needed = 0;
                for (const Line& line :
                     m_typesetter.Set(paragraph, m_columns[column + 1] - m_columns[column] - 2 * kEdge))
                {
                    needed += line.height;
                }
            }
            height = std::max(height, needed);
        }
        constexpr float kHighest = 409;
        return std::min(height, kHighest);
    }

    const Area* FindMerged(const Place& place) const noexcept
    {
        const auto found = std::ranges::find_if(m_merged, [&](const Area& area) { return area.Has(place); });
        return found != m_merged.end() ? &*found : nullptr;
    }

    Frame FrameOf(const Area& area) const noexcept
    {
        const auto at = [](const std::vector<float>& places, int index) {
            return places[static_cast<size_t>(std::clamp<int>(index, 0, static_cast<int>(places.size()) - 1))];
        };
        return {at(m_columns, area.first.column), at(m_rows, area.first.row), at(m_columns, area.last.column + 1),
                at(m_rows, area.last.row + 1)};
    }

    bool IsVisible(const Frame& frame) const noexcept
    {
        return frame.left < m_visible.right && frame.top < m_visible.bottom && frame.Width() > 0 && frame.Height() > 0;
    }

    // --- Letters
    // -------------------------------------------------------------------------------------------------------

    static constexpr float kEdge = 2; // between a line and the letters

    // A text with several looks
    void AddPieces(const Xml& text, const Letters& letters, Paragraph& paragraph) const
    {
        const auto add = [&](const Xml& part, const Letters& look) {
            std::wstring content = FromXml(part.WholeText());
            std::erase(content, L'\r');
            paragraph.pieces.push_back({.text = std::move(content), .letters = look});
        };
        for (const Xml& item : text.Items())
        {
            if (item.Name() == "t"sv)
            {
                add(item, letters);
            }
            else if (item.Name() == "r"sv)
            {
                Letters look = letters;
                if (!item.Find("rPr").IsNothing())
                {
                    ReadLetters(item.Find("rPr"), look);
                }
                add(item.Find("t"), look);
            }
        }
    }

    // What is in a cell, in the way in which it is seen
    Paragraph MakeParagraph(const Xml& cell, const Look& look, float width = 0)
    {
        Paragraph paragraph{.end = look.letters, .isWrapped = look.isWrapped};
        const std::string_view kind = cell["t"];
        const std::string_view value = cell.Find("v").Text();
        m_isNumber = false;
        m_isMiddle = false;
        if (kind == "s"sv)
        {
            const std::vector<Xml>& texts = m_texts.Root().Items();
            const int index = ToInteger(value, -1);
            if (index >= 0 && static_cast<size_t>(index) < texts.size())
            {
                AddPieces(texts[static_cast<size_t>(index)], look.letters, paragraph);
            }
            return paragraph;
        }
        if (kind == "inlineStr"sv)
        {
            AddPieces(cell.Find("is"), look.letters, paragraph);
            return paragraph;
        }
        std::wstring text;
        Letters letters = look.letters;
        if (kind == "str"sv || kind == "e"sv || kind == "d"sv)
        {
            text = FromXml(value);
            m_isMiddle = kind == "e"sv;
        }
        else if (kind == "b"sv)
        {
            text = value == "1"sv ? L"TRUE" : L"FALSE";
            m_isMiddle = true;
        }
        else if (!value.empty())
        {
            double number = 0;
            std::from_chars(value.data(), value.data() + value.size(), number);
            m_isNumber = true;
            if (look.format == "General"sv || look.format.empty() || look.format == "@"sv)
            {
                // As many digits as there is space for
                int digits = 11;
                text = WriteGeneral(number, digits, m_signs);
                while (width > 0 && digits > 2 && text.find_first_of(L".,E") != text.npos &&
                       m_typesetter.WidthOf(text, letters) > width)
                {
                    text = WriteGeneral(number, --digits, m_signs);
                }
            }
            else
            {
                WrittenNumber written = WriteNumber(number, look.format, m_signs, m_isFrom1904);
                text = std::move(written.text);
                letters.color = written.color != 0 ? written.color : letters.color;
            }
            const float needed = width > 0 && !text.empty() ? m_typesetter.WidthOf(text, letters) : 0;
            if (needed > width + 2 * kEdge)
            {
                const float mark = std::max(m_typesetter.WidthOf(L"#", letters), 1.0f);
                text = std::wstring(static_cast<size_t>(std::clamp(width / mark, 1.0f, 200.0f)), L'#');
            }
        }
        if (!text.empty())
        {
            paragraph.pieces.push_back({.text = std::move(text), .letters = letters});
        }
        return paragraph;
    }

    bool IsEmpty(const Place& place) const
    {
        const auto cell = m_cells.find(place);
        return cell == m_cells.end() ||
               (cell->second.element->Find("v").Text().empty() && cell->second.element->Find("is").IsNothing());
    }

    void DrawCells(PrintedPage& page)
    {
        for (const auto& [place, content] : m_cells)
        {
            const Area* const merged = FindMerged(place);
            const Frame frame = FrameOf(merged ? *merged : Area{place, place});
            if ((merged && merged->first != place) || !IsVisible(frame) || IsEmpty(place))
            {
                continue;
            }
            const Look look = FinalLook(place, content.style);
            const bool isTurned = look.turned != 0 && look.turned != 255;
            Paragraph paragraph = MakeParagraph(*content.element, look, isTurned ? 0 : frame.Width() - 2 * kEdge);
            const bool isNumber = m_isNumber;
            const std::string_view side = look.side;
            paragraph.side = side == "center"sv || side == "centerContinuous"sv || (m_isMiddle && side.empty())
                                 ? Side::Middle
                             : side == "right"sv || (isNumber && (side.empty() || side == "general"sv)) ? Side::Right
                                                                                                        : Side::Left;
            const float indent = static_cast<float>(look.indent) * 6.75f;
            DrawLetters(page, paragraph, look, place, frame, indent, isNumber);
        }
        page.LookThrough(std::nullopt);
    }

    void DrawLetters(PrintedPage& page, const Paragraph& paragraph, const Look& look, const Place& place,
                     const Frame& frame, float indent, bool isNumber)
    {
        const bool isTurned = look.turned != 0 && look.turned != 255;
        const float width = isTurned ? frame.Height() : frame.Width();
        const float space = std::max(width - 2 * kEdge - indent, 1.0f);
        const std::vector<Line> lines = m_typesetter.Set(paragraph, space);
        float height = 0;
        float widest = 0;
        for (const Line& line : lines)
        {
            height += line.height;
            widest = std::max(widest, line.width);
        }
        // Long texts go on above the next cells, if there is nothing in them.
        Frame window = frame;
        if (!look.isWrapped && !isNumber && !isTurned && widest > space)
        {
            const float more = widest - space;
            const float right = paragraph.side == Side::Left ? more : paragraph.side == Side::Middle ? more / 2 : 0;
            const float left = more - right;
            for (int next = place.column + 1;
                 window.right < frame.right + right + kEdge && next + 1 < static_cast<int>(m_columns.size()) &&
                 IsEmpty({place.row, next});
                 ++next)
            {
                window.right = m_columns[static_cast<size_t>(next) + 1];
            }
            for (int next = place.column - 1;
                 window.left > frame.left - left && next >= 0 && IsEmpty({place.row, next}); --next)
            {
                window.left = m_columns[static_cast<size_t>(next)];
            }
            const bool isAtEnd = place.column + 2 >= static_cast<int>(m_columns.size());
            window.right = isAtEnd ? m_visible.right : window.right;
        }
        page.LookThrough(window);
        const float across = isTurned ? frame.Width() : frame.Height();
        const float unused = across - height;
        const float down = look.height == "top"sv                                    ? 1
                           : look.height == "center"sv || look.height == "justify"sv ? unused / 2
                                                                                     : unused - 1;
        const auto outside = page.Turned();
        float left = frame.left;
        float top = frame.top;
        if (isTurned)
        {
            // 1 to 90 degrees go up, and 91 to 180 down.
            const D2D1_POINT_2F middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
            const float angle =
                look.turned <= 90 ? -static_cast<float>(look.turned) : static_cast<float>(look.turned) - 90;
            page.Turn(D2D1::Matrix3x2F::Rotation(angle, middle) * *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
            page.LookThrough(std::nullopt);
            left = middle.x - width / 2;
            top = middle.y - across / 2;
        }
        const float begin = left + kEdge + (paragraph.side == Side::Left ? indent : 0);
        float y = top + (look.isWrapped && unused < 0 ? 0 : down);
        for (const Line& line : lines)
        {
            Typesetter::Draw(page, line, begin, y);
            y += line.height;
        }
        page.Turn(outside);
    }

    // --- Everything else
    // -----------------------------------------------------------------------------------------------

    void DrawPaper(PrintedPage& page)
    {
        if (m_hasGrid)
        {
            const Pen pen = {kGrid, 0.5f};
            for (float x = 0, i = 1; x <= m_visible.right; ++i)
            {
                x = PlaceOf(m_columns, static_cast<size_t>(i));
                page.DrawLine({x, 0}, {x, m_visible.bottom}, pen);
            }
            for (float y = 0, i = 1; y <= m_visible.bottom; ++i)
            {
                y = PlaceOf(m_rows, static_cast<size_t>(i));
                page.DrawLine({0, y}, {m_visible.right, y}, pen);
            }
        }
        std::set<Place> done;
        for (const auto& [place, content] : m_cells)
        {
            const Area* const merged = FindMerged(place);
            if (merged && !done.insert(merged->first).second)
            {
                continue;
            }
            const Frame frame = FrameOf(merged ? *merged : Area{place, place});
            const uint32_t paper = FinalLook(place, content.style).paper;
            if (IsVisible(frame) && (paper != 0 || merged))
            {
                page.Fill(frame, paper != 0 ? paper : 0xffffffff);
            }
        }
    }

    // Behind the last one that somebody uses, all are like the last one.
    static float PlaceOf(const std::vector<float>& places, size_t index) noexcept
    {
        if (index < places.size())
        {
            return places[index];
        }
        const float last = places.size() > 1 ? places.back() - places[places.size() - 2] : 0;
        return places.back() + std::max(last, 12.0f) * static_cast<float>(index + 1 - places.size());
    }

    void DrawEdges(PrintedPage& page)
    {
        for (const auto& [place, content] : m_cells)
        {
            const Frame frame = FrameOf({place, place});
            if (!IsVisible(frame))
            {
                continue;
            }
            const Area* const merged = FindMerged(place);
            const Look look = FinalLook(place, content.style);
            const auto [left, top, right, bottom] = frame;
            const auto isInside = [&](bool isAtEdge) { return merged && !isAtEdge; };
            if (!isInside(!merged || place.column == merged->first.column))
            {
                page.DrawLine({left, top}, {left, bottom}, look.edges[0]);
            }
            if (!isInside(!merged || place.row == merged->first.row))
            {
                page.DrawLine({left, top}, {right, top}, look.edges[1]);
            }
            if (!isInside(!merged || place.column == merged->last.column))
            {
                page.DrawLine({right, top}, {right, bottom}, look.edges[2]);
            }
            if (!isInside(!merged || place.row == merged->last.row))
            {
                page.DrawLine({left, bottom}, {right, bottom}, look.edges[3]);
            }
        }
    }

    // Pictures, shapes and charts, which are above the cells
    void FindDrawings()
    {
        m_drawingPart = Part(m_archive, m_sheet.FileOf(FindBehind("drawing")), kMostElements);
        for (const Xml& anchor : m_drawingPart.Root().Items())
        {
            const auto readPlace = [&](const Xml& corner) {
                const auto offset = [&](const char* element) { return FromUnits(corner.Find(element).Text()); };
                const auto index = [&](const char* element) {
                    return static_cast<size_t>(std::clamp(ToInteger(corner.Find(element).Text()), 0, 10'000));
                };
                return D2D1_POINT_2F{PlaceOf(m_columns, index("col")) + offset("colOff"),
                                     PlaceOf(m_rows, index("row")) + offset("rowOff")};
            };
            const Xml& size = anchor.Find("ext");
            const Xml& absolute = anchor.Find("pos");
            const D2D1_POINT_2F first = absolute.IsNothing()
                                            ? readPlace(anchor.Find("from"))
                                            : D2D1_POINT_2F{FromUnits(absolute["x"]), FromUnits(absolute["y"])};
            const D2D1_POINT_2F last =
                size.IsNothing() ? readPlace(anchor.Find("to"))
                                 : D2D1_POINT_2F{first.x + FromUnits(size["cx"]), first.y + FromUnits(size["cy"])};
            m_drawings.push_back({&anchor, {first.x, first.y, last.x, last.y}});
        }
    }

    void DrawDrawings(PrintedPage& page)
    {
        const Artist artist = {m_archive, m_drawingPart, m_theme};
        for (const auto& [anchor, frame] : m_drawings)
        {
            if (IsVisible(frame))
            {
                DrawDrawing(page, *anchor, artist, frame);
            }
        }
    }

    void DrawDrawing(PrintedPage& page, const Xml& anchor, const Artist& artist, const Frame& frame)
    {
        for (const Xml& item : anchor.Items())
        {
            const std::string_view name = item.Name();
            if (name == "pic"sv)
            {
                DrawPicture(page, item, artist, frame);
            }
            else if (name == "graphicFrame"sv)
            {
                DrawChart(page, item.Find("graphic").Find("graphicData"), artist, m_typesetter, frame);
            }
            else if (name == "sp"sv || name == "cxnSp"sv)
            {
                Shape shape = ReadShape(item.Find("spPr"), item.Find("style"), artist, frame);
                page.Fill(shape.outline, shape.paint, frame);
                page.Draw(shape.outline, shape.pen);
                DrawShapeText(page, item.Find("txBody"), artist, frame, item.Find("style"));
            }
            else if (name == "AlternateContent"sv)
            {
                DrawDrawing(page, item.Find("Choice"), artist, frame);
            }
        }
    }

    void DrawShapeText(PrintedPage& page, const Xml& body, const Artist& artist, const Frame& frame, const Xml& style)
    {
        std::vector<Paragraph> paragraphs;
        float height = 0;
        for (const Xml& paragraph : body.Items())
        {
            if (paragraph.Name() != "p"sv)
            {
                continue;
            }
            Letters letters = {.font = m_theme.Font(false), .size = 11, .color = kBlack};
            const uint32_t usual = lc::ReadColor(style.Find("fontRef"), artist.theme);
            letters.color = usual != 0 ? usual : letters.color;
            Paragraph made{.end = letters};
            const std::string_view side = paragraph.Find("pPr")["algn"];
            made.side = side == "ctr"sv ? Side::Middle : side == "r"sv ? Side::Right : Side::Left;
            for (const Xml& run : paragraph.Items())
            {
                if (run.Name() != "r"sv)
                {
                    continue;
                }
                const Xml& look = run.Find("rPr");
                Letters own = letters;
                own.size = ToNumber(look["sz"], letters.size * 100) / 100;
                own.isBold = IsTrue(look["b"]);
                own.isItalic = IsTrue(look["i"]);
                const uint32_t color = lc::ReadColor(look.Find("solidFill"), artist.theme);
                own.color = color != 0 ? color : letters.color;
                made.pieces.push_back({.text = FromXml(run.Find("t").WholeText()), .letters = own});
            }
            paragraphs.push_back(std::move(made));
        }
        const float width = std::max(frame.Width() - 14.4f, 1.0f);
        std::vector<Line> lines;
        for (const Paragraph& paragraph : paragraphs)
        {
            std::ranges::move(m_typesetter.Set(paragraph, width), std::back_inserter(lines));
        }
        std::ranges::for_each(lines, [&](const Line& line) { height += line.height; });
        const std::string_view anchor = body.Find("bodyPr")["anchor"];
        const float unused = std::max(frame.Height() - 7.2f - height, 0.0f);
        float y = frame.top + 3.6f + (anchor == "ctr"sv ? unused / 2 : anchor == "b"sv ? unused : 0);
        for (const Line& line : lines)
        {
            Typesetter::Draw(page, line, frame.left + 7.2f, y);
            y += line.height;
        }
    }

    // The letters above and the numbers beside, as Excel shows them
    void DrawTitles(PrintedPage& page, float width, float height)
    {
        constexpr uint32_t kPaper = 0xfff2f2f2;
        constexpr uint32_t kInk = 0xff5f5f5f;
        const Pen pen = {0xffbfbfbf, 0.5f};
        page.Fill({0, 0, width, kTitleHeight}, kPaper);
        page.Fill({0, 0, kTitleWidth, height}, kPaper);
        const Letters letters = {.font = L"Calibri", .size = 8.5f, .color = kInk};
        const auto write = [&](const std::wstring& text, const Frame& frame) {
            Paragraph paragraph{.pieces = {{.text = text, .letters = letters}},
                                .end = letters,
                                .side = Side::Middle,
                                .isWrapped = false};
            const std::vector<Line> lines = m_typesetter.Set(paragraph, frame.Width());
            page.LookThrough(frame);
            Typesetter::Draw(page, lines[0], frame.left, frame.top + (frame.Height() - lines[0].height) / 2);
            page.LookThrough(std::nullopt);
        };
        for (size_t i = 0; PlaceOf(m_columns, i) + kTitleWidth < width; ++i)
        {
            const Frame frame = {kTitleWidth + PlaceOf(m_columns, i), 0, kTitleWidth + PlaceOf(m_columns, i + 1),
                                 kTitleHeight};
            if (frame.Width() > 1)
            {
                write(NameOfColumn(static_cast<int>(i)), frame);
                page.DrawLine({frame.right, 0}, {frame.right, kTitleHeight}, pen);
            }
        }
        for (size_t i = 0; PlaceOf(m_rows, i) + kTitleHeight < height; ++i)
        {
            const Frame frame = {0, kTitleHeight + PlaceOf(m_rows, i), kTitleWidth,
                                 kTitleHeight + PlaceOf(m_rows, i + 1)};
            if (frame.Height() > 1)
            {
                write(std::to_wstring(i + 1), frame);
                page.DrawLine({0, frame.bottom}, {kTitleWidth, frame.bottom}, pen);
            }
        }
        page.DrawLine({kTitleWidth, 0}, {kTitleWidth, height}, pen);
        page.DrawLine({0, kTitleHeight}, {width, kTitleHeight}, pen);
    }

    const ZipFile& m_archive;
    Part m_book;
    Part m_styles;
    Part m_texts;
    Part m_sheet;
    Part m_drawingPart;
    std::vector<Drawing> m_drawings;
    std::deque<Xml> m_late;
    Theme m_theme;
    Typesetter m_typesetter;
    NumberSigns m_signs = NumberSigns::OfUser();
    std::map<int, std::string> m_formats;
    std::map<int, Look> m_looks;
    std::map<Place, Content> m_cells;
    std::map<int, const Xml*> m_rowElements;
    std::vector<Area> m_merged;
    std::vector<StyledTable> m_tables;
    std::vector<float> m_columns; // where they begin, and where the last one ends
    std::vector<float> m_rows;
    Letters m_usual;
    Place m_last; // that is used
    Frame m_visible;
    float m_digit = 7;
    bool m_isFrom1904 = false;
    bool m_hasGrid = true;
    bool m_hasTitles = true;
    bool m_isNumber = false; // of the cell that was read last
    bool m_isMiddle = false;
};

} // namespace

bool IsWorkbook(const ZipFile& archive) noexcept
{
    try
    {
        const std::string name = WorkbookReader::FindBook(archive);
        return archive.Find(name) && name.find("workbook") != std::string::npos && name.ends_with(".xml");
    }
    CATCH_LOG();
    return false;
}

std::unique_ptr<PictureReader> OpenWorkbook(const ZipFile& archive)
{
    return WorkbookReader(archive).Read();
}

} // namespace lc
