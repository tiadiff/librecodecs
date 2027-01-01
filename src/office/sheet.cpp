#include "pch.h"

#include "office/sheet.h"

#include <cmath>
#include <set>

namespace lc
{
namespace
{

constexpr float kPoints = 0.75f;  // of a pixel, in which Excel counts
constexpr float kEdge = 2;        // between a line and the letters
constexpr float kTitleWidth = 22; // of the numbers at the left, and of the letters above
constexpr float kTitleHeight = 13;

std::wstring NameOfColumn(int column)
{
    std::wstring name;
    for (int rest = column + 1; rest > 0; rest = (rest - 1) / 26)
    {
        name.insert(name.begin(), static_cast<wchar_t>(L'A' + (rest - 1) % 26));
    }
    return name;
}

class SheetPainter
{
public:
    SheetPainter(const Sheet& sheet, Typesetter& typesetter) : m_sheet(sheet), m_typesetter(typesetter)
    {
        FindLast();
        FindPlaces();
    }

    std::unique_ptr<PrintedPage> Draw()
    {
        std::vector<Frame> frames;
        D2D1_POINT_2F end = {m_columns.back(), m_rows.back()};
        for (const SheetDrawing& drawing : m_sheet.drawings)
        {
            constexpr float kMore = 6;
            const D2D1_POINT_2F first = PlaceOf(drawing.first);
            const D2D1_POINT_2F last =
                drawing.size ? D2D1_POINT_2F{first.x + drawing.size->width, first.y + drawing.size->height}
                             : PlaceOf(drawing.last);
            frames.push_back({first.x, first.y, last.x, last.y});
            end = {std::max(end.x, last.x + kMore), std::max(end.y, last.y + kMore)};
        }

        // A small table becomes larger, and only the beginning of a large one is seen. Charts need more space.
        constexpr float kNarrowest = 210;
        constexpr float kWidest = 560;
        constexpr float kWidestWithDrawings = 800;
        const float left = m_sheet.hasTitles ? kTitleWidth : 0;
        const float top = m_sheet.hasTitles ? kTitleHeight : 0;
        const float width = std::clamp(left + end.x, kNarrowest, frames.empty() ? kWidest : kWidestWithDrawings);
        const float height = std::clamp(top + end.y, width * 0.55f, width);
        auto page = std::make_unique<PrintedPage>(width, height);
        m_visible = {0, 0, width - left, height - top};
        page->Turn(D2D1::Matrix3x2F::Translation(left, top));
        DrawPaper(*page);
        DrawEdges(*page);
        DrawCells(*page);
        for (size_t i = 0; i < frames.size(); ++i)
        {
            if (IsVisible(frames[i]))
            {
                m_sheet.drawings[i].draw(*page, frames[i]);
            }
        }
        page->Turn(D2D1::Matrix3x2F::Identity());
        if (m_sheet.hasTitles)
        {
            DrawTitles(*page, width, height);
        }
        return page;
    }

private:
    // --- Where everything is ----------------------------------------------------------------------------------------

    void FindLast()
    {
        const auto widen = [&](const CellPlace& place) {
            m_last.row = std::max(m_last.row, std::min(place.row, Sheet::kMostRows - 1));
            m_last.column = std::max(m_last.column, std::min(place.column, Sheet::kMostColumns - 1));
        };
        for (const auto& [place, cell] : m_sheet.cells)
        {
            const CellLook& look = LookOf(cell);
            const bool isSeen = cell.kind != SheetCell::Kind::Nothing || look.paper != 0 ||
                                std::ranges::any_of(look.edges, [](const Pen& pen) { return !pen.IsNothing(); });
            if (isSeen)
            {
                widen(place);
            }
        }
        for (const CellArea& area : m_sheet.merged)
        {
            if (m_sheet.cells.contains(area.first))
            {
                widen(area.last);
            }
        }
    }

