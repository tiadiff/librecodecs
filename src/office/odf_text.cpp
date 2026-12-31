#include "pch.h"

#include "office/odf_painter.h"

#include <cmath>

namespace lc
{

using namespace std::string_view_literals;

static bool IsAny(std::string_view name, std::initializer_list<std::string_view> names) noexcept
{
    return std::ranges::find(names, name) != names.end();
}

bool OdfPainter::IsFrame(std::string_view name) noexcept
{
    return IsAny(name, {"frame", "image", "text-box", "object", "object-ole"}); // The first version has no frames.
}

bool OdfPainter::IsGroup(std::string_view name) noexcept
{
    return IsAny(name, {"g", "a"}); // The second one leads somewhere if you click on it.
}

bool OdfPainter::IsShape(std::string_view name) noexcept
{
    return IsFrame(name) || IsGroup(name) ||
           IsAny(name, {"custom-shape", "rect", "line", "connector", "ellipse", "circle", "path", "polygon", "polyline",
                        "regular-polygon", "measure", "caption"});
}

static bool IsList(std::string_view name) noexcept
{
    return IsAny(name, {"list", "unordered-list", "ordered-list"});
}

// Such as "note-body" or "footnote-body"
static const Xml& FindEnding(const Xml& parent, std::string_view ending) noexcept
{
    static const Xml kNothing;
    const auto found =
        std::ranges::find_if(parent.Items(), [&](const Xml& item) { return item.Name().ends_with(ending); });
    return found != parent.Items().end() ? *found : kNothing;
}

// The first level of a list has the number 1.
static const Xml& FindLevel(const Xml& list, int level) noexcept
{
    static const Xml kNothing;
    const auto found = std::ranges::find_if(list.Items(), [&](const Xml& each) {
        return each.Name() != "extLst"sv && static_cast<int>(ToNumber(each["level"], -1)) == level + 1;
    });
    return found != list.Items().end() ? *found : kNothing;
}

static Numbering ToNumbering(std::string_view kind) noexcept
{
    return kind == "I"sv   ? Numbering::UpperRoman
           : kind == "i"sv ? Numbering::LowerRoman
           : kind == "A"sv ? Numbering::UpperLetter
           : kind == "a"sv ? Numbering::LowerLetter
           : kind.empty()  ? Numbering::None
                           : Numbering::Decimal;
}

Format OdfPainter::Beginning()
{
    Format format;
    format.letters.size = 12;
    format.letters.color = kAutomatic;
    format.paragraph.usualTab = 35.4f;
    return format;
}

// --- Paragraphs and lists -------------------------------------------------------------------------------------------

void OdfPainter::ReadItems(std::span<const Xml> items, const Around& around, std::vector<Block>& blocks)
{
    constexpr size_t kMostBlocks = 500; // More are not on a page.
    if (around.depth > kDeepest)
    {
        return;
    }
    for (const Xml& item : items)
    {
        const std::string_view name = item.Name();
        if (m_isFull || blocks.size() > kMostBlocks)
        {
            break;
        }
        if (name == "p"sv || name == "h"sv)
        {
            ReadParagraph(item, around, {}, blocks);
        }
        else if (IsList(name))
        {
            ReadList(item, around, {}, blocks);
        }
        else if (name == "table"sv)
        {
            ReadTable(item, around, blocks);
        }
        else if (name == "soft-page-break"sv)
        {
            m_isFull = m_hasLetters; // There, the program has begun a new page.
        }
        else if (name == "a"sv)
        {
            Around inside = around;
            ++inside.depth;
            ReadBlocks(item, inside, blocks);
        }
        else if (IsShape(name))
        {
            // It belongs to the page. If it wants to be a letter, it gets a paragraph for it.
            Block block{.paragraph = Paragraph()};
            AddFrame(item, around.usual, around, block);
            std::ranges::move(block.floats, std::back_inserter(m_pageFrames));
            block.floats.clear();
            if (!block.paragraph->pieces.empty())
            {
                blocks.push_back(std::move(block));
            }
        }
        else if (IsAny(name, {"section", "index-body", "index-title", "table-of-content", "illustration-index",
                              "table-index", "object-index", "user-index", "alphabetical-index", "bibliography"}) &&
                 item["display"] != "none"sv)
        {
            Around inside = around;
            ++inside.depth;
            ReadBlocks(item, inside, blocks);
        }
    }
}

void OdfPainter::PutPageFrames(std::vector<Block>& blocks)
{
    if (blocks.empty() && !m_pageFrames.empty())
    {
        blocks.push_back({.paragraph = Paragraph()});
    }
    if (!m_pageFrames.empty())
    {
        const auto first = std::ranges::find_if(blocks, [](const Block& block) { return block.paragraph.has_value(); });
        Block& target =
            first != blocks.end() ? *first : blocks.emplace(blocks.begin(), Block{.paragraph = Paragraph()})[0];
        std::ranges::move(m_pageFrames, std::back_inserter(target.floats));
        m_pageFrames.clear();
    }
}

void OdfPainter::ReadList(const Xml& list, const Around& around, ListPlace place, std::vector<Block>& blocks)
{
    if (place.level >= static_cast<int>(m_numbers.size()) || around.depth > kDeepest)
    {
        return;
    }
    const std::string_view style = list["style-name"];
    const Xml& named = around.styles->FindNamed("list-style", style);
    place.list = !named.IsNothing() ? &named : place.list;
    const auto index = static_cast<size_t>(place.level);
    const auto startOf = [&](int level) {
        return place.list ? static_cast<int>(ToNumber(FindLevel(*place.list, level)["start-value"], 1)) : 1;
    };
    if (place.level == 0 && list["continue-numbering"] != "true"sv)
    {
        const auto before = m_lists.find(list["continue-list"]);
        const bool goesOn = !list["continue-list"].empty() && before != m_lists.end();
        for (int level = 0; level < static_cast<int>(m_numbers.size()); ++level)
        {
            m_numbers[static_cast<size_t>(level)] = startOf(level) - 1;
        }
        m_numbers = goesOn ? before->second : m_numbers;
    }
    else if (place.level > 0)
    {
        m_numbers[index] = startOf(place.level) - 1;
    }
    for (const Xml& item : list.Items())
    {
        const bool isItem = item.Name() == "list-item"sv;
        if (m_isFull || (!isItem && item.Name() != "list-header"sv))
        {
            continue;
        }
        m_numbers[index] = item["start-value"].empty() ? m_numbers[index] + (isItem ? 1 : 0)
                                                       : static_cast<int>(ToNumber(item["start-value"], 1));
        place.hasNumber = isItem;
        for (const Xml& part : item.Items())
        {
            if (part.Name() == "p"sv || part.Name() == "h"sv)
            {
                ReadParagraph(part, around, place, blocks);
                place.hasNumber = false;
            }
            else if (IsList(part.Name()))
            {
                ListPlace inside = place;
                ++inside.level;
                ReadList(part, around, inside, blocks);
            }
            else if (part.Name() == "soft-page-break"sv)
            {
                m_isFull = m_hasLetters;
            }
            if (m_isFull)
            {
                break;
            }
        }
    }
    if (place.level == 0)
    {
        m_lists.insert_or_assign(list["id"], m_numbers);
    }
}

void OdfPainter::ReadParagraph(const Xml& element, const Around& around, const ListPlace& place,
                               std::vector<Block>& blocks)
{
    Format format = around.usual;
    if (!around.outline.empty())
    {
        const std::string name = std::string(around.outline) + std::to_string(place.level + 1);
        around.styles->Apply(around.styles->Find("presentation", name), format);
    }
    const std::string_view name = element["style-name"];
    const OdfStyle style = around.styles->Find("paragraph", name);
    around.styles->Apply(style, format);
    // Something with another kind of page begins a new one.
    const bool beginsPage = format.beginsPage || !style.About("master-page-name").empty();
    if (beginsPage && m_hasLetters && around.depth == 0)
    {
        m_isFull = true;
        return;
    }
    const uint32_t paper = format.paper != 0 ? format.paper : around.paper;
    const uint32_t automatic = IsDark(paper >> 24 != 0 ? paper : m_paper) ? 0xffffffff : 0xff000000;

    Block block;
    block.paragraph.emplace();
    ListPlace numbered = place;
    const Xml& outline = around.styles->FindNamed("outline-style", "Outline");
    const int level = static_cast<int>(ToNumber(element["outline-level"], 1)) - 1;
    const bool isHeading = element.Name() == "h"sv && !place.list && !outline.IsNothing() && level >= 0 &&
                           level < static_cast<int>(m_headings.size());
    if (isHeading)
    {
        numbered = {&outline, level, element["is-list-header"] != "true"sv};
        m_headings[static_cast<size_t>(level)] += numbered.hasNumber ? 1 : 0;
        std::fill(m_headings.begin() + level + 1, m_headings.end(), 0);
    }
    if (numbered.list)
    {
        AddNumber(numbered, isHeading ? m_headings : m_numbers, around, style, format, *block.paragraph);
    }
    std::vector<Piece> number = std::move(block.paragraph->pieces);
    *block.paragraph = format.paragraph;
    block.paragraph->pieces = std::move(number);
    for (Tab& tab : block.paragraph->tabs)
    {
        tab.place += format.paragraph.left; // They are measured from where the letters begin.
    }
    block.paragraph->end = format.letters;
    block.paper = format.paper;
    block.edges = format.edges;
    block.distances = format.distances;
    block.style = name;
    block.isCloseToSame = format.isCloseToSame;
    m_isAfterSpace = true;
    ReadInline(element, format, around, block);
    for (Piece& piece : block.paragraph->pieces)
    {
        piece.letters.color = piece.letters.color == kAutomatic ? automatic : piece.letters.color;
    }
    block.paragraph->end.color = automatic;
    m_hasLetters = m_hasLetters || !block.paragraph->pieces.empty() || !block.floats.empty();
    if (!format.isHidden || !block.paragraph->pieces.empty())
    {
        blocks.push_back(std::move(block));
    }
}

// Puts the number or the dot of a list in front of a paragraph, and moves that to where the list wants it.
void OdfPainter::AddNumber(const ListPlace& place, Numbers& numbers, const Around& around, const OdfStyle& style,
                           Format& format, Paragraph& paragraph)
{
    const Xml& level = FindLevel(*place.list, place.level);
    const Xml& about = FindGroup(level, "list-level-properties");
    const Xml& alignment = about.Find("list-level-label-alignment");
    if (level.IsNothing())
    {
        return;
    }
    std::string_view behind = "listtab";
    float left = 0;
    float first = 0;
    if (about["list-level-position-and-space-mode"] == "label-alignment"sv)
    {
        behind = alignment["label-followed-by"];
        left = ToPoints(alignment["margin-left"]);
        first = ToPoints(alignment["text-indent"]);
    }
    else
    {
        const float width = ToPoints(about["min-label-width"]);
        left = ToPoints(about["space-before"]) + width;
        first = -width;
    }
    // The style of the paragraph itself knows better.
    const Xml nothing;
    const Xml& own = style.IsNothing() ? nothing : FindGroup(*style.All()[0], "paragraph-properties");
    format.paragraph.left = own["margin-left"].empty() && own["margin"].empty() ? left : format.paragraph.left;
    format.paragraph.first = own["text-indent"].empty() ? first : format.paragraph.first;
    if (!place.hasNumber)
    {
        format.paragraph.first = 0;
        return;
    }

    Format look = format;
    around.styles->Apply(around.styles->Find("text", level["style-name"]), look);
    look.letters.isUnderlined = false;
    around.styles->ApplyLetters(FindGroup(level, "text-properties"), look);
    std::wstring text;
    if (level.Name() == "list-level-style-bullet"sv)
    {
        constexpr wchar_t kBullet = 0x2022;
        text = FromXml(level["bullet-char"]);
        // The font of LibreOffice for symbols has places of its own for them.
        const bool isPrivate = !text.empty() && text[0] >= 0xe000 && text[0] < 0xf000;
        text = text.empty() || isPrivate ? std::wstring(1, kBullet) : text;
        look.letters.font = isPrivate ? L"Segoe UI Symbol" : look.letters.font;
        look.letters.size *= ToShare(level["bullet-relative-size"]).value_or(1.0f);
    }
    else if (level.Name() != "list-level-style-image"sv && !level["num-format"].empty())
    {
        const int shown = std::clamp(static_cast<int>(ToNumber(level["display-levels"], 1)), 1, place.level + 1);
        for (int each = place.level - shown + 1; each <= place.level; ++each)
        {
            const Numbering numbering = ToNumbering(FindLevel(*place.list, each)["num-format"]);
            const std::wstring number =
                numbering != Numbering::None
                    ? WriteListNumber(std::max(numbers[static_cast<size_t>(each)], 1), numbering)
                    : std::wstring();
            text += (!text.empty() && !number.empty() ? L"." : L"") + number;
        }
        text = FromXml(level["num-prefix"]) + text + FromXml(level["num-suffix"]);
    }
    if (text.empty())
    {
        return;
    }
    text += behind == "nothing"sv ? L"" : behind == "space"sv ? L" " : L"\t";
    paragraph.pieces.push_back({.text = std::move(text), .letters = look.letters});
}

// --- In a paragraph -------------------------------------------------------------------------------------------------

void OdfPainter::AddText(std::wstring text, const Format& format, Block& block)
{
    if (!text.empty() && !format.isHidden)
    {
        block.paragraph->pieces.push_back({.text = std::move(text), .letters = format.letters});
    }
}

void OdfPainter::ReadInline(const Xml& element, const Format& format, const Around& around, Block& block)
{
    // Several spaces, tabs and ends of lines are only one space.
    const auto add = [&](std::string_view part) {
        std::wstring text;
        for (const wchar_t letter : FromXml(part))
        {
            const bool isSpace = letter == L' ' || letter == L'\t' || letter == L'\n' || letter == L'\r';
            if (!isSpace || !m_isAfterSpace)
            {
                text += isSpace ? L' ' : letter;
            }
            m_isAfterSpace = isSpace;
        }
        AddText(std::move(text), format, block);
    };
    add(element.WholeText());
    for (const Xml& item : element.Items())
    {
        ReadInlineItem(item, format, around, block);
        if (m_isFull)
        {
            return;
        }
        add(item.TextBehind());
    }
}

void OdfPainter::ReadInlineItem(const Xml& item, const Format& format, const Around& around, Block& block)
{
    const std::string_view name = item.Name();
    const auto field = m_fields.find(name);
    if (field != m_fields.end())
    {
        AddText(field->second, format, block);
        m_isAfterSpace = false;
    }
    else if (name == "span"sv || name == "a"sv)
    {
        Format inside = format;
        around.styles->Apply(around.styles->Find("text", item["style-name"]), inside);
        ReadInline(item, inside, around, block);
    }
    else if (name == "s"sv)
    {
        const auto count = static_cast<size_t>(std::clamp(ToNumber(item["c"], 1), 1.0f, 1000.0f));
        AddText(std::wstring(count, L' '), format, block);
        m_isAfterSpace = false;
    }
    else if (name == "tab"sv || name == "tab-stop"sv || name == "line-break"sv)
    {
        AddText(name == "line-break"sv ? L"\n" : L"\t", format, block);
        m_isAfterSpace = name == "line-break"sv;
    }
    else if (name == "soft-page-break"sv)
    {
        m_isFull = m_hasLetters || !block.paragraph->pieces.empty();
    }
    else if (name == "note"sv || name == "footnote"sv || name == "endnote"sv)
    {
        Format raised = format;
        raised.letters.raised = 0.33f;
        raised.letters.smaller = 0.58f;
        const bool isBelow = item["note-class"] != "endnote"sv && name != "endnote"sv && around.depth == 0 &&
                             !FindEnding(item, "-body").IsNothing();
        AddText(FromXml(FindEnding(item, "-citation").Text()), raised, block);
        if (isBelow && !block.paragraph->pieces.empty())
        {
            m_notes.emplace_back(&item, around);
            block.paragraph->pieces.back().note = static_cast<int>(m_notes.size());
        }
        m_isAfterSpace = false;
    }
    else if (IsShape(name))
    {
        AddFrame(item, format, around, block);
        m_isAfterSpace = false;
    }
    else if (name == "ruby"sv)
    {
        ReadInline(item.Find("ruby-base"), format, around, block);
    }
    else if (!IsAny(name, {"annotation", "tracked-changes", "script", "hidden-text", "hidden-paragraph", "control",
                           "scene", "title", "desc", "event-listeners"}))
    {
        ReadInline(item, format, around, block); // a date, for example, as it was at last
    }
}

std::vector<Block> OdfPainter::ReadNotes(const std::vector<int>& numbers)
{
    std::vector<Block> blocks;
    const bool wasFull = SetFull(false);
    for (const int number : numbers)
    {
        const auto& [note, around] = m_notes[static_cast<size_t>(number) - 1];
        const size_t first = blocks.size();
        Around inside = around;
        inside.depth = 1;
        ReadBlocks(FindEnding(*note, "-body"), inside, blocks);
        if (blocks.size() > first && blocks[first].paragraph)
        {
            Paragraph& paragraph = *blocks[first].paragraph;
            Letters letters = paragraph.pieces.empty() ? paragraph.end : paragraph.pieces[0].letters;
            const std::wstring text = FromXml(FindEnding(*note, "-citation").Text());
            paragraph.pieces.insert(paragraph.pieces.begin(), {.text = text + L"\t", .letters = std::move(letters)});
        }
    }
    SetFull(wasFull);
    return blocks;
}

// Pictures, shapes, and texts in a frame. They are somewhere on the page, or in a line like a letter.
void OdfPainter::AddFrame(const Xml& frame, const Format& format, const Around& around, Block& block)
{
    if (around.depth > kDeepest || format.isHidden)
    {
        return;
    }
    const OdfStyles& styles = *around.styles;
    const OdfStyle style = StyleOfShape(frame, styles);
    const Frame place = MeasureShape(frame, styles, around.width);
    const D2D1_SIZE_F size = {place.Width(), place.Height()};
    const auto draw = [this, &frame, &styles, size, depth = around.depth](PrintedPage& page, float left, float top) {
        const auto outside = page.Turned();
        page.Turn(D2D1::Matrix3x2F::Translation(left, top) * *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
        DrawInside(page, frame, styles, size, depth + 1);
        page.Turn(outside);
    };
    const std::string_view anchor = frame["anchor-type"];
    if (anchor == "as-char"sv)
    {
        block.paragraph->pieces.push_back(
            {.letters = format.letters, .draw = draw, .width = size.width, .height = size.height});
        return;
    }

    constexpr auto kGroup = "graphic-properties"sv;
    const auto lengthOf = [&](std::string_view name) {
        const std::string_view own = style.Get(kGroup, name);
        return ToPoints(own.empty() ? style.Get(kGroup, "margin") : own);
    };
    const auto toFrom = [&](std::string_view relation) {
        const bool isPage = relation.starts_with("page"sv) || (relation.empty() && anchor == "page"sv);
        return relation == "page-content"sv ? Floating::From::Margins
               : isPage                     ? Floating::From::Page
                                            : Floating::From::Text;
    };
    const auto placeOf = [&](std::string_view position, std::string_view relation, float distance) {
        const std::string_view wanted = style.Get(kGroup, position);
        Floating::Place place{.from = toFrom(style.Get(kGroup, relation)), .distance = distance};
        if (IsAny(wanted, {"left", "top", "inside"}))
        {
            place.side = Side::Left;
        }
        else if (IsAny(wanted, {"center", "middle"}))
        {
            place.side = Side::Middle;
        }
        else if (IsAny(wanted, {"right", "bottom", "outside"}))
        {
            place.side = Side::Right;
        }
        return place;
    };
    const std::string_view wrap = style.Get(kGroup, "wrap");
    const bool isThrough = wrap == "run-through"sv || (wrap.empty() && !IsFrame(frame.Name()));
    Floating floating{
        .draw = draw,
        .width = size.width,
        .height = size.height,
        .across = placeOf("horizontal-pos", "horizontal-rel", place.left),
        .down = placeOf("vertical-pos", "vertical-rel", place.top),
        .text = isThrough          ? Floating::Text::IsBelowOrAbove
                : wrap == "none"sv ? Floating::Text::HasNoSpaceBeside
                                   : Floating::Text::GoesAround,
        .isBehind = isThrough && style.Get(kGroup, "run-through") == "background"sv,
        .margins = {lengthOf("margin-left"), lengthOf("margin-top"), lengthOf("margin-right"),
                    lengthOf("margin-bottom")},
    };
    (anchor == "page"sv ? m_pageFrames : block.floats).push_back(std::move(floating));
}

// --- Tables ---------------------------------------------------------------------------------------------------------

namespace
{

// Rows and columns can be in groups, and those that are the same are only written once.
void Collect(const Xml& parent, std::string_view kind, std::vector<const Xml*>& found, int depth = 0)
{
    constexpr size_t kMost = 1000;
    const std::string plural = std::string(kind) + "s";
    const std::string group = std::string(kind) + "-group";
    const std::string header = "table-header-" + std::string(kind.substr(kind.rfind('-') + 1)) + "s";
    for (const Xml& item : parent.Items())
    {
        if (item.Name() == kind)
        {
            const std::string attribute = "number-" + std::string(kind.substr(kind.rfind('-') + 1)) + "s-repeated";
            const auto count = static_cast<size_t>(std::clamp(ToNumber(item[attribute], 1), 1.0f, 200.0f));
            for (size_t i = 0; i < count && found.size() < kMost; ++i)
            {
                found.push_back(&item);
            }
        }
        else if ((item.Name() == plural || item.Name() == group || item.Name() == header) && depth < 10)
        {
            Collect(item, kind, found, depth + 1);
        }
        else if (item.Name() == "soft-page-break"sv)
        {
            found.push_back(&item);
        }
    }
}

} // namespace

void OdfPainter::ReadTable(const Xml& source, const Around& around, std::vector<Block>& blocks)
{
    if (around.depth > kDeepest)
    {
        return;
    }
    const OdfStyles& styles = *around.styles;
    const OdfStyle style = styles.Find("table", source["style-name"]);
    constexpr auto kTable = "table-properties"sv;
    if (style.Get("table-properties", "display") == "false"sv)
    {
        return;
    }
    if (m_hasLetters && around.depth == 0 &&
        (style.Get(kTable, "break-before") == "page"sv || !style.About("master-page-name").empty()))
    {
        m_isFull = true;
        return;
    }
    auto table = std::make_unique<Table>();
    std::vector<const Xml*> columns;
    Collect(source, "table-column", columns);
    const float whole = ToPoints(style.Get(kTable, "width"), around.width);
    std::vector<float> shares;
    float allShares = 0;
    for (const Xml* const column : columns)
    {
        const OdfStyle look = styles.Find("table-column", (*column)["style-name"]);
        table->columns.push_back(ToPoints(look.Get("table-column-properties", "column-width")));
        shares.push_back(ToNumber(look.Get("table-column-properties", "rel-column-width")));
        allShares += shares.back();
    }
    for (size_t i = 0; i < table->columns.size(); ++i)
    {
        const bool isShare = table->columns[i] <= 0 && allShares > 0;
        table->columns[i] = isShare                 ? whole * shares[i] / allShares
                            : table->columns[i] > 0 ? table->columns[i]
                                                    : whole / static_cast<float>(table->columns.size());
    }
    const std::string_view align = style.Get(kTable, "align");
    table->side = align == "center"sv ? Side::Middle : align == "right"sv ? Side::Right : Side::Left;
    table->left =
        align == "margins"sv || align == "left"sv || align.empty() ? ToPoints(style.Get(kTable, "margin-left")) : 0;
    const uint32_t tablePaper = ToColor(style.Get(kTable, "background-color"));

    std::vector<const Xml*> rows;
    Collect(source, "table-row", rows);
    struct Covered // by a cell in a row above
    {
        int rows = 0;
        int columns = 1;
    };
    std::map<int, Covered> covered; // by their first column
    for (const Xml* const element : rows)
    {
        if (m_isFull)
        {
            break;
        }
        if (element->Name() == "soft-page-break"sv)
        {
            m_isFull = m_hasLetters || !table->rows.empty();
            continue;
        }
        const OdfStyle look = styles.Find("table-row", (*element)["style-name"]);
        constexpr auto kRow = "table-row-properties"sv;
        const float exact = ToPoints(look.Get(kRow, "row-height"));
        const uint32_t rowPaper = ToColor(look.Get(kRow, "background-color"));
        Row row{.height = exact > 0 ? exact : ToPoints(look.Get(kRow, "min-row-height"))};
        int column = 0;
        int skipped = 0; // cells that another one in this row covers
        for (const Xml& item : element->Items())
        {
            const bool isCovered = item.Name() == "covered-table-cell"sv;
            if (!isCovered && item.Name() != "table-cell"sv)
            {
                continue;
            }
            const int repeated =
                static_cast<int>(std::clamp(ToNumber(item["number-columns-repeated"], 1), 1.0f, 200.0f));
            for (int i = 0; i < repeated && column < static_cast<int>(table->columns.size()); ++i, ++column)
            {
                if (isCovered)
                {
                    const auto above = covered.find(column);
                    if (skipped == 0 && above != covered.end() && above->second.rows > 0)
                    {
                        row.cells.push_back({.columns = above->second.columns, .isContinued = true});
                        skipped = above->second.columns;
                        --above->second.rows;
                    }
                    skipped = std::max(skipped - 1, 0);
                    continue;
                }
                const auto spanOf = [&](std::string_view name) {
                    return static_cast<int>(std::clamp(ToNumber(item[name], 1), 1.0f, 200.0f));
                };
                Cell cell{.columns = spanOf("number-columns-spanned")};
                skipped = cell.columns - 1;
                covered[column] = {spanOf("number-rows-spanned") - 1, cell.columns};

                OdfStyle own = styles.Find("table-cell", item["style-name"]);
                own.Add(styles.Find("table-cell", (*element)["default-cell-style-name"]));
                own.Add(styles.Usual("table-cell"));
                constexpr auto kCell = "table-cell-properties"sv;
                const auto sideOf = [&](std::string_view name, std::string_view side) {
                    const std::string_view one = own.Get(kCell, std::string(name) + "-" + std::string(side));
                    return one.empty() ? own.Get(kCell, name) : one;
                };
                constexpr std::array kSides = {"left"sv, "top"sv, "right"sv, "bottom"sv};
                for (size_t side = 0; side < 4; ++side)
                {
                    const std::string_view edge = sideOf("border", kSides[side]);
                    cell.edges[side] = edge.empty() ? Pen() : ToPen(edge);
                    cell.margins[side] = ToPoints(sideOf("padding", kSides[side]));
                }
                // In presentations, areas are filled like shapes.
                const std::optional<Paint> paint = ReadFill(own, "graphic-properties", styles);
                const uint32_t filled = ToColor(own.Get(kCell, "background-color"));
                cell.paper = filled != 0 ? filled : paint ? paint->color : rowPaper != 0 ? rowPaper : tablePaper;
                const std::string_view down = own.Get(kCell, "vertical-align");
                cell.side = down == "middle"sv ? Side::Middle : down == "bottom"sv ? Side::Right : Side::Left;

                Around inside = around;
                inside.paper = cell.paper != 0 ? cell.paper : around.paper;
                inside.outline = {};
                ++inside.depth;
                inside.width = -cell.margins[0] - cell.margins[2];
                for (int each = column; each < column + cell.columns && each < static_cast<int>(table->columns.size());
                     ++each)
                {
                    inside.width += table->columns[static_cast<size_t>(each)];
                }
                inside.width = std::max(inside.width, 1.0f);
                styles.Apply(own, inside.usual);
                inside.usual.paper = 0; // It is that of the cell.
                ReadBlocks(item, inside, cell.blocks);
                row.cells.push_back(std::move(cell));
            }
        }
        row.isExact = exact > 0 && look.Get(kRow, "use-optimal-row-height") == "false"sv;
        table->rows.push_back(std::move(row));
    }
    m_hasLetters = true;
    if (!table->columns.empty() && !table->rows.empty())
    {
        blocks.push_back({.table = std::move(table)});
    }
}

} // namespace lc
