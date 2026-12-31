#include "pch.h"

#include "office/odf_chart.h"
#include "office/odf_styles.h"

#include <cmath>
#include <charconv>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr auto kChart = "chart-properties"sv;
constexpr auto kGraphic = "graphic-properties"sv;
// Those of LibreOffice, one after the other
constexpr uint32_t kColors[] = {
    0xff004586, 0xffff420e, 0xffffd320, 0xff579d1c, 0xff7e0021, 0xff83caff,
    0xff314004, 0xffaecf00, 0xff4b1f6f, 0xffff950e, 0xffc5000b, 0xff0084d1,
};

struct Value
{
    std::wstring text;
    double number = NAN;
    std::string_view origin; // the cells of another table from which it has come
};
using Values = std::vector<std::vector<Value>>;

struct Place
{
    size_t row = 0;
    size_t column = 0;
};

// In the first version of the format, there is no other element around it.
const Xml& FindChart(const Xml& document) noexcept
{
    const Xml& outer = document.Find("body").Find("chart");
    const Xml& inner = outer.Find("chart");
    return inner.IsNothing() ? outer : inner;
}

class OdfChartReader
{
public:
    explicit OdfChartReader(const Xml& document)
        : m_chart(FindChart(document)), m_area(m_chart.Find("plot-area")),
          m_styles(document.Find("automatic-styles"), document.Find("styles"))
    {
        m_styles.AddFonts(document.Find("font-face-decls"));
        m_styles.AddFonts(document.Find("font-decls"));
    }

    std::optional<Chart> Read()
    {
        ReadRows(m_chart.Find("table"), 0);
        if (m_area.IsNothing() || m_values.size() < 2)
        {
            return std::nullopt;
        }
        Chart chart{.title = LettersOf(m_chart.Find("title"))};
        const std::string_view place = m_chart.Find("legend")["legend-position"];
        chart.legend = m_chart.Find("legend").IsNothing() ? Chart::Side::Nowhere
                       : place == "bottom"sv              ? Chart::Side::Bottom
                       : place == "top"sv                 ? Chart::Side::Top
                       : place.find("start"sv) == 0       ? Chart::Side::Left
                                                          : Chart::Side::Right;
        const OdfStyle look = m_styles.Find("chart", m_chart["style-name"]);
        const bool hasPaper = look.Get(kGraphic, "fill") != "none"sv;
        const uint32_t paper = ToColor(look.Get(kGraphic, "fill-color"));
        chart.paper = {.color = !hasPaper ? 0 : paper != 0 ? paper : 0xffffffff};
        chart.edge = look.Get(kGraphic, "stroke") == "none"sv ? Pen() : chart.edge;
        Format format;
        format.letters.font = L"Arial";
        m_styles.Apply(look, format);
        chart.font = format.letters.font;
        chart.colors.assign(std::begin(kColors), std::end(kColors));
        ReadAxes(chart);

        const OdfStyle area = m_styles.Find("chart", m_area["style-name"]);
        const auto isOn = [&](std::string_view name) { return area.Get(kChart, name) == "true"sv; };
        m_isLying = isOn("vertical"); // whose bars go to the right
        size_t index = 0;
        for (const Xml& series : m_area.Items())
        {
            if (series.Name() == "series"sv)
            {
                AddSeries(series, index++, isOn("stacked") || isOn("percentage"), isOn("percentage"), chart);
            }
        }
        const bool hasValues = std::ranges::any_of(chart.groups, [](const ChartGroup& group) {
            return std::ranges::any_of(group.series, [](const ChartSeries& series) { return !series.values.empty(); });
        });
        return hasValues ? std::optional(std::move(chart)) : std::nullopt;
    }

private:
    static std::wstring LettersOf(const Xml& element, int depth = 0)
    {
        constexpr int kDeepest = 10;
        std::wstring text = FromXml(element.WholeText());
        for (const Xml& item : element.Items())
        {
            const bool isLetters = item.Name() == "p"sv || item.Name() == "span"sv || item.Name() == "s"sv;
            text += isLetters && depth < kDeepest ? LettersOf(item, depth + 1) : std::wstring();
            text += FromXml(item.TextBehind());
        }
        const size_t begin = std::min(text.find_first_not_of(L" \t\r\n"), text.size());
        const size_t end = text.find_last_not_of(L" \t\r\n");
        return depth > 0 ? text : text.substr(begin, end - begin + 1);
    }