    void FindPlaces()
    {
        const auto lengthOf = [](const std::map<int, Sheet::Length>& lengths, int index) {
            const auto found = lengths.find(index);
            return found != lengths.end() ? found->second : Sheet::Length();
        };
        // In a damaged file, a row can be less high than nothing. Then nobody would ever get below it.
        const auto inside = [](float points) {
            constexpr float kLongest = 10'000;
            return std::clamp(points, 0.0f, kLongest);
        };
        // One more than there are, so that a small table is not cut off.
        m_columns = {0};
        for (int i = 0; i <= std::min(m_last.column + 1, Sheet::kMostColumns - 1); ++i)
        {
            const Sheet::Length length = lengthOf(m_sheet.columns, i);
            const float width = length.points ? *length.points : std::max(m_sheet.usualWidth, NeededWidth(i));
            m_columns.push_back(m_columns.back() + (length.isHidden ? 0 : inside(width)));
        }
        m_rows = {0};
        constexpr float kEnough = 1200; // Nobody sees what is below.
        for (int i = 0; i <= std::min(m_last.row + 1, Sheet::kMostRows - 1) && m_rows.back() < kEnough; ++i)
        {
            const Sheet::Length length = lengthOf(m_sheet.rows, i);
            const float height = length.isHidden ? 0
                                 : length.points ? *length.points
                                                 : std::max(m_sheet.usualHeight, NeededHeight(i));
            m_rows.push_back(m_rows.back() + inside(height));
        }
    }

    // Many programs do not say how wide a column is. Then Excel does not show dates, but we do.
    float NeededWidth(int column)
    {
        constexpr int kEnough = 60;
        constexpr float kMost = 150;
        float width = 0;
        for (int row = 0; row < kEnough; ++row)
        {
            const auto cell = m_sheet.cells.find({row, column});
            if (cell != m_sheet.cells.end() && cell->second.kind == SheetCell::Kind::Number &&
                LookOf(cell->second).format != "General" && !FindMerged({row, column}))
            {
                const Paragraph paragraph = MakeParagraph(cell->second, LookOf(cell->second), 0);
                const float needed = paragraph.pieces.empty()
                                         ? 0
                                         : m_typesetter.WidthOf(paragraph.pieces[0].text, paragraph.pieces[0].letters);
                width = std::max(width, needed + 2 * kEdge);
            }
        }
        return std::min(width, kMost);
    }

    // Programs that do not know how high letters are leave it to Excel.
    float NeededHeight(int row)
    {
        float height = 0;
        for (auto cell = m_sheet.cells.lower_bound({row, 0}); cell != m_sheet.cells.end() && cell->first.row == row;
             ++cell)
        {
            const CellLook& look = LookOf(cell->second);
            if (cell->first.column + 1 >= static_cast<int>(m_columns.size()) || FindMerged(cell->first) ||
                cell->second.kind == SheetCell::Kind::Nothing)
            {
                continue;
            }
            float needed = m_typesetter.HeightOf(look.letters) + 0.5f;
            if (look.isWrapped)
            {
                const auto column = static_cast<size_t>(cell->first.column);
                const float width = m_columns[column + 1] - m_columns[column] - 2 * kEdge;
                const Paragraph paragraph = MakeParagraph(cell->second, look, 0);
                needed = 0;
                for (const Line& line : m_typesetter.Set(paragraph, std::max(width, 1.0f)))
                {
                    needed += line.height;
                }
            }
            height = std::max(height, needed);
        }
        constexpr float kHighest = 409;
        return std::min(height, kHighest);
    }

    // Behind the last one that somebody uses, all are like the last one.
    static float PlaceOf(const std::vector<float>& places, size_t index) noexcept
    {
        if (index < places.size())
        {
            return places[index];
        }
        const float last = places.back() - places[places.size() - 2];
        return places.back() + std::max(last, 12.0f) * static_cast<float>(index + 1 - places.size());
    }

    D2D1_POINT_2F PlaceOf(const SheetDrawing::Corner& corner) const noexcept
    {
        static constexpr int kMost = 10'000;
        const auto find = [](const std::vector<float>& places, int index, float points, float share) {
            const auto place = static_cast<size_t>(std::clamp(index, 0, kMost));
            const float begin = PlaceOf(places, place);
            return begin + points + share * (PlaceOf(places, place + 1) - begin);
        };
        return {find(m_columns, corner.column, corner.x, corner.shareX),
                find(m_rows, corner.row, corner.y, corner.shareY)};
    }

    const CellArea* FindMerged(const CellPlace& place) const noexcept
    {
        const auto found = std::ranges::find_if(m_sheet.merged, [&](const CellArea& area) { return area.Has(place); });
        return found != m_sheet.merged.end() ? &*found : nullptr;
    }

