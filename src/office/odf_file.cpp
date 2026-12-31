#include "pch.h"

#include "office/odf_file.h"
#include "office/odf_painter.h"
#include "office/package.h"
#include "office/sheet.h"

#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr size_t kMostElements = 300'000;
constexpr const char* kContent = "content.xml";
constexpr auto kPageGroup = "drawing-page-properties"sv;

// The first paragraph or table, wherever it is
const Xml* FindFirst(const Xml& parent, int depth = 0) noexcept
{
    constexpr int kDeepest = 20;
    for (const Xml& item : parent.Items())
    {
        const std::string_view name = item.Name();
        if (name == "p"sv || name == "h"sv || name == "table"sv)
        {
            return &item;
        }
        const bool isInside = name == "section"sv || name.ends_with("list"sv) || name == "list-item"sv ||
                              name == "index-body"sv || name == "table-of-content"sv || name == "index-title"sv;
        if (const Xml* const found = isInside && depth < kDeepest ? FindFirst(item, depth + 1) : nullptr)
        {
            return found;
        }
    }
    return nullptr;
}

const Xml& FindByName(const Xml& parent, std::string_view element, std::string_view name) noexcept
{
    static const Xml kNothing;
    const auto found = std::ranges::find_if(
        parent.Items(), [&](const Xml& item) { return item.Name() == element && item["name"] == name; });
    return found != parent.Items().end() ? *found : kNothing;
}

// One of the settings, which are in groups and lists
std::string_view FindSetting(const Xml& parent, std::string_view name, int depth = 0) noexcept
{
    constexpr int kDeepest = 10;
    for (const Xml& item : parent.Items())
    {
        if (item["name"] == name && !item.Text().empty())
        {
            return item.Text();
        }
        const std::string_view found = depth < kDeepest ? FindSetting(item, name, depth + 1) : std::string_view();
        if (!found.empty())
        {
            return found;
        }
    }
    return {};
}

// All letters in an element, without their looks
void AddLetters(const Xml& element, std::wstring& text, int depth = 0)
{
    constexpr int kDeepest = 20;
    text += FromXml(element.WholeText());
    for (const Xml& item : element.Items())
    {
        const std::string_view name = item.Name();
        if (name == "s"sv)
        {
            text += std::wstring(static_cast<size_t>(std::clamp(ToNumber(item["c"], 1), 1.0f, 100.0f)), L' ');
        }
        else if (name == "tab"sv || name == "line-break"sv)
        {
            text += name == "tab"sv ? L' ' : L'\n';
        }
        else if (name != "annotation"sv && depth < kDeepest)
        {
            AddLetters(item, text, depth + 1);
        }
        text += FromXml(item.TextBehind());
    }
}

// The size of the paper, and how far everything stays away from its edges
struct PageLayout
{
    float width = 595.3f; // A4
    float height = 841.9f;
    Sides<float> margins = {56.7f, 56.7f, 56.7f, 56.7f};
    uint32_t paper = 0xffffffff;
    const Xml* properties = nullptr;
    const Xml* header = nullptr; // how much space it has
    const Xml* footer = nullptr;
};

class OdfReader
{
public:
    // The elements have to stay. Without an archive, they are all the same.
    OdfReader(const ZipFile* archive, const Xml& content, const Xml& look, const Xml& settings)
        : m_content(content), m_look(look), m_settings(settings),
          m_own(content.Find("automatic-styles"), look.Find("styles")),
          m_shared(look.Find("automatic-styles"), look.Find("styles")), m_painter(archive, m_typesetter)
    {
        for (OdfStyles* const styles : {&m_own, &m_shared})
        {
            for (const Xml* const root : {&content, &look})
            {
                styles->AddFonts(root->Find("font-face-decls"));
                styles->AddFonts(root->Find("font-decls"));
            }
        }
        m_painter.SetField("page-number", L"1");
    }

