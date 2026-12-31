#include "pch.h"

#include "office/old_chart.h"
#include "office/bytes.h"
#include "office/number_format.h"

#include <cmath>

namespace lc
{
namespace
{

enum Kind : uint16_t
{
    kNumber = 0x0203,
    kLabel = 0x0204,
    kSeries = 0x1003,
    kLook = 0x1006, // of a series, or of one of its values
    kLine = 0x1007,
    kDots = 0x1009,
    kArea = 0x100a,
    kName = 0x100d,
    kGroup = 0x1014,
    kLegend = 0x1015,
    kColumns = 0x1017,
    kLines = 0x1018,
    kPie = 0x1019,
    kAreas = 0x101a,
    kPoints = 0x101b,
    kAxis = 0x101d,
    kNumbersOfAxis = 0x101e,
    kValueRange = 0x101f,
    kAxisPart = 0x1021,
    kText = 0x1025,
    kTextPlace = 0x1027,
    kFrame = 0x1032,
    kBegin = 0x1033,
    kEnd = 0x1034,
    kPlotArea = 0x1035,
    kRadar = 0x103e,
    kSurface = 0x103f,
    kFilledRadar = 0x1040,
    kGroupOfSeries = 0x1045,
    kSource = 0x1051,
    kNumberFormat = 0x104e,
    kPieAndColumn = 0x1061,
    kCacheKind = 0x1065,
};

// The colours of a series that says nothing itself, after those of the user
constexpr int kFirstAreaColor = 24;
constexpr int kFirstLineColor = 32;

uint32_t FromBytes(uint32_t color) noexcept
{
    return 0xff000000 | (color & 255) << 16 | (color & 0xff00) | (color >> 16 & 255);
}

std::wstring ReadName(Bytes data, size_t place, size_t length)
{
    const bool isWide = (AtOrZero<uint8_t>(data, place) & 1) != 0;
    std::wstring text;
    for (size_t i = 0; i < length; ++i)
    {
        text += isWide ? static_cast<wchar_t>(AtOrZero<uint16_t>(data, place + 1 + 2 * i))
                       : static_cast<wchar_t>(AtOrZero<uint8_t>(data, place + 1 + i));
    }
    return text;
}

class OldChartReader
{
public:
    OldChartReader(std::span<const OldChartRecord> records, const OldChartTable& table)
        : m_records(records), m_table(table)
    {
    }

    Chart Read()
    {
        for (const OldChartRecord& record : m_records)
        {
            ReadRecord(record.kind, record.data);
        }
        ReadCells();
        // Every series belongs to one of the groups.
        for (size_t i = 0; i < m_series.size(); ++i)
        {
            Series& series = m_series[i];
            if (series.group < m_chart.groups.size())
            {
                ChartGroup& group = m_chart.groups[series.group];
                Finish(series, i, group.kind);
                group.series.push_back(std::move(series.content));
            }
        }
        std::erase_if(m_chart.groups, [](const ChartGroup& group) { return group.series.empty(); });
        if (m_chart.title.empty() && m_chart.groups.size() == 1 && m_chart.groups[0].series.size() == 1)
        {
            m_chart.title = m_chart.groups[0].series[0].name;
        }
        for (int i = 0; i < 40; ++i)
        {
            m_chart.colors.push_back(ColorOr(kFirstAreaColor + i % 32, 0xff808080));
        }
        return std::move(m_chart);
    }

private:
    // For the records that are inside of others
    enum class Place : uint8_t
    {
        Nothing,
        Series,
        SeriesLook,
        ValueLook,
        Text,
        Axis,
        Frame,
        PlotFrame,
        GroupLook,
    };
    // Cells to which a series refers
    struct Source
    {
        bool isGiven = false;
        int table = 0;
        CellArea area;
        int format = 0;
    };
    enum SourceKind : uint8_t
    {
        kNameSource,
        kValueSource,
        kPositionSource, // or that of the names below the axis
        kSourceKinds,
    };
    struct Series
    {
        ChartSeries content;
        std::array<Source, kSourceKinds> sources;
        size_t group = 0;
        std::optional<uint32_t> area;
        std::optional<uint32_t> line;
        std::optional<bool> hasLine;
        std::optional<bool> hasDots;
        std::optional<uint32_t> dots;
    };
    static constexpr size_t kMostValues = 5000;
    static constexpr size_t kMostSeries = 255;

