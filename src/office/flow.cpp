#include "pch.h"

#include "office/flow.h"

#include <cmath>

namespace lc
{

static constexpr float kTolerance = 0.5f;

static bool IsSame(const Pen& one, const Pen& other) noexcept
{
    return one.color == other.color && one.width == other.width && one.dashes == other.dashes;
}

// Neighbours with the same frame share it.
static bool HasSameFrame(const Block& block, const Block* other) noexcept
{
    return other && other->paragraph && std::ranges::equal(block.edges, other->edges, IsSame) &&
           block.paper == other->paper && block.paragraph->left == other->paragraph->left &&
           block.paragraph->right == other->paragraph->right;
}

Flow::Flow(Typesetter& typesetter, float width, float height)
    : Flow(typesetter, {0, 0, width, height}, {0, 0, width, height}, 0, height)
{
}

Flow::Flow(Typesetter& typesetter, const Frame& page, const Frame& margins, float top, float bottom)
    : m_typesetter(typesetter), m_page(page), m_margins(margins), m_columns{{margins.left, margins.right}},
      m_begin(top), m_bottom(bottom), m_top(top), m_lowest(top)
{
}

void Flow::UseColumns(std::vector<std::pair<float, float>> columns)
{
    m_begin = m_top = m_lowest;
    m_column = 0;
    m_columns = std::move(columns);
}

void Flow::MoveTo(float top) noexcept
{
    m_top = top;
    m_lowest = std::max(m_lowest, top);
}

bool Flow::NextColumn() noexcept
{
    if (m_column + 1 >= m_columns.size())
    {
        return false;
    }
    ++m_column;
    m_top = m_begin;
    m_space = 0;
    return true;
}

// The wider part, if something is in the way
std::pair<float, float> Flow::SpaceAt(float top, float height) const noexcept
{
    auto [left, right] = m_columns[m_column];
    for (const Obstacle& obstacle : m_obstacles)
    {
        const Frame& frame = obstacle.frame;
        if (frame.bottom <= top + kTolerance || frame.top >= top + height - kTolerance || frame.right <= left ||
            frame.left >= right)
        {
            continue;
        }
        if (obstacle.isWide)
        {
            return {left, left};
        }
        const bool isRightWider = right - frame.right > frame.left - left;
        left = isRightWider ? std::max(left, frame.right) : left;
        right = isRightWider ? right : std::min(right, frame.left);
    }
    return {left, std::max(left, right)};
}

void Flow::Put(const Floating& floating)
{
    const auto [columnLeft, columnRight] = m_columns[m_column];
    const auto find = [](const Floating::Place& place, float first, float last, float length) {
        const float rest = last - first - length;
        return !place.side                  ? first + place.distance
               : *place.side == Side::Left  ? first
               : *place.side == Side::Right ? first + rest
                                            : first + rest / 2;
    };
    const bool isOnPage = floating.across.from == Floating::From::Page;
    const bool isInMargins = floating.across.from == Floating::From::Margins;
    const float left = find(floating.across,
                            isOnPage      ? m_page.left
                            : isInMargins ? m_margins.left
                                          : columnLeft,
                            isOnPage      ? m_page.right
                            : isInMargins ? m_margins.right
                                          : columnRight,
                            floating.width);
    const bool isBesideText = floating.down.from == Floating::From::Text;
    const Frame& area = floating.down.from == Floating::From::Page ? m_page : m_margins;
    float top = find(floating.down, isBesideText ? m_top : area.top, isBesideText ? m_top : area.bottom,
                     isBesideText ? 0 : floating.height);
    // It stays on the page, if that is possible.
    top = std::max(std::min(top, m_page.bottom - floating.height), std::min(top, m_page.top));
    Add(floating.isBehind ? Layer::Behind : Layer::Above,
        [draw = floating.draw, left, top](PrintedPage& page, float x, float y) { draw(page, left + x, top + y); });
    if (floating.text != Floating::Text::IsBelowOrAbove)
    {
        const auto& margins = floating.margins;
        m_obstacles.push_back({.frame = {left - margins[0], top - margins[1], left + floating.width + margins[2],
                                         top + floating.height + margins[3]},
                               .isWide = floating.text == Floating::Text::HasNoSpaceBeside});
    }
}

bool Flow::Put(std::span<const Block> blocks)
{
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        const Block* const previous = i > 0 ? &blocks[i - 1] : nullptr;
        const Block* const next = i + 1 < blocks.size() ? &blocks[i + 1] : nullptr;
        const bool isPut = blocks[i].table ? PutTable(*blocks[i].table) : PutParagraph(blocks[i], previous, next);
        if (!isPut)
        {
            return false;
        }
    }
    return true;
}

