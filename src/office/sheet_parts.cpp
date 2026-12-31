#include "pch.h"

#include "office/sheet_parts.h"
#include "office/chart.h"

#include <charconv>

namespace lc
{

using namespace std::string_view_literals;

static constexpr uint32_t kBlack = 0xff000000;

uint32_t ColorOfTheme(int index, const Theme& theme) noexcept
{
    constexpr const char* kNames[] = {"lt1",     "dk1",     "lt2",     "dk2",     "accent1", "accent2",
                                      "accent3", "accent4", "accent5", "accent6", "hlink",   "folHlink"};
    return theme.ColorOf(kNames[std::clamp(index, 0, 11)]);
}

std::optional<Sheet::StyledArea> StyleOfTable(std::string_view name, const Theme& theme) noexcept
{
    constexpr std::string_view kBegin = "TableStyle";
    if (!name.starts_with(kBegin))
    {
        return std::nullopt;
    }
    name.remove_prefix(kBegin.size());
    const std::string_view digits = name.substr(std::min(name.find_first_of("0123456789"), name.size()));
    int number = 1;
    std::from_chars(digits.data(), digits.data() + digits.size(), number);
    constexpr const char* kAccents[] = {"", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6"};
    const int accent = std::max(number - 1, 0) % 7;
    const bool isSecond = number > 7 && number < 15;
    return Sheet::StyledArea{.color = accent == 0 ? kBlack : theme.ColorOf(kAccents[accent]),
                             .isStrong = !name.starts_with("Light"sv) || isSecond,
                             .isColored = name.starts_with("Medium"sv) && isSecond};
}

SheetDrawings::SheetDrawings(const ZipFile& archive, const Theme& theme, Typesetter& typesetter)
    : m_archive(archive), m_theme(theme), m_typesetter(typesetter)
{
}

void SheetDrawings::Read(std::string file, Sheet& sheet)
{
    constexpr size_t kMostElements = 400'000;
    constexpr size_t kMostParts = 10; // Usually, there is only one. Some programs mention it twice.
    if (m_parts.size() >= kMostParts || std::ranges::find(m_parts, file, &Part::Name) != m_parts.end())
    {
        return;
    }
    const Part& part = m_parts.emplace_back(m_archive, std::move(file), kMostElements);
    for (const Xml& anchor : part.Root().Items())
    {
        const auto readCorner = [&](const Xml& corner) {
            const auto number = [&](const char* name) { return static_cast<int>(ToNumber(corner.Find(name).Text())); };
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
        drawing.draw = [this, &anchor, &part](PrintedPage& page, const Frame& frame) {
            DrawItems(page, anchor, {m_archive, part, m_theme}, frame);
        };
        sheet.drawings.push_back(std::move(drawing));
    }
}

void SheetDrawings::DrawItems(PrintedPage& page, const Xml& anchor, const Artist& artist, const Frame& frame)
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
            DrawText(page, item.Find("txBody"), shape.text, item.Find("style"));
        }
        else if (name == "AlternateContent"sv)
        {
            DrawItems(page, item.Find("Choice"), artist, frame);
        }
    }
}

void SheetDrawings::DrawText(PrintedPage& page, const Xml& body, const Frame& frame, const Xml& style)
{
    const auto isOn = [](std::string_view value) { return value == "1"sv || value == "true"sv; };
    std::vector<Paragraph> paragraphs;
    float height = 0;
    for (const Xml& paragraph : body.Items())
    {
        if (paragraph.Name() != "p"sv)
        {
            continue;
        }
        Letters letters = {.font = m_theme.Font(false), .size = 11, .color = kBlack};
        const uint32_t usual = ReadColor(style.Find("fontRef"), m_theme);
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
            own.isBold = isOn(look["b"]);
            own.isItalic = isOn(look["i"]);
            const uint32_t color = ReadColor(look.Find("solidFill"), m_theme);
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

} // namespace lc