    std::unique_ptr<PrintedPage> Read()
    {
        const Xml& body = m_content.Find("body");
        const std::string_view all = m_content["class"]; // In the first version, there is nothing in between.
        const auto find = [&](std::string_view name) -> const Xml& { return all == name ? body : body.Find(name); };
        const Xml& text = find("text");
        const Xml& tables = find("spreadsheet");
        const Xml& slides = find("presentation");
        const Xml& drawings = find("drawing");
        return !text.IsNothing()       ? ReadText(text)
               : !tables.IsNothing()   ? ReadTables(tables)
               : !slides.IsNothing()   ? ReadSlide(slides)
               : !drawings.IsNothing() ? ReadSlide(drawings)
                                       : throw wil::ResultException(WINCODEC_ERR_BADIMAGE);
    }

private:
    OdfPainter::Around MakeAround(const OdfStyles& styles, float width) const
    {
        OdfPainter::Around around{.styles = &styles, .usual = OdfPainter::Beginning(), .width = width};
        styles.Apply(styles.Usual("paragraph"), around.usual);
        around.usual.beginsPage = false;
        return around;
    }

    PageLayout ReadLayout(const Xml& master) const
    {
        PageLayout layout;
        const Xml& styles = m_look.Find("automatic-styles");
        const std::string_view old = master["page-master-name"];
        const Xml& found = old.empty() ? FindByName(styles, "page-layout", master["page-layout-name"])
                                       : FindByName(styles, "page-master", old);
        const Xml& properties = FindGroup(found, "page-layout-properties");
        const float width = ToPoints(properties["page-width"]);
        const float height = ToPoints(properties["page-height"]);
        layout.width = width > 0 ? width : layout.width;
        layout.height = height > 0 ? height : layout.height;
        constexpr std::array kNames = {"margin-left"sv, "margin-top"sv, "margin-right"sv, "margin-bottom"sv};
        for (size_t side = 0; side < 4; ++side)
        {
            const std::string_view own = properties[kNames[side]];
            layout.margins[side] = ToPoints(own.empty() ? properties["margin"] : own, layout.margins[side]);
        }
        const uint32_t paper = ToColor(properties["background-color"]);
        layout.paper = paper != 0 ? paper : layout.paper;
        layout.properties = &properties;
        layout.header = &FindGroup(found.Find("header-style"), "header-footer-properties");
        layout.footer = &FindGroup(found.Find("footer-style"), "header-footer-properties");
        return layout;
    }

    // --- Texts ------------------------------------------------------------------------------------------------------

    struct Segment // of a page, with a number of columns
    {
        const Xml* columns = nullptr;
        std::vector<Block> blocks;
    };