bool Flow::PutParagraph(const Block& block, const Block* previous, const Block* next)
{
    const Paragraph& paragraph = *block.paragraph;
    const auto isSame = [&](const Block* other) {
        return block.isCloseToSame && other && other->paragraph && other->style == block.style;
    };
    const bool isLargerEnough = m_isSpaceAutomatic && paragraph.isBeforeAutomatic;
    m_top += isSame(previous) ? 0 : isLargerEnough ? std::max(m_space, paragraph.before) : m_space + paragraph.before;
    m_space = 0;
    const auto sizes = [&] {
        return std::array{m_things[0].size(), m_things[1].size(), m_things[2].size(), m_obstacles.size()};
    };
    const std::array<size_t, 4> before = sizes();
    for (const Floating& floating : block.floats)
    {
        Put(floating);
    }
    const float edge = block.edges[1].IsNothing() || HasSameFrame(block, previous) ? 0 : block.distances[1];
    m_top += edge;

    const float width = m_columns[m_column].second - m_columns[m_column].first;
    const float begin = m_top;
    const std::vector<Line> lines = m_typesetter.Set(paragraph, width, [&](float top, float height) {
        const auto [left, right] = SpaceAt(begin + top, height);
        return std::pair(left - m_columns[m_column].first, right - m_columns[m_column].first);
    });
    float first = m_top - edge; // of what is in this column
    float moved = begin;        // where the paragraph would begin if all of it was in this column
    bool isAtBeginning = true;
    for (const Line& line : lines)
    {
        const float bottom = moved + line.top + line.height;
        if (bottom > m_bottom + kTolerance)
        {
            DrawAround(block, first, m_top, isAtBeginning, false);
            const bool isNothingThere = &line == lines.data();
            if (!NextColumn())
            {
                if (isNothingThere)
                {
                    // What is beside it is also on the next page.
                    for (size_t layer = 0; layer < m_things.size(); ++layer)
                    {
                        m_things[layer].resize(before[layer]);
                    }
                }
                return false;
            }
            isAtBeginning = false;
            first = m_top;
            moved = m_top - line.top;
        }
        const float left = m_columns[m_column].first;
        m_width = std::max(m_width, line.left + line.width);
        m_enough = std::max(m_enough, paragraph.left + line.width + paragraph.right);
        for (const Line::Part& part : line.parts)
        {
            if (part.piece->note != 0)
            {
                m_notes.push_back(part.piece->note);
            }
        }
        Add(Layer::Text, [line, left, top = moved + line.top](PrintedPage& page, float x, float y) {
            Typesetter::Draw(page, line, left + x, top + y);
        });
        MoveTo(moved + line.top + line.height);
    }
    const bool isLast = !HasSameFrame(block, next);
    MoveTo(m_top + (block.edges[3].IsNothing() || !isLast ? 0 : block.distances[3]));
    DrawAround(block, first, m_top, isAtBeginning && !HasSameFrame(block, previous), isLast);
    m_space = isSame(next) ? 0 : paragraph.after;
    m_isSpaceAutomatic = paragraph.isAfterAutomatic;
    return true;
}

