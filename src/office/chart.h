#pragma once

// Draws the charts in documents, tables and presentations.

#include "office/letters.h"
#include "office/shapes.h"

namespace lc
{

// Several values that belong together, and have the same colour
struct ChartSeries
{
    std::wstring name;
    std::vector<double> values;    // NAN where there is none
    std::vector<double> positions; // of points, if the chart is one with two axes for numbers
    uint32_t color = 0;
    std::map<size_t, uint32_t> colors; // of single values
    float width = 2.25f;
    bool hasLine = true;
    bool hasDots = false;
};

enum class ChartKind : uint8_t
{
    Columns,
    Bars,
    Lines,
    Areas,
    Pie,
    Points,
};

struct ChartGroup
{
    ChartKind kind = ChartKind::Columns;
    bool isStacked = false;
    bool isShare = false; // of everything
    float hole = 0;       // in the middle of a pie
    float gap = 1.5f;     // between columns, in shares of their width
    std::vector<ChartSeries> series;
};

struct Chart
{
    enum class Side : uint8_t
    {
        Nowhere,
        Left,
        Top,
        Right,
        Bottom,
    };
    struct Axis
    {
        bool isVisible = true;
        std::optional<double> least; // Otherwise, it is as long as the values need.
        std::optional<double> most;
    };
    static constexpr uint32_t kThin = 0xffd9d9d9;

    std::vector<ChartGroup> groups;
    std::vector<std::wstring> names; // below the axis
    std::wstring title;
    Side legend = Side::Nowhere;
    Axis values;
    Axis positions; // the one with the names, or with the other numbers of points
    bool hasGrid = true;
    std::string format; // of the numbers beside it
    Paint paper = {.color = 0xffffffff};
    Pen edge = {.color = kThin, .width = 0.75f};
    std::wstring font = L"Calibri";
    std::vector<uint32_t> colors; // of the parts of a pie, one after the other
};

void DrawChart(PrintedPage& page, const Chart& chart, Typesetter& typesetter, const Frame& frame);

// The element says in which part the chart is. If it is something else, nothing is drawn.
void DrawChart(PrintedPage& page, const Xml& graphic, const Artist& artist, Typesetter& typesetter, const Frame& frame);

} // namespace lc