    static std::vector<std::pair<float, float>> ReadColumns(const Xml* columns, const Frame& margins)
    {
        const auto count =
            static_cast<size_t>(columns ? std::clamp(ToNumber((*columns)["column-count"], 1), 1.0f, 20.0f) : 1);
        const float gap = columns ? ToPoints((*columns)["column-gap"]) : 0;
        std::vector<std::pair<float, float>> result;
        const float width = (margins.Width() - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
        for (size_t i = 0; i < count; ++i)
        {
            const float left = margins.left + (width + gap) * static_cast<float>(i);
            result.emplace_back(left, left + std::max(width, 1.0f));
        }
        return result;
    }

    std::vector<Segment> ReadSegments(const Xml& body, const PageLayout& layout, float width)
    {
        const Xml& pageColumns = layout.properties->Find("columns");
        const Xml* const usual = pageColumns.IsNothing() ? nullptr : &pageColumns;
        std::vector<Segment> segments(1);
        segments[0].columns = usual;
        const auto widthOf = [&](const Xml* columns) {
            const auto first = ReadColumns(columns, {0, 0, width, 1})[0];
            return first.second - first.first;
        };
        for (const Xml& item : body.Items())
        {
            if (m_painter.IsFull())
            {
                break;
            }
            const Xml& columns = m_own.Find("section", item["style-name"]).Find("section-properties", "columns");
            const bool isOwn = item.Name() == "section"sv && ToNumber(columns["column-count"]) > 1;
            if (isOwn)
            {
                segments.push_back({.columns = &columns});
            }
            m_painter.ReadItems({&item, 1}, MakeAround(m_own, widthOf(segments.back().columns)),
                                segments.back().blocks);
            if (isOwn)
            {
                segments.push_back({.columns = usual});
            }
        }
        m_painter.PutPageFrames(segments[0].blocks);
        return segments;
    }

    // What is above or below the text of every page. Returns how high it is, with the space beside it.
    float PutBeside(PrintedPage& page, const Xml& text, const Xml& space, const Frame& margins, bool isAbove)
    {
        if (text.IsNothing() || text["display"] == "false"sv)
        {
            return 0;
        }
        const float distance = ToPoints(space[isAbove ? "margin-bottom" : "margin-top"]);
        const float least = std::max(ToPoints(space["min-height"]), ToPoints(space["height"]));
        const float left = margins.left + ToPoints(space["margin-left"]);
        const float right = margins.right - ToPoints(space["margin-right"]);
        std::vector<Block> blocks;
        const bool wasFull = m_painter.SetFull(false);
        m_painter.ReadBlocks(text, MakeAround(m_shared, right - left), blocks);
        m_painter.PutPageFrames(blocks);
        m_painter.SetFull(wasFull);
        const Frame paper = {0, 0, margins.left + margins.right, margins.top + margins.bottom};
        const auto lay = [&](float top) {
            Flow flow(m_typesetter, paper, {left, margins.top, right, margins.bottom}, top, Flow::kEndless);
            flow.Put(blocks);
            return flow;
        };
        const float height = std::max(lay(0).Bottom(), least);
        const float top = isAbove ? margins.top : margins.bottom - height;
        lay(top).Draw(page, 0, 0);
        return height + distance;
    }

    std::unique_ptr<PrintedPage> ReadText(const Xml& body)
    {
        const Xml& masters = m_look.Find("master-styles");
        const Xml* const first = FindFirst(body);
        const std::string_view family = first && first->Name() == "table"sv ? "table"sv : "paragraph"sv;
        const std::string_view wanted =
            first ? m_own.Find(family, (*first)["style-name"]).About("master-page-name") : std::string_view();
        const Xml& named = FindByName(masters, "master-page", wanted.empty() ? "Standard"sv : wanted);
        const auto any =
            std::ranges::find_if(masters.Items(), [](const Xml& each) { return each.Name() == "master-page"sv; });
        const Xml nothing;
        const Xml& master = !named.IsNothing() ? named : any != masters.Items().end() ? *any : nothing;
        const PageLayout layout = ReadLayout(master);
        auto page = std::make_unique<PrintedPage>(layout.width, layout.height, layout.paper);
        const Frame paper = {0, 0, layout.width, layout.height};
        page->DrawPicture(m_painter.Load(layout.properties->Find("background-image"), {paper.Width(), paper.Height()}),
                          paper);
        Frame margins = {layout.margins[0], layout.margins[1],
                         std::max(layout.width - layout.margins[2], layout.margins[0] + 1),
                         std::max(layout.height - layout.margins[3], layout.margins[1] + 1)};
        // The first page can have others.
        const auto find = [&](std::string_view usual, std::string_view other) -> const Xml& {
            const Xml& special = master.Find(other);
            return special.IsNothing() || special["display"] == "false"sv ? master.Find(usual) : special;
        };
        const float above = PutBeside(*page, find("header", "header-first"), *layout.header, margins, true);
        const float below = PutBeside(*page, find("footer", "footer-first"), *layout.footer, margins, false);
        constexpr float kLeast = 20;
        margins.top += above;
        margins.bottom = std::max(margins.bottom - below, margins.top + kLeast);

        m_painter.BeginPage();
        const std::vector<Segment> segments = ReadSegments(body, layout, margins.Width());
        const auto lay = [&](float bottom) {
            auto flow = std::make_unique<Flow>(m_typesetter, paper, margins, margins.top, bottom);
            for (const Segment& segment : segments)
            {
                flow->UseColumns(ReadColumns(segment.columns, margins));
                if (!flow->Put(segment.blocks))
                {
                    break;
                }
            }
            return flow;
        };
        DrawWithNotes(*page, m_typesetter, margins, margins.top, margins.bottom, lay,
                      [&](const std::vector<int>& notes) { return m_painter.ReadNotes(notes); });
        return page;
    }

    // --- Tables -----------------------------------------------------------------------------------------------------

    CellLook ReadCellLook(const OdfStyle& style) const
    {
        constexpr auto kCell = "table-cell-properties"sv;
        Format format = OdfPainter::Beginning();
        format.letters.size = 10;
        m_own.Apply(m_own.Usual("table-cell"), format);
        m_own.Apply(style, format);
        CellLook look{.letters = format.letters, .paper = ToColor(style.Get(kCell, "background-color"))};
        look.letters.color = look.letters.color != kAutomatic ? look.letters.color
                             : IsDark(look.paper)             ? 0xffffffff
                                                              : 0xff000000;
        constexpr std::array kSides = {"border-left"sv, "border-top"sv, "border-right"sv, "border-bottom"sv};
        for (size_t side = 0; side < 4; ++side)
        {
            const std::string_view own = style.Get(kCell, kSides[side]);
            const std::string_view edge = own.empty() ? style.Get(kCell, "border") : own;
            look.edges[side] = edge.empty() ? Pen() : ToPen(edge);
        }
        const std::string_view across = style.Get("paragraph-properties", "text-align");
        const bool isFixed = style.Get(kCell, "text-align-source") != "value-type"sv;
        look.across = across.empty() || !isFixed                 ? CellLook::Across::Usual
                      : across == "center"sv                     ? CellLook::Across::Middle
                      : across == "end"sv || across == "right"sv ? CellLook::Across::Right
                                                                 : CellLook::Across::Left;
        const std::string_view down = style.Get(kCell, "vertical-align");
        look.down = down == "middle"sv ? CellLook::Down::Middle
                    : down == "top"sv  ? CellLook::Down::Top
                                       : CellLook::Down::Bottom;
        look.isWrapped = style.Get(kCell, "wrap-option") == "wrap"sv;
        look.turned = -ToNumber(style.Get(kCell, "rotation-angle")); // It goes the other way round.
        return look;
    }

    std::unique_ptr<PrintedPage> ReadTables(const Xml& body)
    {
        const std::wstring active = FromXml(FindSetting(m_settings, "ActiveTable"));
        const Xml* chosen = nullptr;
        for (const Xml& table : body.Items())
        {
            const OdfStyle style = m_own.Find("table", table["style-name"]);
            if (table.Name() != "table"sv || style.Get("table-properties", "display") == "false"sv)
            {
                continue;
            }
            chosen = chosen ? chosen : &table;
            if (!active.empty() && FromXml(table["name"]) == active)
            {
                chosen = &table;
                break;
            }
        }
        THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, chosen);
        Sheet sheet;
        sheet.usualWidth = 64;
        sheet.usualHeight = 12.8f;
        sheet.hasGrid = FindSetting(m_settings, "ShowGrid") != "false"sv;
        sheet.hasTitles = FindSetting(m_settings, "HasColumnRowHeaders") != "false"sv;
        std::vector<std::string_view> columnStyles;
        ReadColumnsOf(*chosen, sheet, columnStyles);
        int row = 0;
        ReadRowsOf(*chosen, sheet, columnStyles, row);
        for (const Xml& shape : chosen->Find("shapes").Items())
        {
            AddDrawing(shape, sheet, {});
        }
        return DrawSheet(sheet, m_typesetter);
    }