void Flow::DrawAround(const Block& block, float top, float bottom, bool isFirst, bool isLast)
{
    const bool hasEdges = std::ranges::any_of(block.edges, [](const Pen& pen) { return !pen.IsNothing(); });
    if ((block.paper >> 24 == 0 && !hasEdges) || bottom <= top)
    {
        return;
    }
    const Paragraph& paragraph = *block.paragraph;
    const auto [columnLeft, columnRight] = m_columns[m_column];
    const Frame frame = {columnLeft + paragraph.left + std::min(paragraph.first, 0.0f) - block.distances[0], top,
                         columnRight - paragraph.right + block.distances[2], bottom};
    Sides<Pen> edges = block.edges;
    edges[1] = isFirst ? edges[1] : Pen();
    edges[3] = isLast ? edges[3] : Pen();
    Add(Layer::Behind,
        [paper = block.paper, frame](PrintedPage& page, float x, float y) { page.Fill(frame.Moved(x, y), paper); });
    Add(Layer::Text, [edges, frame](PrintedPage& page, float x, float y) {
        const auto [left, top, right, bottom] = frame.Moved(x, y);
        page.DrawLine({left, top}, {left, bottom}, edges[0]);
        page.DrawLine({left, top}, {right, top}, edges[1]);
        page.DrawLine({right, top}, {right, bottom}, edges[2]);
        page.DrawLine({left, bottom}, {right, bottom}, edges[3]);
    });
}

bool Flow::PutTable(const Table& table)
{
    struct Content
    {
        const Cell* cell = nullptr;
        std::shared_ptr<Flow> flow;
        float left = 0;
        float right = 0;
        float top = 0;
        size_t column = 0;

        // What it needs, with the space around it
        float Height() const { return flow->Bottom() + cell->margins[1] + cell->margins[3]; }
    };

    m_top += m_space;
    m_space = 0;
    // With something beside it, a table begins below that.
    std::vector<float> places = {0};
    std::ranges::for_each(table.columns, [&](float column) { places.push_back(places.back() + column); });
    m_enough = std::max(m_enough, table.left + places.back());
    const auto isContinued = [&](size_t row, size_t column) {
        size_t place = row < table.rows.size() ? static_cast<size_t>(table.rows[row].skipped) : 0;
        for (const Cell& cell : row < table.rows.size() ? std::span(table.rows[row].cells) : std::span<const Cell>())
        {
            if (place == column)
            {
                return cell.isContinued;
            }
            place += static_cast<size_t>(cell.columns);
        }
        return false;
    };

    std::vector<Content> open; // cells that go on in the next row
    for (size_t row = 0; row < table.rows.size(); ++row)
    {
        const Row& current = table.rows[row];
        if (m_top + kTolerance >= m_bottom && !NextColumn())
        {
            return false;
        }
        const auto [columnLeft, columnRight] = m_columns[m_column];
        const float rest = columnRight - columnLeft - places.back();
        const float left = columnLeft + (table.side == Side::Middle  ? rest / 2
                                         : table.side == Side::Right ? rest
                                                                     : table.left);
        const float available = m_bottom - m_top;
        bool isFull = false;
        size_t place = static_cast<size_t>(std::max(current.skipped, 0));
        float height = current.height;
        for (const Cell& cell : current.cells)
        {
            const size_t last = place + static_cast<size_t>(std::max(cell.columns, 1));
            if (last >= places.size())
            {
                break;
            }
            if (!cell.isContinued)
            {
                Content content{.cell = &cell,
                                .left = left + places[place],
                                .right = left + places[last],
                                .top = m_top,
                                .column = place};
                const float width = content.right - content.left - cell.margins[0] - cell.margins[2];
                content.flow = std::make_shared<Flow>(m_typesetter, std::max(width, 1.0f),
                                                      std::max(available - cell.margins[1] - cell.margins[3], 1.0f));
                isFull = !content.flow->Put(cell.blocks) || isFull;
                open.push_back(std::move(content));
            }
            place = last;
        }
        const auto endsHere = [&](const Content& content) { return !isContinued(row + 1, content.column); };
        for (const Content& content : open)
        {
            if (endsHere(content) && !current.isExact)
            {
                height = std::max(height, content.Height() - (m_top - content.top));
            }
        }
        isFull = isFull || height > available + kTolerance;
        height = std::min(height, available);
        const float bottom = m_top + height;
        for (const Content& content : open)
        {
            if (!endsHere(content) && !isFull && row + 1 < table.rows.size())
            {
                continue;
            }
            const Cell& cell = *content.cell;
            const Frame frame = {content.left, content.top, content.right, bottom};
            const float unused = std::max(frame.Height() - content.Height(), 0.0f);
            const float down = cell.side == Side::Middle ? unused / 2 : cell.side == Side::Right ? unused : 0;
            Add(Layer::Behind, [frame, paper = cell.paper](PrintedPage& page, float x, float y) {
                page.Fill(frame.Moved(x, y), paper);
            });
            const D2D1_POINT_2F inside = {frame.left + cell.margins[0], frame.top + cell.margins[1] + down};
            for (const Layer layer : {Layer::Behind, Layer::Text, Layer::Above})
            {
                for (const Thing& thing : content.flow->m_things[static_cast<size_t>(layer)])
                {
                    Add(layer, [thing, inside](PrintedPage& page, float x, float y) {
                        thing(page, inside.x + x, inside.y + y);
                    });
                }
            }
            Add(Layer::Text, [frame, edges = cell.edges](PrintedPage& page, float x, float y) {
                const auto [cellLeft, top, right, bottom] = frame.Moved(x, y);
                page.DrawLine({cellLeft, top}, {cellLeft, bottom}, edges[0]);
                page.DrawLine({cellLeft, top}, {right, top}, edges[1]);
                page.DrawLine({right, top}, {right, bottom}, edges[2]);
                page.DrawLine({cellLeft, bottom}, {right, bottom}, edges[3]);
            });
        }
        std::erase_if(open, endsHere);
        MoveTo(bottom);
        if (isFull && !NextColumn())
        {
            return false;
        }
    }
    return true;
}