    uint32_t ColorOr(int number, uint32_t usual) const
    {
        const uint32_t color = m_table.colorOf(number);
        return color != 0 ? color : usual;
    }

    void Finish(Series& series, size_t index, ChartKind kind) const
    {
        const bool isLine = kind == ChartKind::Lines || kind == ChartKind::Points;
        const auto number = static_cast<int>(index);
        const uint32_t area = series.area.value_or(ColorOr(kFirstAreaColor + number % 8, 0xff9999ff));
        const uint32_t line = series.line.value_or(ColorOr(kFirstLineColor + number % 8, 0xff000080));
        ChartSeries& content = series.content;
        content.color = isLine ? line : area;
        content.hasLine = series.hasLine.value_or(m_hasLines);
        content.hasDots = isLine && series.hasDots.value_or(m_hasDots);
        if (isLine && !content.hasLine)
        {
            content.color = series.dots.value_or(content.color);
            content.hasDots = true;
        }
    }

    Series* Current() noexcept { return m_series.empty() ? nullptr : &m_series.back(); }

    // Some programs leave it to Excel to look into the cells.
    void ReadCells()
    {
        for (Series& series : m_series)
        {
            ChartSeries& content = series.content;
            if (content.name.empty())
            {
                ForEachCell(series.sources[kNameSource], [&](size_t, const SheetCell* cell) {
                    content.name +=
                        cell && content.name.empty() ? NameOf(*cell, series.sources[kNameSource].format) : L"";
                });
            }
            const auto read = [&](SourceKind kind, std::vector<double>& numbers) {
                const bool isKnown = !numbers.empty();
                ForEachCell(series.sources[kind], [&](size_t, const SheetCell* cell) {
                    if (!isKnown)
                    {
                        numbers.push_back(cell && cell->kind == SheetCell::Kind::Number ? cell->number : NAN);
                    }
                });
            };
            read(kValueSource, content.values);
            read(kPositionSource, content.positions);
        }
        if (!m_series.empty())
        {
            // Of several lists beside each other, the last one is the closest to the chart.
            Source source = m_series[0].sources[kPositionSource];
            auto& [first, last] = source.area;
            const auto count = static_cast<int>(m_series[0].content.values.size());
            if (first.row < last.row && first.column < last.column)
            {
                const bool isDown = last.row - first.row + 1 == count;
                (isDown ? first.column : first.row) = isDown ? last.column : last.row;
            }
            ForEachCell(source, [&](size_t index, const SheetCell* cell) {
                if (cell)
                {
                    SetName(index, NameOf(*cell, source.format)); // It has a format, which others do not know.
                }
            });
        }
        if (m_chart.format.empty() && !m_series.empty() && m_series[0].sources[kValueSource].isGiven)
        {
            m_chart.format = m_table.formatOf(m_series[0].sources[kValueSource].format);
        }
    }

    template <typename Work>
    void ForEachCell(const Source& source, const Work& work) const
    {
        size_t index = 0;
        const auto& [first, last] = source.area;
        for (int row = first.row; source.isGiven && row <= last.row; ++row)
        {
            for (int column = first.column; column <= last.column && index < kMostValues; ++column)
            {
                work(index++, m_table.cellAt(source.table, {row, column}));
            }
        }
    }

    std::wstring NameOf(const SheetCell& cell, int format) const
    {
        if (cell.kind == SheetCell::Kind::Number)
        {
            const std::string own = m_table.formatOf(format);
            return WriteName(cell.number, own.empty() || own == "General" ? m_table.formatOfCell(cell) : own);
        }
        std::wstring name;
        std::ranges::for_each(cell.parts, [&](const SheetCell::Part& part) { name += part.text; });
        return name;
    }

