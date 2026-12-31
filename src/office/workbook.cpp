#include "pch.h"

#include "office/workbook.h"
#include "common/text.h"
#include "office/chart.h"
#include "office/shapes.h"
#include "office/sheet.h"

#include <charconv>
#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr uint32_t kBlack = 0xff000000;

// Written like "AB12"
CellPlace ToPlace(std::string_view name) noexcept
{
    CellPlace place;
    size_t i = 0;
    for (; i < name.size() && isalpha(static_cast<uint8_t>(name[i])) && place.column < 100'000; ++i)
    {
        place.column = place.column * 26 + (toupper(name[i]) - 'A' + 1);
    }
    std::from_chars(name.data() + i, name.data() + name.size(), place.row);
    return {place.row - 1, place.column - 1};
}

// Written like "A1:C5"
CellArea ToArea(std::string_view name) noexcept
{
    const size_t colon = name.find(':');
    const CellPlace first = ToPlace(name.substr(0, colon));
    return {first, colon == name.npos ? first : ToPlace(name.substr(colon + 1))};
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

class WorkbookReader
{
public:
    explicit WorkbookReader(const ZipFile& archive)
        : m_archive(archive), m_book(archive, FindBook(archive)),
          m_styles(archive, m_book.FileOfType("/styles"), kMostElements),
          m_texts(archive, m_book.FileOfType("/sharedStrings"), kMostElements), m_page(archive, ""),
          m_drawings(archive, ""), m_theme(Part(archive, m_book.FileOfType("/theme")))
    {
        for (const Xml& entry : m_styles.Root().Find("numFmts").Items())
        {
            m_formats[ToInteger(entry["numFmtId"])] = ToUtf8(FromXml(entry["formatCode"]));
        }
        const std::vector<Xml>& fonts = m_styles.Root().Find("fonts").Items();
        m_usual.font = L"Calibri";
        m_usual.size = 11;
        if (!fonts.empty())
        {
            ReadLetters(fonts[0], m_usual);
        }
    }

    static std::string FindBook(const ZipFile& archive)
    {
        const std::string name = Part::FindMain(archive);
        return archive.Find(name) ? name : "xl/workbook.xml";
    }

    std::unique_ptr<PrintedPage> Read()
    {
        OpenSheet();
        ReadSizes();
        ReadCells();
        ReadTables();
        ReadDrawings();
        return DrawSheet(m_sheet, m_typesetter);
    }

private:
    static constexpr size_t kMostElements = 400'000;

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
            const bool isWorthIt = !part.Root().Find("sheetData").Items().empty() ||
                                   part.Text().find("<drawing ") != std::string_view::npos;
            if (m_page.Root().IsNothing() || isWorthIt)
            {
                m_page = std::move(part);
            }
            if (isWorthIt)
            {
                break;
            }
        }
        const Xml& view = m_page.Root().Find("sheetViews").Find("sheetView");
        m_sheet.hasGrid = IsTrue(view["showGridLines"], true);
        m_sheet.hasTitles = IsTrue(view["showRowColHeaders"], true);
        m_sheet.isFrom1904 = IsTrue(m_book.Root().Find("workbookPr")["date1904"]);
    }

    // If a table is very long, what comes behind it was left out.
    const Xml& FindBehind(const char* name)
    {
        const Xml& found = m_page.Root().Find(name);
        const std::string_view text = m_page.Text();
        const size_t place = found.IsNothing() ? text.rfind("<" + std::string(name)) : text.npos;
        return place == text.npos ? found : m_late.emplace_back(Xml::Parse(text.substr(place), 20'000));
    }

    void ReadSizes()
    {
        const Xml& usual = m_page.Root().Find("sheetFormatPr");
        const auto toWidth = [&](std::string_view digits, float other) {
            return WidthOfColumn(ToNumber(digits, other), m_usual, m_typesetter);
        };
        constexpr float kUsualDigits = 9.140625f; // with the space around them
        m_sheet.usualWidth = toWidth(usual["defaultColWidth"], kUsualDigits);
        m_sheet.usualHeight = std::max(ToNumber(usual["defaultRowHeight"], 15), 1.0f);
        for (const Xml& column : m_page.Root().Find("cols").Items())
        {
            const Sheet::Length length = {.points = column["width"].empty()
                                                        ? std::nullopt
                                                        : std::optional(toWidth(column["width"], kUsualDigits)),
                                          .isHidden = IsTrue(column["hidden"])};
            for (int i = std::max(ToInteger(column["min"]) - 1, 0);
                 i < std::min(ToInteger(column["max"]), Sheet::kMostColumns); ++i)
            {
                m_sheet.columns[i] = length;
            }
        }
    }

    void ReadCells()
    {
        for (const Xml& area : FindBehind("mergeCells").Items())
        {
            const CellArea merged = ToArea(area["ref"]);
            if (merged.first.row < Sheet::kMostRows && merged.first.column < Sheet::kMostColumns)
            {
                m_sheet.merged.push_back(merged);
            }
        }
        int nextRow = 0;
        for (const Xml& row : m_page.Root().Find("sheetData").Items())
        {
            const int index = row["r"].empty() ? nextRow : ToInteger(row["r"]) - 1;
            nextRow = index + 1;
            if (index >= Sheet::kMostRows)
            {
                break;
            }
            m_sheet.rows[index] = {.points = row["ht"].empty() ? std::nullopt : std::optional(ToNumber(row["ht"])),
                                   .isHidden = IsTrue(row["hidden"])};
            int nextColumn = 0;
            for (const Xml& cell : row.Items())
            {
                const int column = cell["r"].empty() ? nextColumn : ToPlace(cell["r"]).column;
                nextColumn = column + 1;
                if (index >= 0 && column >= 0 && column < Sheet::kMostColumns)
                {
                    m_sheet.cells[{index, column}] = ReadCell(cell);
                }
            }
        }
    }

    SheetCell ReadCell(const Xml& element)
    {
        SheetCell cell{.look = IndexOfLook(ToInteger(element["s"]))};
        const std::string_view kind = element["t"];
        const std::string_view value = element.Find("v").Text();
        const auto addPlain = [&](std::wstring text) {
            cell.kind = text.empty() ? SheetCell::Kind::Nothing : cell.kind;
            cell.parts.push_back({.text = std::move(text)});
        };
        if (kind == "s"sv || kind == "inlineStr"sv)
        {
            const std::vector<Xml>& texts = m_texts.Root().Items();
            const int index = ToInteger(value, -1);
            const bool isKnown = index >= 0 && static_cast<size_t>(index) < texts.size();
            if (kind == "inlineStr"sv || isKnown)
            {
                AddParts(kind == "s"sv ? texts[static_cast<size_t>(index)] : element.Find("is"), cell);
            }
        }
        else if (kind == "str"sv || kind == "d"sv)
        {
            cell.kind = SheetCell::Kind::Text;
            addPlain(FromXml(value));
        }
        else if (kind == "e"sv || kind == "b"sv)
        {
            cell.kind = SheetCell::Kind::Truth;
            addPlain(kind == "e"sv ? FromXml(value) : value == "1"sv ? L"TRUE" : L"FALSE");
        }
        else if (!value.empty())
        {
            cell.kind = SheetCell::Kind::Number;
            std::from_chars(value.data(), value.data() + value.size(), cell.number);
        }
        return cell;
    }

    // A text with several looks
    void AddParts(const Xml& text, SheetCell& cell) const
    {
        const auto add = [&](const Xml& part, std::optional<Letters> letters) {
            std::wstring content = FromXml(part.WholeText());
            std::erase(content, L'\r');
            cell.kind = content.empty() ? cell.kind : SheetCell::Kind::Text;
            cell.parts.push_back({std::move(content), std::move(letters)});
        };
        for (const Xml& item : text.Items())
        {
            if (item.Name() == "t"sv)
            {
                add(item, std::nullopt);
            }
            else if (item.Name() == "r"sv)
            {
                Letters look = m_sheet.looks[cell.look].letters;
                if (!item.Find("rPr").IsNothing())
                {
                    ReadLetters(item.Find("rPr"), look);
                }
                add(item.Find("t"), std::move(look));
            }
        }
    }

    // --- Styles -----------------------------------------------------------------------------------------------------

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
        const std::vector<Xml>& own = m_styles.Root().Find("colors").Find("indexedColors").Items();
        if (index >= 0 && static_cast<size_t>(index) < own.size())
        {
            const std::string_view text = own[static_cast<size_t>(index)]["rgb"];
            return ToColor(text.substr(text.size() > 6 ? text.size() - 6 : 0));
        }
        return UsualColor(index, usual);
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

    size_t IndexOfLook(int style)
    {
        const auto known = m_looks.find(style);
        if (known != m_looks.end())
        {
            return known->second;
        }
        CellLook look{.letters = m_usual};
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
            ReadAlignment(format.Find("alignment"), look);
        }
        m_sheet.looks.push_back(std::move(look));
        m_looks[style] = m_sheet.looks.size() - 1;
        return m_sheet.looks.size() - 1;
    }

    static void ReadAlignment(const Xml& alignment, CellLook& look) noexcept
    {
        const std::string_view across = alignment["horizontal"];
        const std::string_view down = alignment["vertical"];
        look.across = across == "center"sv || across == "centerContinuous"sv ? CellLook::Across::Middle
                      : across == "right"sv                                  ? CellLook::Across::Right
                      : across.empty() || across == "general"sv              ? CellLook::Across::Usual
                                                                             : CellLook::Across::Left;
        look.down = down == "top"sv                             ? CellLook::Down::Top
                    : down == "center"sv || down == "justify"sv ? CellLook::Down::Middle
                                                                : CellLook::Down::Bottom;
        look.isWrapped = IsTrue(alignment["wrapText"]) || down == "justify"sv;
        look.indent = std::clamp(ToInteger(alignment["indent"]), 0, 50);
        // 1 to 90 degrees go up, and 91 to 180 down. With 255, the letters are below each other.
        const int turned = ToInteger(alignment["textRotation"]);
        look.turned = static_cast<float>(turned <= 90 ? -turned : turned <= 180 ? turned - 90 : 0);
    }

    // Tables in a sheet have a style with a name.
    void ReadTables()
    {
        for (const Xml& reference : FindBehind("tableParts").Items())
        {
            const Part part(m_archive, m_page.FileOf(reference));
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
            const uint32_t color = accent <= 0 ? kBlack : m_theme.ColorOf("accent" + std::to_string(accent));
            const bool isSecond = number > 7 && number < 15;
            m_sheet.styled.push_back({.area = ToArea(table["ref"]),
                                      .color = color,
                                      .hasTitles = table["headerRowCount"] != "0"sv,
                                      .isStrong = !name.starts_with("Light"sv) || isSecond,
                                      .hasStripes = IsTrue(about["showRowStripes"]),
                                      .isColored = name.starts_with("Medium"sv) && isSecond});
        }
    }

    // --- Pictures, shapes and charts --------------------------------------------------------------------------------

    void ReadDrawings()
    {
        m_drawings = Part(m_archive, m_page.FileOf(FindBehind("drawing")), kMostElements);
        for (const Xml& anchor : m_drawings.Root().Items())
        {
            const auto readCorner = [&](const Xml& corner) {
                const auto number = [&](const char* name) { return ToInteger(corner.Find(name).Text()); };
                return SheetDrawing::Corner{.column = number("col"),
                                            .row = number("row"),
                                            .x = FromUnits(corner.Find("colOff").Text()),
                                            .y = FromUnits(corner.Find("rowOff").Text())};
            };
            const Xml& place = anchor.Find("pos");
            const Xml& size = anchor.Find("ext");
            SheetDrawing drawing{.first = readCorner(anchor.Find("from")), .last = readCorner(anchor.Find("to"))};
            if (!place.IsNothing())
            {
                drawing.first = {.x = FromUnits(place["x"]), .y = FromUnits(place["y"])};
            }
            if (!size.IsNothing())
            {
                drawing.size = {FromUnits(size["cx"]), FromUnits(size["cy"])};
            }
            drawing.draw = [this, &anchor](PrintedPage& page, const Frame& frame) {
                DrawDrawing(page, anchor, {m_archive, m_drawings, m_theme}, frame);
            };
            m_sheet.drawings.push_back(std::move(drawing));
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
                DrawShapeText(page, item.Find("txBody"), artist, shape.text, item.Find("style"));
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

    const ZipFile& m_archive;
    Part m_book;
    Part m_styles;
    Part m_texts;
    Part m_page;
    Part m_drawings;
    std::deque<Xml> m_late;
    Theme m_theme;
    Typesetter m_typesetter;
    Sheet m_sheet;
    std::map<int, std::string> m_formats;
    std::map<int, size_t> m_looks;
    Letters m_usual;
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