    Frame FrameOf(const CellArea& area) const noexcept
    {
        const auto at = [](const std::vector<float>& places, int index) {
            return places[static_cast<size_t>(std::clamp(index, 0, static_cast<int>(places.size()) - 1))];
        };
        return {at(m_columns, area.first.column), at(m_rows, area.first.row), at(m_columns, area.last.column + 1),
                at(m_rows, area.last.row + 1)};
    }

    bool IsVisible(const Frame& frame) const noexcept
    {
        return frame.left < m_visible.right && frame.top < m_visible.bottom && frame.Width() > 0 && frame.Height() > 0;
    }

    // --- How everything looks ---------------------------------------------------------------------------------------

    const CellLook& LookOf(const SheetCell& cell) const noexcept
    {
        static const CellLook kUsual;
        return cell.look < m_sheet.looks.size() ? m_sheet.looks[cell.look] : kUsual;
    }

    // With what the area changes in which it is, if the cell itself says nothing about it
    CellLook LookOf(const CellPlace& place, const SheetCell& cell) const
    {
        CellLook look = LookOf(cell);
        constexpr uint32_t kBlack = 0xff000000;
        for (const Sheet::StyledArea& styled : m_sheet.styled)
        {
            if (!styled.area.Has(place))
            {
                continue;
            }
            const Pen line = {styled.color, 0.75f};
            const int row = place.row - styled.area.first.row;
            if (styled.hasTitles && row == 0)
            {
                look.paper = look.paper != 0 ? look.paper : styled.isStrong ? styled.color : 0;
                look.letters.isBold = true;
                look.letters.color = styled.isStrong && look.letters.color == kBlack ? 0xffffffff : look.letters.color;
                look.edges[3] = look.edges[3].IsNothing() ? line : look.edges[3];
                continue;
            }
            const bool isStripe = styled.hasStripes && (row - (styled.hasTitles ? 1 : 0)) % 2 == 0;
            const float tint = isStripe && styled.isColored ? 0.6f : 0.8f;
            if (look.paper == 0 && (isStripe || styled.isColored))
            {
                look.paper = ChangeTint(styled.color, tint);
            }
            if (place.row == styled.area.last.row && look.edges[3].IsNothing())
            {
                look.edges[3] = line;
            }
        }
        return look;
    }

    // --- Paper and lines --------------------------------------------------------------------------------------------

    void DrawPaper(PrintedPage& page)
    {
        if (m_sheet.hasGrid)
        {
            const Pen pen = {0xffd9d9d9, 0.5f};
            for (size_t i = 1; PlaceOf(m_columns, i) <= m_visible.right; ++i)
            {
                const float x = PlaceOf(m_columns, i);
                page.DrawLine({x, 0}, {x, m_visible.bottom}, pen);
            }
            for (size_t i = 1; PlaceOf(m_rows, i) <= m_visible.bottom; ++i)
            {
                const float y = PlaceOf(m_rows, i);
                page.DrawLine({0, y}, {m_visible.right, y}, pen);
            }
        }
        std::set<CellPlace> done;
        for (const auto& [place, cell] : m_sheet.cells)
        {
            const CellArea* const merged = FindMerged(place);
            if (merged && !done.insert(merged->first).second)
            {
                continue;
            }
            const Frame frame = FrameOf(merged ? *merged : CellArea{place, place});
            const uint32_t paper = LookOf(place, cell).paper;
            if (IsVisible(frame) && (paper != 0 || merged))
            {
                page.Fill(frame, paper != 0 ? paper : 0xffffffff);
            }
        }
    }

    void DrawEdges(PrintedPage& page)
    {
        for (const auto& [place, cell] : m_sheet.cells)
        {
            const Frame frame = FrameOf({place, place});
            if (!IsVisible(frame))
            {
                continue;
            }
            const CellArea* const merged = FindMerged(place);
            const CellLook look = LookOf(place, cell);
            const auto [left, top, right, bottom] = frame;
            // There are no lines inside of cells that have become one.
            if (!merged || place.column == merged->first.column)
            {
                page.DrawLine({left, top}, {left, bottom}, look.edges[0]);
            }
            if (!merged || place.row == merged->first.row)
            {
                page.DrawLine({left, top}, {right, top}, look.edges[1]);
            }
            if (!merged || place.column == merged->last.column)
            {
                page.DrawLine({right, top}, {right, bottom}, look.edges[2]);
            }
            if (!merged || place.row == merged->last.row)
            {
                page.DrawLine({left, bottom}, {right, bottom}, look.edges[3]);
            }
        }
    }

