#pragma once

// Charts in OpenDocument files. Each of them is a document in the document, with a table of its values.

#include "office/chart.h"

namespace lc
{

// Nothing if it is something else than a chart, or if it has no values.
std::optional<Chart> ReadOdfChart(const Xml& document);

} // namespace lc