    void ReadColumnsOf(const Xml& parent, Sheet& sheet, std::vector<std::string_view>& styles, int depth = 0) const
    {
        constexpr int kDeepest = 10;
        for (const Xml& item : parent.Items())
        {
            const std::string_view name = item.Name();
            if (name == "table-column"sv)
            {
                const OdfStyle style = m_own.Find("table-column", item["style-name"]);
                const float width = ToPoints(style.Get("table-column-properties", "column-width"));
                const auto count =
                    static_cast<int>(std::clamp(ToNumber(item["number-columns-repeated"], 1), 1.0f, 20'000.0f));
                for (int i = 0; i < count && styles.size() < Sheet::kMostColumns; ++i)
                {
                    const std::string_view visibility = item["visibility"];
                    sheet.columns[static_cast<int>(styles.size())] = {width > 0 ? std::optional(width) : std::nullopt,
                                                                      !visibility.empty() && visibility != "visible"sv};
                    styles.push_back(item["default-cell-style-name"]);
                }
            }
            else if (depth < kDeepest &&
                     (name == "table-columns"sv || name == "table-column-group"sv || name == "table-header-columns"sv))
            {
                ReadColumnsOf(item, sheet, styles, depth + 1);
            }
        }
    }

    void ReadRowsOf(const Xml& parent, Sheet& sheet, const std::vector<std::string_view>& columnStyles, int& row,
                    int depth = 0)
    {
        constexpr int kDeepest = 10;
        for (const Xml& item : parent.Items())
        {
            const std::string_view name = item.Name();
            if (row >= Sheet::kMostRows)
            {
                return;
            }
            if (name == "table-row"sv)
            {
                const OdfStyle style = m_own.Find("table-row", item["style-name"]);
                const float height = ToPoints(style.Get("table-row-properties", "row-height"));
                const std::string_view visibility = item["visibility"];
                const auto count =
                    static_cast<int>(std::clamp(ToNumber(item["number-rows-repeated"], 1), 1.0f, 2'000'000.0f));
                for (int i = 0; i < count && row < Sheet::kMostRows; ++i, ++row)
                {
                    sheet.rows[row] = {height > 0 ? std::optional(height) : std::nullopt,
                                       !visibility.empty() && visibility != "visible"sv};
                    ReadCellsOf(item, sheet, columnStyles, row);
                }
            }
            else if (depth < kDeepest &&
                     (name == "table-rows"sv || name == "table-row-group"sv || name == "table-header-rows"sv))
            {
                ReadRowsOf(item, sheet, columnStyles, row, depth + 1);
            }
        }
    }

    size_t FindLook(std::string_view name, Sheet& sheet)
    {
        const auto [found, isNew] = m_cellLooks.try_emplace(name, sheet.looks.size());
        if (isNew)
        {
            sheet.looks.push_back(ReadCellLook(m_own.Find("table-cell", name)));
        }
        return found->second;
    }

    void ReadCellsOf(const Xml& element, Sheet& sheet, const std::vector<std::string_view>& columnStyles, int row)
    {
        int column = 0;
        for (const Xml& item : element.Items())
        {
            const bool isCovered = item.Name() == "covered-table-cell"sv;
            if (!isCovered && item.Name() != "table-cell"sv)
            {
                continue;
            }
            const auto count =
                static_cast<int>(std::clamp(ToNumber(item["number-columns-repeated"], 1), 1.0f, 20'000.0f));
            for (int i = 0; i < count && column < Sheet::kMostColumns; ++i, ++column)
            {
                if (isCovered)
                {
                    continue;
                }
                const auto index = static_cast<size_t>(column);
                std::string_view style = item["style-name"];
                style = style.empty() ? element["default-cell-style-name"] : style;
                style = style.empty() && index < columnStyles.size() ? columnStyles[index] : style;
                SheetCell cell{.look = FindLook(style, sheet)};
                ReadCell(item, sheet, cell);
                const auto spanOf = [&](std::string_view attribute) {
                    return static_cast<int>(std::clamp(ToNumber(item[attribute], 1), 1.0f, 1000.0f));
                };
                const int across = spanOf("number-columns-spanned");
                const int down = spanOf("number-rows-spanned");
                if (across > 1 || down > 1)
                {
                    sheet.merged.push_back({{row, column}, {row + down - 1, column + across - 1}});
                }
                const CellLook& look = sheet.looks[cell.look];
                const bool isSeen = cell.kind != SheetCell::Kind::Nothing || look.paper != 0 || across > 1 ||
                                    down > 1 ||
                                    std::ranges::any_of(look.edges, [](const Pen& pen) { return !pen.IsNothing(); });
                if (isSeen)
                {
                    sheet.cells.insert_or_assign({row, column}, std::move(cell));
                }
                for (const Xml& shape : item.Items())
                {
                    AddDrawing(shape, sheet, {row, column});
                }
            }
        }
    }

    // The letters are there as they were shown at last, so nobody has to know the format of the number.
    void ReadCell(const Xml& item, Sheet& sheet, SheetCell& cell)
    {
        std::wstring text;
        bool isFirst = true;
        for (const Xml& paragraph : item.Items())
        {
            if (paragraph.Name() == "p"sv)
            {
                text += isFirst ? L"" : L"\n";
                isFirst = false;
                AddLetters(paragraph, text);
            }
        }
        const std::string_view type = item["value-type"];
        const bool isText = type == "string"sv || type.empty();
        if (!text.empty())
        {
            cell.kind = SheetCell::Kind::Text;
            cell.parts.push_back({.text = std::move(text)});
            if (!isText && sheet.looks[cell.look].across == CellLook::Across::Usual)
            {
                // Numbers are at the other side.
                const auto [found, isNew] = m_numberLooks.try_emplace(cell.look, sheet.looks.size());
                if (isNew)
                {
                    CellLook look = sheet.looks[cell.look];
                    look.across = type == "boolean"sv ? CellLook::Across::Middle : CellLook::Across::Right;
                    sheet.looks.push_back(std::move(look));
                }
                cell.look = found->second;
            }
        }
        else if (!isText && !item["value"].empty())
        {
            cell.kind = SheetCell::Kind::Number;
            cell.number = ToNumber(item["value"]);
        }
    }

    // Shapes are measured from the cell in which they are, or from the first one.
    void AddDrawing(const Xml& shape, Sheet& sheet, const CellPlace& cell)
    {
        if (!OdfPainter::IsShape(shape.Name()))
        {
            return;
        }
        const Frame frame = m_painter.MeasureShape(shape, m_own, 400);
        SheetDrawing drawing{.first = {.column = cell.column, .row = cell.row, .x = frame.left, .y = frame.top},
                             .size = D2D1_SIZE_F{std::max(frame.Width(), 1.0f), std::max(frame.Height(), 1.0f)}};
        drawing.draw = [this, &shape](PrintedPage& page, const Frame& place) {
            m_painter.DrawShapeAt(page, shape, m_own, {place.left, place.top});
        };
        sheet.drawings.push_back(std::move(drawing));
    }

    // --- Presentations and drawings ---------------------------------------------------------------------------------

    // A slide can take the texts below it from a list.
    void ReadDeclarations(const Xml& body, const Xml& slide)
    {
        for (const std::string_view kind : {"header"sv, "footer"sv, "date-time"sv})
        {
            const std::string_view name = slide["use-" + std::string(kind) + "-name"];
            const Xml& text = FindByName(body, std::string(kind) + "-decl", name);
            m_painter.SetField(std::string(kind), name.empty() ? std::wstring() : FromXml(text.Text()));
        }
    }

    void DrawShapes(PrintedPage& page, const Xml& parent, const OdfStyles& styles, bool isMaster, const OdfStyle& look)
    {
        for (const Xml& shape : parent.Items())
        {
            const std::string_view kind = shape["class"];
            const std::string_view place = kind == "page-number"sv ? "display-page-number"sv
                                           : kind == "footer"sv    ? "display-footer"sv
                                           : kind == "date-time"sv ? "display-date-time"sv
                                                                   : std::string_view();
            // The places for titles and texts in a master only show what they would look like.
            const auto isContent = [](const Xml& item) {
                return item.Name() == "object"sv || item.Name() == "table"sv;
            };
            const bool isPlaceholder =
                shape["placeholder"] == "true"sv && std::ranges::none_of(shape.Items(), isContent);
            const bool isEmpty = isPlaceholder || (isMaster && !kind.empty() && place.empty());
            const bool isOff = isMaster && !place.empty() && look.Get(kPageGroup, place) != "true"sv;
            if (OdfPainter::IsShape(shape.Name()) && !isEmpty && !isOff)
            {
                m_painter.DrawShape(page, shape, styles);
            }
        }
    }

    std::unique_ptr<PrintedPage> ReadSlide(const Xml& body)
    {
        const auto isSlide = [](const Xml& item) { return item.Name() == "page"sv; };
        const auto slide = std::ranges::find_if(body.Items(), isSlide);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, slide == body.Items().end());
        const Xml& masters = m_look.Find("master-styles");
        const Xml& master = FindByName(masters, "master-page", (*slide)["master-page-name"]);
        const PageLayout layout = ReadLayout(master);
        auto page = std::make_unique<PrintedPage>(layout.width, layout.height, layout.paper);
        const Frame paper = {0, 0, layout.width, layout.height};
        const OdfStyle look = m_own.Find("drawing-page", (*slide)["style-name"]);
        const OdfStyle usual = m_shared.Find("drawing-page", master["style-name"]);
        const std::optional<Paint> own = m_painter.ReadFill(look, kPageGroup, m_own);
        const bool isOwn = own && !own->IsNothing();
        const std::optional<Paint> behind = isOwn ? own : m_painter.ReadFill(usual, kPageGroup, m_shared);
        if (behind && (isOwn || look.Get(kPageGroup, "background-visible") != "false"sv))
        {
            page->Fill(Outline::Around(paper), *behind, paper);
            const uint32_t color = behind->stops.empty() ? behind->color : behind->stops[0].color;
            m_painter.SetPaper(color != 0 ? color : layout.paper);
        }
        ReadDeclarations(body, *slide);
        if (look.Get(kPageGroup, "background-objects-visible") != "false"sv)
        {
            DrawShapes(*page, master, m_shared, true, look);
        }
        DrawShapes(*page, *slide, m_own, false, look);
        return page;
    }

    const Xml& m_content;
    const Xml& m_look;
    const Xml& m_settings;
    OdfStyles m_own;    // of the text itself
    OdfStyles m_shared; // of what is the same on every page
    Typesetter m_typesetter;
    OdfPainter m_painter;
    std::map<std::string_view, size_t> m_cellLooks;
    std::map<size_t, size_t> m_numberLooks;
};

} // namespace

bool IsOdfFile(const ZipFile& archive) noexcept
{
    return archive.Find(kContent) && (archive.Find("META-INF/manifest.xml") || archive.Find("mimetype"));
}

std::unique_ptr<PictureReader> OpenOdfFile(const ZipFile& archive)
{
    const Part content(archive, kContent, kMostElements);
    const Part look(archive, "styles.xml", kMostElements);
    const Part settings(archive, "settings.xml", kMostElements);
    return OdfReader(&archive, content.Root(), look.Root(), settings.Root()).Read();
}

bool IsFlatOdfFile(std::span<const uint8_t> beginning) noexcept
{
    // The same words are in an archive as well, if nothing in it is packed.
    std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    text.remove_prefix(text.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
    text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
    return text.starts_with('<') && text.find("<office:document"sv) != text.npos;
}

std::unique_ptr<PictureReader> OpenFlatOdfFile(const std::vector<uint8_t>& file)
{
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(file.data()), file.size()}, kMostElements);
    return OdfReader(nullptr, root, root, root).Read();
}

} // namespace lc