    // --- Letters ----------------------------------------------------------------------------------------------------

    // What is in a cell, in the way in which it is seen. Without a width, it can be as wide as it wants.
    Paragraph MakeParagraph(const SheetCell& cell, const CellLook& look, float width)
    {
        Paragraph paragraph{.end = look.letters, .isWrapped = look.isWrapped};
        if (cell.kind != SheetCell::Kind::Number)
        {
            for (const SheetCell::Part& part : cell.parts)
            {
                paragraph.pieces.push_back({.text = part.text, .letters = part.letters.value_or(look.letters)});
            }
            return paragraph;
        }
        Letters letters = look.letters;
        std::wstring text;
        if (look.format == "General" || look.format == "@" || look.format.empty())
        {
            // As many digits as there is space for
            int digits = 11;
            text = WriteGeneral(cell.number, digits, m_signs);
            while (width > 0 && digits > 2 && text.find_first_of(L".,E") != text.npos &&
                   m_typesetter.WidthOf(text, letters) > width)
            {
                text = WriteGeneral(cell.number, --digits, m_signs);
            }
        }
        else
        {
            WrittenNumber written = WriteNumber(cell.number, look.format, m_signs, m_sheet.isFrom1904);
            text = std::move(written.text);
            letters.color = written.color != 0 ? written.color : letters.color;
        }
        if (width > 0 && !text.empty() && m_typesetter.WidthOf(text, letters) > width + 2 * kEdge)
        {
            // Half a number would be wrong.
            const float mark = std::max(m_typesetter.WidthOf(L"#", letters), 1.0f);
            text = std::wstring(static_cast<size_t>(std::clamp(width / mark, 1.0f, 200.0f)), L'#');
        }
        if (!text.empty())
        {
            paragraph.pieces.push_back({.text = std::move(text), .letters = letters});
        }
        return paragraph;
    }

    bool IsEmpty(const CellPlace& place) const
    {
        const auto cell = m_sheet.cells.find(place);
        return cell == m_sheet.cells.end() || cell->second.kind == SheetCell::Kind::Nothing;
    }

    void DrawCells(PrintedPage& page)
    {
        for (const auto& [place, cell] : m_sheet.cells)
        {
            const CellArea* const merged = FindMerged(place);
            const Frame frame = FrameOf(merged ? *merged : CellArea{place, place});
            if ((merged && merged->first != place) || !IsVisible(frame) || cell.kind == SheetCell::Kind::Nothing)
            {
                continue;
            }
            const CellLook look = LookOf(place, cell);
            Paragraph paragraph = MakeParagraph(cell, look, look.turned != 0 ? 0 : frame.Width() - 2 * kEdge);
            const bool isUsual = look.across == CellLook::Across::Usual;
            paragraph.side =
                look.across == CellLook::Across::Middle || (isUsual && cell.kind == SheetCell::Kind::Truth)
                    ? Side::Middle
                : look.across == CellLook::Across::Right || (isUsual && cell.kind == SheetCell::Kind::Number)
                    ? Side::Right
                    : Side::Left;
            DrawLetters(page, paragraph, look, place, frame, cell.kind == SheetCell::Kind::Number);
        }
        page.LookThrough(std::nullopt);
    }

    // Long texts go on above the next cells, if there is nothing in them.
    Frame FindWindow(const CellPlace& place, const Frame& frame, Side side, float more) const
    {
        Frame window = frame;
        const float right = side == Side::Left ? more : side == Side::Middle ? more / 2 : 0;
        const float left = more - right;
        const int count = static_cast<int>(m_columns.size()) - 1;
        for (int next = place.column + 1;
             window.right < frame.right + right + kEdge && next < count && IsEmpty({place.row, next}); ++next)
        {
            window.right = m_columns[static_cast<size_t>(next) + 1];
        }
        for (int next = place.column - 1; window.left > frame.left - left && next >= 0 && IsEmpty({place.row, next});
             --next)
        {
            window.left = m_columns[static_cast<size_t>(next)];
        }
        window.right = place.column + 2 >= count ? std::max(m_visible.right, window.right) : window.right;
        return window;
    }