    void ReadRows(const Xml& parent, int depth)
    {
        constexpr size_t kMostRows = 2000;
        constexpr size_t kMostColumns = 100;
        for (const Xml& item : parent.Items())
        {
            if (item.Name() == "table-row"sv && m_values.size() < kMostRows)
            {
                std::vector<Value>& row = m_values.emplace_back();
                for (const Xml& cell : item.Items())
                {
                    const auto count =
                        static_cast<int>(std::clamp(ToNumber(cell["number-columns-repeated"], 1), 1.0f, 100.0f));
                    for (int i = 0; i < count && row.size() < kMostColumns; ++i)
                    {
                        const std::string_view number = cell["value"];
                        double value = NAN;
                        std::from_chars(number.data(), number.data() + number.size(), value);
                        row.push_back({LettersOf(cell), value, cell.Find("g").Find("desc").Text()});
                    }
                }
            }
            else if (depth < 5 && (item.Name() == "table-rows"sv || item.Name() == "table-header-rows"sv))
            {
                ReadRows(item, depth + 1);
            }
        }
    }

    // The first of the cells that are meant, such as "local-table.$B$2:.$B$5"
    std::optional<Place> Find(std::string_view address) const
    {
        if (address.empty())
        {
            return std::nullopt;
        }
        constexpr std::string_view kOwn = "local-table.";
        if (address.starts_with(kOwn))
        {
            size_t column = 0;
            size_t row = 0;
            for (const char letter : address.substr(kOwn.size(), address.find(':') - kOwn.size()))
            {
                const bool isLetter = letter >= 'A' && letter <= 'Z';
                const bool isDigit = letter >= '0' && letter <= '9';
                column = isLetter ? 26 * column + static_cast<size_t>(letter - 'A' + 1) : column;
                row = isDigit ? 10 * row + static_cast<size_t>(letter - '0') : row;
                if (column > 10'000 || row > 1'000'000)
                {
                    return std::nullopt;
                }
            }
            return column > 0 && row > 0 ? std::optional(Place{row - 1, column - 1}) : std::nullopt;
        }
        for (size_t row = 0; row < m_values.size(); ++row)
        {
            for (size_t column = 0; column < m_values[row].size(); ++column)
            {
                if (m_values[row][column].origin == address)
                {
                    return Place{row, column};
                }
            }
        }
        return std::nullopt;
    }

    std::vector<double> ReadNumbers(const Place& first) const
    {
        std::vector<double> numbers;
        for (size_t row = first.row; row < m_values.size(); ++row)
        {
            numbers.push_back(first.column < m_values[row].size() ? m_values[row][first.column].number : NAN);
        }
        return numbers;
    }

    void ReadAxes(Chart& chart) const
    {
        chart.hasGrid = false;
        Place names{1, 0};
        for (const Xml& axis : m_area.Items())
        {
            const std::string_view dimension = axis["dimension"];
            if (axis.Name() != "axis"sv || axis["name"].starts_with("secondary"sv) ||
                (dimension != "x"sv && dimension != "y"sv))
            {
                continue;
            }
            const bool isAcross = dimension == "x"sv;
            const OdfStyle style = m_styles.Find("chart", axis["style-name"]);
            Chart::Axis& target = isAcross ? chart.positions : chart.values;
            target.isVisible = style.Get(kChart, "display-label") != "false"sv;
            for (const auto& [name, limit] :
                 {std::pair("minimum"sv, &target.least), std::pair("maximum"sv, &target.most)})
            {
                const std::string_view number = style.Get(kChart, name);
                *limit = number.empty() ? std::nullopt : std::optional<double>(ToNumber(number));
            }
            chart.hasGrid = chart.hasGrid || (!isAcross && !axis.Find("grid").IsNothing());
            if (isAcross)
            {
                names = Find(axis.Find("categories")["cell-range-address"]).value_or(names);
            }
        }
        for (size_t row = names.row; row < m_values.size(); ++row)
        {
            chart.names.push_back(names.column < m_values[row].size() ? m_values[row][names.column].text : L"");
        }
    }

    void AddSeries(const Xml& element, size_t index, bool isStacked, bool isShare, Chart& chart)
    {
        const std::string_view own = element["class"];
        std::string_view kind = own.empty() ? m_chart["class"] : own;
        kind.remove_prefix(kind.find(':') + 1); // 0 if there is none
        const ChartKind shape = kind == "line"sv || kind == "radar"sv || kind == "stock"sv ? ChartKind::Lines
                                : kind == "area"sv                                         ? ChartKind::Areas
                                : kind == "circle"sv || kind == "ring"sv                   ? ChartKind::Pie
                                : kind == "scatter"sv || kind == "bubble"sv                ? ChartKind::Points
                                : m_isLying                                                ? ChartKind::Bars
                                                                                           : ChartKind::Columns;
        const Place first = Find(element["values-cell-range-address"]).value_or(Place{1, index + 1});
        const OdfStyle style = m_styles.Find("chart", element["style-name"]);
        const bool isLine = shape == ChartKind::Lines || shape == ChartKind::Points;
        const auto colorOf = [&](const OdfStyle& look) {
            return ToColor(look.Get(kGraphic, isLine ? "stroke-color" : "fill-color"));
        };
        const uint32_t color = colorOf(style);
        const std::string_view symbol = style.Get(kChart, "symbol-type");
        const Place title = Find(element["label-cell-address"]).value_or(Place{0, first.column});
        ChartSeries series{.name = title.row < m_values.size() && title.column < m_values[title.row].size()
                                       ? m_values[title.row][title.column].text
                                       : L"",
                           .values = ReadNumbers(first),
                           .color = color != 0 ? color : kColors[index % std::size(kColors)],
                           .width = std::max(ToPoints(style.Get(kGraphic, "stroke-width"), 2), 1.0f),
                           .hasLine = style.Get(kGraphic, "stroke") != "none"sv && kind != "bubble"sv,
                           .hasDots = kind == "bubble"sv || (isLine && !symbol.empty() && symbol != "none"sv)};
        if (shape == ChartKind::Points)
        {
            // The first one has the numbers for the other axis, and all others use them as well.
            const auto domain = Find(element.Find("domain")["cell-range-address"]);
            m_positions = domain ? ReadNumbers(*domain) : m_positions;
            series.positions = m_positions;
        }
        size_t point = 0;
        for (const Xml& item : element.Items())
        {
            if (item.Name() == "data-point"sv)
            {
                const auto count = static_cast<size_t>(std::clamp(ToNumber(item["repeated"], 1), 1.0f, 2000.0f));
                const uint32_t special =
                    item["style-name"].empty() ? 0 : colorOf(m_styles.Find("chart", item["style-name"]));
                for (size_t i = 0; i < count && special != 0; ++i)
                {
                    series.colors[point + i] = special;
                }
                point += count;
            }
        }
        const bool isSame = !chart.groups.empty() && chart.groups.back().kind == shape;
        if (!isSame)
        {
            chart.groups.push_back(
                {.kind = shape, .isStacked = isStacked, .isShare = isShare, .hole = kind == "ring"sv ? 0.5f : 0});
        }
        chart.groups.back().series.push_back(std::move(series));
    }

    const Xml& m_chart;
    const Xml& m_area;
    OdfStyles m_styles;
    Values m_values;
    std::vector<double> m_positions;
    bool m_isLying = false;
};

} // namespace

std::optional<Chart> ReadOdfChart(const Xml& document)
{
    return OdfChartReader(document).Read();
}

} // namespace lc