    static std::wstring WriteName(double number, const std::string& format)
    {
        const NumberSigns signs = NumberSigns::OfUser();
        return format.empty() || format == "General" ? WriteGeneral(number, 6, signs)
                                                     : WriteNumber(number, format, signs).text;
    }

    // A formula that only names some cells
    void ReadSource(Bytes data)
    {
        constexpr uint8_t kReference = 2;
        constexpr size_t kFormula = 8;
        constexpr int kOneCell = 0x1a;
        constexpr int kSeveralCells = 0x1b;
        const auto kind = AtOrZero<uint8_t>(data, 0);
        if (!Is(Place::Series) || !Current() || kind >= kSourceKinds)
        {
            return;
        }
        Source& source = Current()->sources[kind];
        source.format = AtOrZero<uint16_t>(data, 4);
        const auto numberAt = [&](size_t place) { return int{AtOrZero<uint16_t>(data, kFormula + place)}; };
        const int token = AtOrZero<uint8_t>(data, kFormula) & 0x1f;
        if (AtOrZero<uint8_t>(data, 1) == kReference && (token == kOneCell || token == kSeveralCells))
        {
            constexpr int kColumn = 0xff;
            const bool isOne = token == kOneCell;
            source.isGiven = true;
            source.table = numberAt(1);
            source.area.first = {numberAt(3), numberAt(isOne ? 5 : 7) & kColumn};
            source.area.last = {numberAt(isOne ? 3 : 5), numberAt(isOne ? 5 : 9) & kColumn};
        }
    }

    void ReadRecord(uint16_t kind, Bytes data)
    {
        switch (kind)
        {
        case kBegin:
            m_places.push_back(std::exchange(m_next, Place::Nothing));
            break;
        case kEnd:
            if (!m_places.empty())
            {
                EndPlace(m_places.back());
                m_places.pop_back();
            }
            break;
        case kSeries:
            m_next = Place::Series;
            if (m_series.size() < kMostSeries)
            {
                m_series.emplace_back();
            }
            break;
        case kText:
            m_next = Place::Text;
            m_text.clear();
            m_textPlace = 0;
            break;
        case kAxis:
            m_next = Place::Axis;
            m_axis = AtOrZero<uint16_t>(data, 0);
            m_axisPart = 0;
            (m_axis == 0 ? m_chart.positions : m_chart.values).isVisible = true;
            break;
        case kFrame:
            m_next = m_isPlot ? Place::PlotFrame : m_places.size() <= 1 ? Place::Frame : Place::Nothing;
            m_isPlot = false;
            break;
        case kPlotArea:
            m_isPlot = true;
            break;
        case kLook:
            ReadLook(data);
            break;
        case kName:
            m_text = ReadName(data, 3, AtOrZero<uint8_t>(data, 2));
            if (Is(Place::Series) && Current())
            {
                Current()->content.name = m_text;
            }
            break;
        case kSource:
            ReadSource(data);
            break;
        case kTextPlace:
            m_textPlace = AtOrZero<uint16_t>(data, 0);
            break;
        case kGroupOfSeries:
            if (Current())
            {
                Current()->group = AtOrZero<uint16_t>(data, 0);
            }
            break;
        case kGroup:
            m_next = Place::Nothing;
            break;
        case kLegend:
        {
            const auto place = AtOrZero<uint8_t>(data, 16);
            m_chart.legend = place == 0   ? Chart::Side::Bottom
                             : place == 2 ? Chart::Side::Top
                             : place == 4 ? Chart::Side::Left
                                          : Chart::Side::Right;
            m_next = Place::Nothing;
            break;
        }
        default:
            if (!ReadGroup(kind, data) && !ReadColors(kind, data))
            {
                ReadValues(kind, data);
            }
            break;
        }
    }

    bool Is(Place place) const noexcept { return !m_places.empty() && m_places.back() == place; }

    void EndPlace(Place place)
    {
        constexpr uint16_t kTitle = 1;
        if (place == Place::Text && m_textPlace == kTitle && !m_text.empty())
        {
            m_chart.title = m_text;
        }
    }

