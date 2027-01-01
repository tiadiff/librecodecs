#pragma once

// Tables in old documents: every row says at its end where its cells are, and all of them may be different.

#include "office/flow.h"

namespace lc
{

struct RowEdge
{
    Pen pen;
    bool isGiven = false; // Otherwise, it is that of the whole table.
};

struct RowLook
{
    struct CellLook
    {
        float right = 0;
        bool isFirstMerged = false; // of several beside each other
        bool isMerged = false;
        bool isContinued = false; // from the row above
        Side side = Side::Left;
        Sides<RowEdge> edges;
        uint32_t paper = 0;
    };
    float left = 0;
    std::vector<CellLook> cells;
    std::array<RowEdge, 6> edges; // of the table: the four sides, and those inside, across and down
    float margin = 5.4f;
    float height = 0;
    bool isExact = false;
    Side side = Side::Left;
};

struct OldRow
{
    RowLook look;
    std::vector<std::vector<Block>> cells;
};

// Takes what is in the rows.
Block MakeTable(std::vector<OldRow>& rows);

} // namespace lc
