#include "pch.h"

#include "office/rows.h"

#include <cmath>

namespace lc
{

// Every row has columns of its own, but a table has the same ones for all of them.
Block MakeTable(std::vector<OldRow>& rows)
{
    std::vector<float> places;
    const auto add = [&](float place) {
        // Rows that were pulled into line by hand are a little off.
        const auto isThis = [&](float other) { return std::abs(other - place) < 1.5f; };
        if (std::ranges::none_of(places, isThis))
        {
            places.push_back(place);
        }
    };
    for (const OldRow& row : rows)
    {
        add(row.look.left);
        std::ranges::for_each(row.look.cells, [&](const RowLook::CellLook& cell) { add(cell.right); });
    }
    std::ranges::sort(places);
    const auto indexOf = [&](float place) {
        const auto closest = std::ranges::min_element(places, {}, [&](float other) { return std::abs(other - place); });
        return static_cast<int>(closest - places.begin());
    };
    Block block{.table = std::make_unique<Table>()};
    Table& table = *block.table;
    table.left = places.empty() ? 0 : places[0];
    table.side = rows.empty() ? Side::Left : rows[0].look.side;
    for (size_t i = 1; i < places.size(); ++i)
    {
        table.columns.push_back(places[i] - places[i - 1]);
    }
    for (OldRow& row : rows)
    {
        const RowLook& look = row.look;
        Row made{.skipped = indexOf(look.left), .height = look.height, .isExact = look.isExact};
        float left = look.left;
        for (size_t i = 0; i < look.cells.size(); ++i)
        {
            const RowLook::CellLook& about = look.cells[i];
            float right = about.right;
            std::vector<Block> content = i < row.cells.size() ? std::move(row.cells[i]) : std::vector<Block>();
            while (about.isFirstMerged && i + 1 < look.cells.size() && look.cells[i + 1].isMerged)
            {
                right = look.cells[++i].right;
            }
            Cell cell{.blocks = std::move(content),
                      .columns = std::max(indexOf(right) - indexOf(left), 0),
                      .isContinued = about.isContinued,
                      .paper = about.paper,
                      .margins = {look.margin, 0, look.margin, 0},
                      .side = about.side};
            const Sides<bool> isAtEdge = {indexOf(left) == 0, &row == &rows.front(),
                                          indexOf(right) + 1 == static_cast<int>(places.size()), &row == &rows.back()};
            for (size_t side = 0; side < 4; ++side)
            {
                const size_t inside = side % 2 == 0 ? 5 : 4;
                const RowEdge& usual = look.edges[isAtEdge[side] ? side : inside];
                cell.edges[side] = about.edges[side].isGiven ? about.edges[side].pen : usual.pen;
            }
            left = right;
            if (cell.columns > 0)
            {
                made.cells.push_back(std::move(cell));
            }
        }
        table.rows.push_back(std::move(made));
    }
    return block;
}

} // namespace lc
