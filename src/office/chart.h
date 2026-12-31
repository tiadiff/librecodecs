#pragma once

// Draws the charts in documents, tables and presentations.

#include "office/letters.h"
#include "office/shapes.h"

namespace lc
{

// The element says in which part the chart is. If it is something else, nothing is drawn.
void DrawChart(PrintedPage& page, const Xml& graphic, const Artist& artist, Typesetter& typesetter, const Frame& frame);

} // namespace lc