void Flow::Draw(PrintedPage& page, float left, float top) const
{
    for (const std::vector<Thing>& layer : m_things)
    {
        std::ranges::for_each(layer, [&](const Thing& thing) { thing(page, left, top); });
    }
}

LaidText::LaidText(Typesetter& typesetter, std::vector<Block> blocks, float width)
    : m_blocks(std::make_shared<const std::vector<Block>>(std::move(blocks))),
      m_flow(std::make_shared<Flow>(typesetter, std::max(width, 1.0f)))
{
    m_flow->Put(*m_blocks);
}

void LaidText::Draw(PrintedPage& page, const Frame& frame, Side side) const
{
    const float unused = frame.Height() - Height();
    Draw(page, frame.left, frame.top + (side == Side::Middle ? unused / 2 : side == Side::Right ? unused : 0));
}

void DrawWithNotes(PrintedPage& page, Typesetter& typesetter, const Frame& margins, float top, float bottom,
                   const std::function<std::unique_ptr<Flow>(float bottom)>& lay,
                   const std::function<std::vector<Block>(const std::vector<int>& notes)>& read)
{
    std::unique_ptr<Flow> flow = lay(bottom);
    if (!flow->Notes().empty())
    {
        // With less space, some of them are on the next page.
        constexpr float kLeast = 20;
        constexpr float kLine = 144;
        const LaidText all(typesetter, read(flow->Notes()), margins.Width());
        flow = lay(std::max(bottom - all.Height(), top + kLeast));
        const LaidText notes(typesetter, read(flow->Notes()), margins.Width());
        const float place = bottom - notes.Height();
        notes.Draw(page, margins.left, place);
        page.DrawLine({margins.left, place}, {margins.left + kLine, place}, {0xff000000, 0.5f});
    }
    flow->Draw(page, 0, 0);
}

} // namespace lc