    void ReadLook(Bytes data)
    {
        // It is for one value, or for all of them. Those that are not in a series are for a whole group.
        constexpr uint16_t kAll = 0xffff;
        m_value = AtOrZero<uint16_t>(data, 0);
        m_next = !Is(Place::Series) ? Place::GroupLook : m_value == kAll ? Place::SeriesLook : Place::ValueLook;
    }

    bool ReadGroup(uint16_t kind, Bytes data)
    {
        const auto numberAt = [&](size_t place) { return AtOrZero<uint16_t>(data, place); };
        ChartGroup group;
        switch (kind)
        {
        case kColumns:
        {
            const uint16_t switches = numberAt(4);
            group.kind = (switches & 1) != 0 ? ChartKind::Bars : ChartKind::Columns;
            group.isStacked = (switches & 2) != 0;
            group.isShare = (switches & 4) != 0;
            group.gap = std::clamp(static_cast<float>(numberAt(2)) / 100, 0.0f, 5.0f);
            break;
        }
        case kLines:
        case kAreas:
            group.kind = kind == kLines ? ChartKind::Lines : ChartKind::Areas;
            group.isStacked = (numberAt(0) & 1) != 0;
            group.isShare = (numberAt(0) & 2) != 0;
            break;
        case kPie:
            group.kind = ChartKind::Pie;
            group.hole = std::clamp(static_cast<float>(numberAt(2)) / 100, 0.0f, 0.9f);
            break;
        case kPoints:
            group.kind = ChartKind::Points;
            break;
        case kRadar:
        case kSurface:
        case kFilledRadar:
            group.kind = ChartKind::Lines;
            break;
        case kPieAndColumn:
            group.kind = ChartKind::Pie;
            break;
        default:
            return false;
        }
        m_chart.groups.push_back(std::move(group));
        return true;
    }

    bool ReadColors(uint16_t kind, Bytes data)
    {
        const bool isSeries = Is(Place::SeriesLook);
        const bool isValue = Is(Place::ValueLook);
        const bool isGroup = Is(Place::GroupLook);
        Series* const series = Current();
        if (kind == kArea)
        {
            const auto pattern = AtOrZero<uint16_t>(data, 8);
            const bool isAutomatic = (AtOrZero<uint16_t>(data, 10) & 1) != 0;
            const uint32_t color = FromBytes(AtOrZero<uint32_t>(data, 0));
            if (isSeries && series && !isAutomatic)
            {
                series->area = color;
            }
            else if (isValue && series && !isAutomatic)
            {
                series->content.colors[m_value] = color;
            }
            else if (Is(Place::Frame) && m_places.size() <= 2)
            {
                m_chart.paper.color = pattern == 0 ? 0 : isAutomatic ? 0xffffffff : color;
            }
            return true;
        }
        if (kind == kLine)
        {
            constexpr uint16_t kNothing = 5;
            const auto style = AtOrZero<uint16_t>(data, 4);
            const auto width = static_cast<int16_t>(AtOrZero<uint16_t>(data, 6));
            const bool isAutomatic = (AtOrZero<uint16_t>(data, 8) & 1) != 0;
            const uint32_t color = FromBytes(AtOrZero<uint32_t>(data, 0));
            if (isSeries && series)
            {
                series->hasLine = isAutomatic ? series->hasLine : std::optional(style != kNothing);
                series->line = isAutomatic ? series->line : std::optional(color);
                series->content.width = 0.75f * static_cast<float>(std::clamp(width + 1, 1, 4));
            }
            else if (isGroup)
            {
                m_hasLines = isAutomatic || style != kNothing;
            }
            else if (Is(Place::Frame) && m_places.size() <= 2)
            {
                m_chart.edge =
                    style == kNothing ? Pen() : Pen{.color = isAutomatic ? 0xff000000 : color, .width = 0.75f};
            }
            else if (Is(Place::Axis) && m_axisPart == 1)
            {
                m_chart.hasGrid = style != kNothing;
            }
            return true;
        }
        if (kind == kDots)
        {
            const bool isAutomatic = (AtOrZero<uint16_t>(data, 10) & 1) != 0;
            const bool hasDots = isAutomatic || AtOrZero<uint16_t>(data, 8) != 0;
            if (isSeries && series)
            {
                series->hasDots = hasDots;
                series->dots = isAutomatic ? series->dots : std::optional(FromBytes(AtOrZero<uint32_t>(data, 4)));
            }
            else if (isGroup)
            {
                m_hasDots = hasDots;
            }
            return true;
        }
        return false;
    }