    void DrawLetters(PrintedPage& page, const Paragraph& paragraph, const CellLook& look, const CellPlace& place,
                     const Frame& frame, bool isNumber)
    {
        constexpr float kIndent = 6.75f;
        const bool isTurned = look.turned != 0;
        const float indent = static_cast<float>(look.indent) * kIndent;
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
        const bool isLong = !look.isWrapped && !isNumber && !isTurned && widest > space;
        page.LookThrough(isLong ? FindWindow(place, frame, paragraph.side, widest - space) : frame);

        const float across = isTurned ? frame.Width() : frame.Height();
        const float unused = across - height;
        const float down = look.down == CellLook::Down::Top      ? 1
                           : look.down == CellLook::Down::Middle ? unused / 2
                                                                 : unused - 1;
        const auto outside = page.Turned();
        float left = frame.left;
        float y = frame.top + (look.isWrapped && unused < 0 ? 0 : down);
        if (isTurned)
        {
            const D2D1_POINT_2F middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
            page.Turn(Rotation(look.turned, middle) * *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
            page.LookThrough(std::nullopt);
            left = middle.x - width / 2;
            y = middle.y - across / 2 + unused / 2;
        }
        left += kEdge + (paragraph.side == Side::Left ? indent : 0);
        for (const Line& line : lines)
        {
            Typesetter::Draw(page, line, left, y);
            y += line.height;
        }
        page.Turn(outside);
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
            const Paragraph paragraph{.pieces = {{.text = text, .letters = letters}},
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

    const Sheet& m_sheet;
    Typesetter& m_typesetter;
    const NumberSigns m_signs = NumberSigns::OfUser();
    CellPlace m_last;             // that is used
    std::vector<float> m_columns; // where they begin, and where the last one ends
    std::vector<float> m_rows;
    Frame m_visible;
};

} // namespace

uint32_t UsualColor(int index, uint32_t usual) noexcept
{
    constexpr std::array<uint32_t, 56> kPalette = {
        0x000000, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0xff00ff, 0x00ffff, 0x800000, 0x008000,
        0x000080, 0x808000, 0x800080, 0x008080, 0xc0c0c0, 0x808080, 0x9999ff, 0x993366, 0xffffcc, 0xccffff,
        0x660066, 0xff8080, 0x0066cc, 0xccccff, 0x000080, 0xff00ff, 0xffff00, 0x00ffff, 0x800080, 0x800000,
        0x008080, 0x0000ff, 0x00ccff, 0xccffff, 0xccffcc, 0xffff99, 0x99ccff, 0xff99cc, 0xcc99ff, 0xffcc99,
        0x3366ff, 0x33cccc, 0x99cc00, 0xffcc00, 0xff9900, 0xff6600, 0x666699, 0x969696, 0x003366, 0x339966,
        0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333,
    };
    switch (index)
    {
    case 0x40: // the letters in a window
    case 0x51: // and in a note
        return 0xff000000;
    case 0x41: // and what is behind them
        return 0xffffffff;
    case 0x50:
        return 0xffffffe1;
    default:
        break;
    }
    // The first eight colours are there twice.
    const int place = index < 8 ? index : index - 8;
    return place >= 0 && place < static_cast<int>(kPalette.size()) ? kPalette[static_cast<size_t>(place)] | 0xff000000
                                                                   : usual;
}

uint32_t ChangeTint(uint32_t color, float tint) noexcept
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

float WidthOfColumn(float letters, const Letters& usual, Typesetter& typesetter)
{
    const float digit = std::max(std::round(typesetter.WidthOf(L"0", usual) / kPoints), 1.0f);
    return std::trunc((256 * letters + std::trunc(128 / digit)) / 256 * digit) * kPoints;
}

std::unique_ptr<PrintedPage> DrawSheet(const Sheet& sheet, Typesetter& typesetter)
{
    return SheetPainter(sheet, typesetter).Draw();
}

} // namespace lc
