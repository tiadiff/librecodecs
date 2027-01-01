#pragma once

// Reads the charts of Excel 97 to 2003, which consist of records as the tables do.

#include "office/chart.h"
#include "office/sheet.h"

namespace lc
{

struct OldChartRecord
{
    uint16_t kind = 0;
    std::span<const uint8_t> data;
};

// What a chart has to know about the table in which it is
struct OldChartTable
{
    std::function<uint32_t(int number)> colorOf; // 0 if there is none
    std::function<std::string(int number)> formatOf;
    // Null if there is nothing, or if the reference is one to another table.
    std::function<const SheetCell*(int reference, const CellPlace& place)> cellAt;
    std::function<std::string(const SheetCell& cell)> formatOfCell;
};

Chart ReadOldChart(std::span<const OldChartRecord> records, const OldChartTable& table);

} // namespace lc