    // What was in the cells when the chart was drawn, and how far the axes go
    void ReadValues(uint16_t kind, Bytes data)
    {
        enum Cache : uint16_t
        {
            kSeriesValues = 1,
            kSeriesNames = 2,
        };
        const size_t row = AtOrZero<uint16_t>(data, 0);
        const size_t column = AtOrZero<uint16_t>(data, 2);
        switch (kind)
        {
        case kCacheKind:
            m_cache = AtOrZero<uint16_t>(data, 0);
            break;
        case kNumber:
            if (column < m_series.size() && row < kMostValues && (m_cache == kSeriesValues || m_cache == kSeriesNames))
            {
                ChartSeries& series = m_series[column].content;
                const auto number = AtOrZero<double>(data, 6);
                std::vector<double>& numbers = m_cache == kSeriesValues ? series.values : series.positions;
                numbers.resize(std::max(numbers.size(), row + 1), NAN);
                numbers[row] = number;
                if (m_cache == kSeriesNames && column == 0)
                {
                    SetName(row, WriteName(number, m_table.formatOf(m_series[0].sources[kPositionSource].format)));
                }
            }
            break;
        case kLabel:
            if (m_cache == kSeriesNames && column == 0)
            {
                SetName(row, ReadName(data, 8, std::min<size_t>(AtOrZero<uint16_t>(data, 6), 255)));
            }
            break;
        case kValueRange:
            if (Is(Place::Axis))
            {
                const auto switches = AtOrZero<uint16_t>(data, 40);
                Chart::Axis& axis = m_axis == 0 ? m_chart.positions : m_chart.values;
                axis.least = (switches & 1) != 0 ? std::nullopt : std::optional(AtOrZero<double>(data, 0));
                axis.most = (switches & 2) != 0 ? std::nullopt : std::optional(AtOrZero<double>(data, 8));
            }
            break;
        case kAxisPart:
            m_axisPart = m_axis == 1 ? AtOrZero<uint16_t>(data, 0) : 0;
            break;
        case kNumbersOfAxis:
            if (Is(Place::Axis) && m_axis <= 1 && AtOrZero<uint8_t>(data, 2) == 0)
            {
                (m_axis == 0 ? m_chart.positions : m_chart.values).isVisible = false;
            }
            break;
        case kNumberFormat:
            if (Is(Place::Axis) && m_axis == 1)
            {
                m_chart.format = m_table.formatOf(AtOrZero<uint16_t>(data, 0));
            }
            break;
        default:
            break;
        }
    }

    void SetName(size_t index, std::wstring name)
    {
        if (index < kMostValues)
        {
            m_chart.names.resize(std::max(m_chart.names.size(), index + 1));
            m_chart.names[index] = std::move(name);
        }
    }

    std::span<const OldChartRecord> m_records;
    const OldChartTable& m_table;
    Chart m_chart = {
        .values = {.isVisible = false}, .positions = {.isVisible = false}, .hasGrid = false, .font = L"Arial"};
    std::vector<Series> m_series;
    std::vector<Place> m_places;
    Place m_next = Place::Nothing;
    bool m_isPlot = false;
    uint16_t m_value = 0;
    uint16_t m_axis = 0;
    uint16_t m_axisPart = 0;
    uint16_t m_textPlace = 0;
    uint16_t m_cache = 0;
    std::wstring m_text;
    bool m_hasLines = true;
    bool m_hasDots = true;
};

} // namespace

Chart ReadOldChart(std::span<const OldChartRecord> records, const OldChartTable& table)
{
    return OldChartReader(records, table).Read();
}

} // namespace lc
