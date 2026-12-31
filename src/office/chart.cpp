#include "pch.h"

#include "office/chart.h"
#include "office/number_format.h"

#include <cmath>
#include <numbers>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr uint32_t kInk = 0xff595959;
constexpr uint32_t kThin = 0xffd9d9d9;

// Several values that belong together, and have the same colour
struct Series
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

enum class Kind : uint8_t
{
    Columns,
    Bars,
    Lines,
    Areas,
    Pie,
    Points,
};

struct Group
{
    Kind kind = Kind::Columns;
    bool isStacked = false;
    bool isShare = false; // of everything
    float hole = 0;       // in the middle of a pie
    float gap = 1.5f;     // between columns, in shares of their width
    std::vector<Series> series;
};

class ChartPainter
{
public:
    ChartPainter(PrintedPage& page, const Part& part, const Artist& outside, Typesetter& typesetter, const Frame& frame)
        : m_page(page), m_artist{outside.archive, part, outside.theme}, m_typesetter(typesetter), m_frame(frame)
    {
    }

    void Draw(const Xml& root)
    {
        const Xml& chart = root.Find("chart");
        const Xml& plot = chart.Find("plotArea");
        for (const Xml& item : plot.Items())
        {
            if (item.Name().ends_with("Chart"sv))
            {
                ReadGroup(item);
            }
        }
        const std::optional<Paint> paper = ReadPaint(root.Find("spPr"), m_artist);
        const std::optional<Pen> edge = ReadPen(root.Find("spPr").Find("ln"), m_artist);
        m_page.Fill(Outline::Around(m_frame), paper.value_or(Paint{.color = 0xffffffff}), m_frame);
        m_page.Draw(Outline::Around(m_frame), edge.value_or(Pen{kThin, 0.75f}));

        Frame inside = {m_frame.left + 6, m_frame.top + 6, m_frame.right - 6, m_frame.bottom - 6};
        DrawTitle(chart, inside);
        DrawLegend(chart.Find("legend"), inside);
        if (m_groups.empty() || inside.Width() < 10 || inside.Height() < 10)
        {
            return;
        }
        if (m_groups[0].kind == Kind::Pie)
        {
            DrawPie(m_groups[0], inside);
            return;
        }
        ReadAxes(plot);
        DrawAxes(inside);
        for (const Group& group : m_groups)
        {
            DrawGroup(group);
        }
    }

private:
    // --- What is in the file -----------------------------------------------------------------------------------------

    uint32_t ColorOf(size_t index) const
    {
        const uint32_t color = m_artist.theme.ColorOf("accent" + std::to_string(index % 6 + 1));
        // After all of them, they become darker.
        const float share = index < 6 ? 1.0f : index < 12 ? 0.6f : 0.8f;
        uint32_t result = 0xff000000;
        for (const int shift : {0, 8, 16})
        {
            result |= static_cast<uint32_t>(static_cast<float>(color >> shift & 255) * share) << shift;
        }
        return result;
    }

    static std::vector<double> ReadNumbers(const Xml& data)
    {
        const Xml& reference = data.Find("numRef").Find("numCache");
        const Xml& list = reference.IsNothing() ? data.Find("numLit") : reference;
        constexpr float kMost = 5000;
        std::vector<double> numbers(static_cast<size_t>(std::clamp(ToNumber(list.Find("ptCount")["val"]), 0.0f, kMost)),
                                    NAN);
        for (const Xml& point : list.Items())
        {
            const auto index = static_cast<size_t>(std::max(ToNumber(point["idx"]), 0.0f));
            if (point.Name() == "pt"sv && index < numbers.size())
            {
                numbers[index] = strtod(std::string(point.Find("v").Text()).c_str(), nullptr);
            }
        }
        return numbers;
    }

    static std::vector<std::wstring> ReadNames(const Xml& data)
    {
        for (const char* const kind : {"strRef", "multiLvlStrRef", "numRef"})
        {
            const Xml& reference = data.Find(kind);
            const Xml& cache = reference.Find(kind == "numRef"sv   ? "numCache"
                                              : kind == "strRef"sv ? "strCache"
                                                                   : "multiLvlStrCache");
            const Xml& list = cache.Find("lvl").IsNothing() ? cache : cache.Find("lvl");
            constexpr float kMost = 5000;
            std::vector<std::wstring> names(
                static_cast<size_t>(std::clamp(ToNumber(cache.Find("ptCount")["val"]), 0.0f, kMost)));
            const std::string format(cache.Find("formatCode").Text());
            for (const Xml& point : list.Items())
            {
                const auto index = static_cast<size_t>(std::max(ToNumber(point["idx"]), 0.0f));
                if (point.Name() == "pt"sv && index < names.size())
                {
                    names[index] = FromXml(point.Find("v").Text());
                    if (kind == "numRef"sv && !format.empty() && format != "General"sv)
                    {
                        names[index] = WriteNumber(strtod(std::string(point.Find("v").Text()).c_str(), nullptr), format,
                                                   NumberSigns::OfUser())
                                           .text;
                    }
                }
            }
            if (!names.empty())
            {
                return names;
            }
        }
        return {};
    }

    void ReadGroup(const Xml& chart)
    {
        const std::string_view name = chart.Name();
        Group group;
        group.kind = name.starts_with("bar"sv) ? (chart.Find("barDir")["val"] == "bar"sv ? Kind::Bars : Kind::Columns)
                     : name.starts_with("area"sv) ? Kind::Areas
                     : name.starts_with("pie"sv) || name.starts_with("doughnut"sv) || name.starts_with("ofPie"sv)
                         ? Kind::Pie
                     : name.starts_with("scatter"sv) || name.starts_with("bubble"sv) ? Kind::Points
                                                                                     : Kind::Lines;
        const std::string_view grouping = chart.Find("grouping")["val"];
        group.isStacked = grouping == "stacked"sv || grouping == "percentStacked"sv;
        group.isShare = grouping == "percentStacked"sv;
        group.hole = name.starts_with("doughnut"sv) ? ToNumber(chart.Find("holeSize")["val"], 50) / 100 : 0;
        group.gap = ToNumber(chart.Find("gapWidth")["val"], 150) / 100;
        const std::string_view style = chart.Find("scatterStyle")["val"];
        for (const Xml& item : chart.Items())
        {
            if (item.Name() != "ser"sv)
            {
                continue;
            }
            const auto index = static_cast<size_t>(std::clamp(ToNumber(item.Find("idx")["val"]), 0.0f, 1000.0f));
            Series series{.values = ReadNumbers(item.Find(group.kind == Kind::Points ? "yVal" : "val")),
                          .positions = ReadNumbers(item.Find("xVal")),
                          .color = ColorOf(index)};
            const std::vector<std::wstring> names = ReadNames(item.Find("tx"));
            series.name = names.empty() ? FromXml(item.Find("tx").Find("v").Text()) : names[0];
            const Xml& look = item.Find("spPr");
            const std::optional<Paint> paint = ReadPaint(look, m_artist);
            const std::optional<Pen> pen = ReadPen(look.Find("ln"), m_artist, series.color);
            const bool isLine = group.kind == Kind::Lines || group.kind == Kind::Points;
            if (isLine && pen)
            {
                series.color = pen->IsNothing() ? series.color : pen->color;
                series.width = pen->width > 0 ? pen->width : series.width;
                series.hasLine = !pen->IsNothing();
            }
            else if (!isLine && paint && !paint->IsNothing())
            {
                series.color = paint->stops.empty() ? paint->color : paint->stops[0].color;
            }
            series.hasLine = series.hasLine && !(group.kind == Kind::Points && style == "marker"sv);
            const Xml& marker = item.Find("marker");
            series.hasDots = group.kind == Kind::Points
                                 ? marker.Find("symbol")["val"] != "none"sv || !series.hasLine
                                 : !marker.IsNothing() && marker.Find("symbol")["val"] != "none"sv;
            if (isLine && !series.hasLine)
            {
                const uint32_t dots = ReadColor(marker.Find("spPr").Find("solidFill"), m_artist.theme);
                series.color = dots != 0 ? dots : series.color;
            }
            for (const Xml& point : item.Items())
            {
                const std::optional<Paint> own =
                    point.Name() == "dPt"sv ? ReadPaint(point.Find("spPr"), m_artist) : std::nullopt;
                if (own && !own->IsNothing())
                {
                    series.colors[static_cast<size_t>(std::max(ToNumber(point.Find("idx")["val"]), 0.0f))] =
                        own->stops.empty() ? own->color : own->stops[0].color;
                }
            }
            if (m_names.empty())
            {
                m_names = ReadNames(item.Find("cat"));
            }
            group.series.push_back(std::move(series));
        }
        if (!group.series.empty())
        {
            m_groups.push_back(std::move(group));
        }
    }

    // --- Letters
    // -------------------------------------------------------------------------------------------------------

    float Write(const std::wstring& text, float size, const Frame& frame, Side side, bool isBold = false,
                uint32_t color = kInk)
    {
        const Letters letters = {.font = m_artist.theme.Font(false), .size = size, .color = color, .isBold = isBold};
        const Paragraph paragraph{.pieces = {{.text = text, .letters = letters}}, .end = letters, .side = side};
        float y = frame.top;
        for (const Line& line : m_typesetter.Set(paragraph, std::max(frame.Width(), 1.0f)))
        {
            if (y + line.height > frame.bottom + 1)
            {
                break;
            }
            Typesetter::Draw(m_page, line, frame.left, y);
            y += line.height;
        }
        return y - frame.top;
    }

    void DrawTitle(const Xml& chart, Frame& inside)
    {
        std::wstring title;
        for (const Xml& paragraph : chart.Find("title").Find("tx").Find("rich").Items())
        {
            for (const Xml& run : paragraph.Items())
            {
                title += FromXml(run.Find("t").WholeText());
            }
        }
        const bool isOff = chart.Find("autoTitleDeleted")["val"] == "1"sv;
        if (title.empty() && !chart.Find("title").IsNothing())
        {
            const std::vector<std::wstring> names = ReadNames(chart.Find("title").Find("tx"));
            title = names.empty() ? L"" : names[0];
        }
        if (title.empty() && !isOff && m_groups.size() == 1 && m_groups[0].series.size() == 1)
        {
            title = m_groups[0].series[0].name;
        }
        if (!title.empty())
        {
            inside.top += Write(title, 14, inside, Side::Middle) + 4;
        }
    }

    void DrawLegend(const Xml& legend, Frame& inside)
    {
        if (legend.IsNothing() || m_groups.empty())
        {
            return;
        }
        std::vector<std::pair<std::wstring, uint32_t>> entries;
        const bool isPie = m_groups[0].kind == Kind::Pie;
        for (size_t i = 0; isPie && i < std::min<size_t>(m_groups[0].series[0].values.size(), 20); ++i)
        {
            entries.emplace_back(i < m_names.size() ? m_names[i] : std::to_wstring(i + 1),
                                 ColorOfPart(m_groups[0].series[0], i));
        }
        for (const Group& group : m_groups)
        {
            for (const Series& series : isPie ? std::span<const Series>() : std::span(group.series))
            {
                entries.emplace_back(series.name, series.color);
            }
        }
        constexpr float kSize = 9;
        constexpr float kBox = 7;
        const Letters letters = {.font = m_artist.theme.Font(false), .size = kSize};
        const float high = m_typesetter.HeightOf(letters) + 2;
        std::vector<float> widths;
        std::ranges::transform(entries, std::back_inserter(widths), [&](const auto& entry) {
            return m_typesetter.WidthOf(entry.first, letters) + kBox + 14;
        });
        const std::string_view position = legend.Find("legendPos")["val"];
        const auto drawEntry = [&](size_t i, float x, float y, float width) {
            m_page.Fill({x, y + (high - kBox) / 2, x + kBox, y + (high + kBox) / 2}, entries[i].second);
            Write(entries[i].first, kSize, {x + kBox + 3, y, x + width, y + high}, Side::Left);
        };
        if (position == "r"sv || position == "l"sv || position == "tr"sv || position.empty())
        {
            const float widest =
                widths.empty() ? 0 : std::min(*std::ranges::max_element(widths), inside.Width() * 0.4f);
            const float total = high * static_cast<float>(entries.size());
            const float left = position == "l"sv ? inside.left : inside.right - widest;
            float y = std::max((inside.top + inside.bottom - total) / 2, inside.top);
            for (size_t i = 0; i < entries.size() && y + high <= inside.bottom; ++i, y += high)
            {
                drawEntry(i, left, y, widest);
            }
            (position == "l"sv ? inside.left : inside.right) += position == "l"sv ? widest + 4 : -widest - 4;
            return;
        }
        // Next to each other, in as many lines as they need
        std::vector<std::vector<size_t>> rows(1);
        float x = 0;
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (x + widths[i] > inside.Width() && !rows.back().empty())
            {
                rows.emplace_back();
                x = 0;
            }
            rows.back().push_back(i);
            x += widths[i];
        }
        const float total = high * static_cast<float>(rows.size());
        float y = position == "t"sv ? inside.top : inside.bottom - total;
        (position == "t"sv ? inside.top : inside.bottom) += position == "t"sv ? total + 4 : -total - 4;
        for (const std::vector<size_t>& row : rows)
        {
            float width = 0;
            std::ranges::for_each(row, [&](size_t i) { width += widths[i]; });
            float left = (inside.left + inside.right - width) / 2;
            for (const size_t i : row)
            {
                drawEntry(i, left, y, widths[i]);
                left += widths[i];
            }
            y += high;
        }
    }

    // --- Axes
    // ----------------------------------------------------------------------------------------------------------

    size_t Count() const noexcept
    {
        size_t count = m_names.size();
        for (const Group& group : m_groups)
        {
            for (const Series& series : group.series)
            {
                count = std::max(count, series.values.size());
            }
        }
        return count;
    }

    // From where to where the values go, and in which steps they are written beside the chart
    struct Range
    {
        double least = 0;
        double most = 1;
        double step = 0.2;

        void Widen(double value) noexcept
        {
            least = std::min(least, value);
            most = std::max(most, value);
        }

        void Round(std::string_view wantedLeast, std::string_view wantedMost, bool isFromZero)
        {
            // If all of them are far away from zero, it does not have to be there.
            const double range = most - least;
            least = isFromZero || (least > 0 && range > least / 5) ? std::min(least, 0.0) : least;
            most = most < 0 ? 0 : most;
            const double raw = std::max((most - least) / 6, 1e-12);
            const double power = std::pow(10, std::floor(std::log10(raw)));
            const double share = raw / power;
            step = (share <= 1 ? 1 : share <= 2 ? 2 : share <= 5 ? 5 : 10) * power;
            most = std::ceil(most / step + 0.05) * step;
            least = std::floor(least / step) * step;
            least = wantedLeast.empty() ? least : static_cast<double>(ToNumber(wantedLeast));
            most = wantedMost.empty() ? most : static_cast<double>(ToNumber(wantedMost));
            most = most > least ? most : least + 1;
            step = (most - least) / step > 20 ? (most - least) / 5 : step;
        }
    };

    void ReadAxes(const Xml& plot)
    {
        const bool isPoints = m_groups[0].kind == Kind::Points;
        m_values = {INFINITY, -INFINITY};
        m_positions = {INFINITY, -INFINITY};
        bool isFromZero = false;
        for (const Group& group : m_groups)
        {
            isFromZero =
                isFromZero || group.kind == Kind::Columns || group.kind == Kind::Bars || group.kind == Kind::Areas;
            for (size_t i = 0; group.isStacked && i < Count(); ++i)
            {
                double above = 0;
                double below = 0;
                for (const Series& series : group.series)
                {
                    const double value =
                        i < series.values.size() && std::isfinite(series.values[i]) ? series.values[i] : 0;
                    (value < 0 ? below : above) += value;
                }
                m_values.Widen(group.isShare ? 1 : above);
                m_values.Widen(group.isShare ? 0 : below);
            }
            for (const Series& series : group.series)
            {
                for (size_t i = 0; i < series.values.size(); ++i)
                {
                    if (std::isfinite(series.values[i]) && !group.isStacked)
                    {
                        m_values.Widen(series.values[i]);
                    }
                    if (isPoints)
                    {
                        m_positions.Widen(i < series.positions.size() && std::isfinite(series.positions[i])
                                              ? series.positions[i]
                                              : static_cast<double>(i + 1));
                    }
                }
            }
        }
        m_values = m_values.most >= m_values.least ? m_values : Range();
        m_positions = m_positions.most >= m_positions.least ? m_positions : Range();
        const Xml* values = nullptr;
        const Xml* across = nullptr;
        for (const Xml& axis : plot.Items())
        {
            if (axis.Name() == "valAx"sv)
            {
                // Two of them have numbers if there are only points. The first one is that below.
                (isPoints && !across ? across : values) = !values || (isPoints && !across) ? &axis : values;
            }
            else if (axis.Name() == "catAx"sv || axis.Name() == "dateAx"sv)
            {
                across = &axis;
            }
        }
        static const Xml kNothing;
        const Xml& up = values ? *values : kNothing;
        const Xml& along = across ? *across : kNothing;
        m_values.Round(up.Find("scaling").Find("min")["val"], up.Find("scaling").Find("max")["val"], isFromZero);
        m_positions.Round(along.Find("scaling").Find("min")["val"], along.Find("scaling").Find("max")["val"], false);
        m_hasValues = up.Find("delete")["val"] != "1"sv;
        m_hasNames = along.Find("delete")["val"] != "1"sv;
        m_hasGrid = !up.Find("majorGridlines").IsNothing();
        m_format = up.Find("numFmt")["formatCode"];
        const bool isShare = std::ranges::any_of(m_groups, &Group::isShare);
        m_format = isShare ? "0%" : m_format;
    }

    std::wstring WriteValue(double value, const std::string& format) const
    {
        const double rounded = std::abs(value) < 1e-12 ? 0 : value;
        return format.empty() || format == "General"sv ? WriteGeneral(rounded, 6, m_signs)
                                                       : WriteNumber(rounded, format, m_signs).text;
    }

    void DrawAxes(Frame inside)
    {
        constexpr float kSize = 9;
        const Letters letters = {.font = m_artist.theme.Font(false), .size = kSize};
        const float high = m_typesetter.HeightOf(letters);
        const bool isLying = m_groups[0].kind == Kind::Bars;
        const bool isPoints = m_groups[0].kind == Kind::Points;
        const auto count = Count();
        std::vector<std::pair<double, std::wstring>> values;
        for (double value = m_values.least; value <= m_values.most + m_values.step / 1000 && values.size() < 30;
             value += m_values.step)
        {
            values.emplace_back(value, WriteValue(value, m_format));
        }
        std::vector<std::pair<double, std::wstring>> names;
        for (double value = m_positions.least;
             isPoints && value <= m_positions.most + m_positions.step / 1000 && names.size() < 30;
             value += m_positions.step)
        {
            names.emplace_back(value, WriteValue(value, ""));
        }
        for (size_t i = 0; !isPoints && i < count; ++i)
        {
            names.emplace_back(static_cast<double>(i), i < m_names.size() ? m_names[i] : std::to_wstring(i + 1));
        }
        const auto widest = [&](const std::vector<std::pair<double, std::wstring>>& texts) {
            float width = 0;
            for (size_t i = 0; i < texts.size(); i += std::max<size_t>(texts.size() / 30, 1))
            {
                width = std::max(width, m_typesetter.WidthOf(texts[i].second, letters));
            }
            return width;
        };
        const auto& beside = isLying ? names : values;
        const auto& below = isLying ? values : names;
        const bool hasBeside = isLying ? m_hasNames : m_hasValues;
        const bool hasBelow = isLying ? m_hasValues : m_hasNames;
        const float besideWidth = hasBeside ? std::min(widest(beside), inside.Width() * 0.35f) + 5 : 0;
        m_plot = {inside.left + besideWidth, inside.top + 4, inside.right - 4, inside.bottom};
        const float slot = m_plot.Width() / static_cast<float>(std::max<size_t>(below.size(), 1));
        // Long names stand on their side.
        const float belowWidth = hasBelow ? widest(below) : 0;
        const bool isSlanted = !isLying && !isPoints && belowWidth > slot * 2.2f && below.size() > 1;
        const float belowHeight = !hasBelow   ? 0
                                  : isSlanted ? std::min(belowWidth * 0.75f + high, inside.Height() * 0.35f)
                                              : high + 4;
        m_plot.bottom -= belowHeight;
        if (m_plot.Width() < 5 || m_plot.Height() < 5)
        {
            return;
        }

        const Pen thin = {kThin, 0.75f};
        for (const auto& [value, text] : values)
        {
            const float place = PlaceOf(value);
            if (m_hasGrid || value == m_values.least)
            {
                m_page.DrawLine(isLying ? D2D1_POINT_2F{place, m_plot.top} : D2D1_POINT_2F{m_plot.left, place},
                                isLying ? D2D1_POINT_2F{place, m_plot.bottom} : D2D1_POINT_2F{m_plot.right, place},
                                thin);
            }
            if (m_hasValues && isLying)
            {
                Write(text, kSize, {place - 40, m_plot.bottom + 3, place + 40, m_plot.bottom + 3 + high}, Side::Middle);
            }
            else if (m_hasValues)
            {
                Write(text, kSize, {inside.left, place - high / 2, m_plot.left - 5, place + high / 2 + 1}, Side::Right);
            }
        }
        const float across = isLying ? m_plot.Height() : m_plot.Width();
        const float needed = isLying || isSlanted ? high : belowWidth + 4;
        const auto step = static_cast<size_t>(std::max(
            std::ceil(needed * static_cast<float>(names.size()) / std::max(across, 1.0f) - (isPoints ? 0.5f : 0.05f)),
            1.0f));
        for (size_t i = 0; m_hasNames && i < names.size();
             i += isSlanted || isLying || isPoints || belowWidth > 2.2f * slot ? step : 1)
        {
            const std::wstring& text = names[i].second;
            if (isLying)
            {
                const float y =
                    m_plot.bottom - (static_cast<float>(i) + 0.5f) * m_plot.Height() / static_cast<float>(names.size());
                Write(text, kSize, {inside.left, y - high / 2, m_plot.left - 5, y + high / 2 + 1}, Side::Right);
                continue;
            }
            const float x =
                isPoints ? PlaceAcross(names[i].first) : m_plot.left + (static_cast<float>(i) + 0.5f) * slot;
            if (!isSlanted)
            {
                const float half = isPoints ? 40 : slot * static_cast<float>(step) / 2;
                Write(text, kSize, {x - half, m_plot.bottom + 3, x + half, m_plot.bottom + 3 + high}, Side::Middle);
                continue;
            }
            const auto outside = m_page.Turned();
            const D2D1_POINT_2F end = {x + 2, m_plot.bottom + 4};
            m_page.Turn(D2D1::Matrix3x2F::Rotation(-45, end) * *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
            Write(text, kSize, {end.x - 150, end.y, end.x, end.y + high}, Side::Right);
            m_page.Turn(outside);
        }
    }

    // --- Values
    // --------------------------------------------------------------------------------------------------------

    float PlaceOf(double value) const noexcept
    {
        const auto share = static_cast<float>((value - m_values.least) / (m_values.most - m_values.least));
        const float inside = std::clamp(share, 0.0f, 1.0f);
        return m_groups[0].kind == Kind::Bars ? m_plot.left + inside * m_plot.Width()
                                              : m_plot.bottom - inside * m_plot.Height();
    }

    float PlaceAcross(double value) const noexcept
    {
        const auto share = static_cast<float>((value - m_positions.least) / (m_positions.most - m_positions.least));
        return m_plot.left + std::clamp(share, 0.0f, 1.0f) * m_plot.Width();
    }

    static uint32_t ColorOfValue(const Series& series, size_t index) noexcept
    {
        const auto own = series.colors.find(index);
        return own != series.colors.end() ? own->second : series.color;
    }

    uint32_t ColorOfPart(const Series& series, size_t index) const
    {
        const auto own = series.colors.find(index);
        return own != series.colors.end() ? own->second : ColorOf(index);
    }

    void DrawGroup(const Group& group)
    {
        const size_t count = std::max<size_t>(Count(), 1);
        const bool isLying = group.kind == Kind::Bars;
        const float slot = (isLying ? m_plot.Height() : m_plot.Width()) / static_cast<float>(count);
        std::vector<double> above(count);
        std::vector<double> below(count);
        std::vector<double> totals(count, 1.0);
        for (size_t i = 0; group.isShare && i < count; ++i)
        {
            totals[i] = 0;
            for (const Series& series : group.series)
            {
                totals[i] +=
                    i < series.values.size() && std::isfinite(series.values[i]) ? std::abs(series.values[i]) : 0;
            }
            totals[i] = totals[i] > 0 ? totals[i] : 1;
        }
        for (size_t number = 0; number < group.series.size(); ++number)
        {
            const Series& series = group.series[number];
            std::vector<D2D1_POINT_2F> points;
            std::vector<D2D1_POINT_2F> ground;
            for (size_t i = 0; i < series.values.size(); ++i)
            {
                const double value = series.values[i] / totals[i];
                if (!std::isfinite(value))
                {
                    continue;
                }
                double& before = value < 0 ? below[i] : above[i];
                const double from = group.isStacked ? before : 0;
                const double to = from + value;
                before = group.isStacked ? to : before;
                const float middle = (static_cast<float>(i) + 0.5f) * slot;
                if (group.kind == Kind::Columns || isLying)
                {
                    const float columns = group.isStacked ? 1.0f : static_cast<float>(group.series.size());
                    const float width = slot / (columns + group.gap);
                    const float offset = group.isStacked ? 0 : static_cast<float>(number) - (columns - 1) / 2;
                    const float center = middle + offset * width;
                    const float first = PlaceOf(from);
                    const float last = PlaceOf(to);
                    const Frame bar = isLying ? Frame{std::min(first, last), m_plot.bottom - center - width / 2,
                                                      std::max(first, last), m_plot.bottom - center + width / 2}
                                              : Frame{m_plot.left + center - width / 2, std::min(first, last),
                                                      m_plot.left + center + width / 2, std::max(first, last)};
                    m_page.Fill(bar, ColorOfValue(series, i));
                    continue;
                }
                const bool isPoint = group.kind == Kind::Points;
                const double position = isPoint && i < series.positions.size() && std::isfinite(series.positions[i])
                                            ? series.positions[i]
                                            : static_cast<double>(i + 1);
                const float edge = group.kind == Kind::Areas && count > 1
                                       ? static_cast<float>(i) * m_plot.Width() / static_cast<float>(count - 1)
                                       : middle;
                const float x = isPoint ? PlaceAcross(position) : m_plot.left + edge;
                points.push_back({x, PlaceOf(to)});
                ground.push_back({x, PlaceOf(from)});
            }
            DrawPoints(group, series, points, ground);
        }
    }

    void DrawPoints(const Group& group, const Series& series, const std::vector<D2D1_POINT_2F>& points,
                    const std::vector<D2D1_POINT_2F>& ground)
    {
        if (points.empty())
        {
            return;
        }
        Outline line;
        std::ranges::for_each(points, [&](const D2D1_POINT_2F& point) { line.LineTo(point.x, point.y); });
        if (group.kind == Kind::Areas)
        {
            for (size_t i = ground.size(); i > 0; --i)
            {
                line.LineTo(ground[i - 1].x, ground[i - 1].y);
            }
            line.Close();
            m_page.Fill(std::move(line), Paint{.color = series.color}, m_plot);
            return;
        }
        if (series.hasLine)
        {
            m_page.Draw(std::move(line), {series.color, series.width});
        }
        constexpr float kDot = 2.5f;
        constexpr size_t kMostDots = 3000;
        for (size_t i = 0; series.hasDots && i < std::min(points.size(), kMostDots); ++i)
        {
            const auto [x, y] = points[i];
            m_page.Fill({x - kDot, y - kDot, x + kDot, y + kDot}, ColorOfValue(series, i));
        }
    }

    void DrawPie(const Group& group, const Frame& inside)
    {
        const Series& series = group.series[0];
        double total = 0;
        std::ranges::for_each(series.values,
                              [&](double value) { total += std::isfinite(value) ? std::abs(value) : 0; });
        const float radius = std::min(inside.Width(), inside.Height()) / 2 - 2;
        if (!(total > 0) || radius < 2)
        {
            return;
        }
        const D2D1_POINT_2F middle = {(inside.left + inside.right) / 2, (inside.top + inside.bottom) / 2};
        float angle = -kPi / 2;
        for (size_t i = 0; i < series.values.size(); ++i)
        {
            const float sweep =
                std::isfinite(series.values[i]) ? static_cast<float>(std::abs(series.values[i]) / total) * 2 * kPi : 0;
            Outline slice;
            const auto addArc = [&](float distance, float from, float over) {
                const int parts = std::max(2, static_cast<int>(std::ceil(std::abs(over) / 0.05f)));
                for (int part = 0; part <= parts; ++part)
                {
                    const float at = from + over * static_cast<float>(part) / static_cast<float>(parts);
                    slice.LineTo(middle.x + distance * std::cos(at), middle.y + distance * std::sin(at));
                }
            };
            addArc(radius, angle, sweep);
            if (group.hole > 0)
            {
                addArc(radius * std::min(group.hole, 0.9f), angle + sweep, -sweep);
            }
            else
            {
                slice.LineTo(middle.x, middle.y);
            }
            slice.Close();
            m_page.Fill(slice, Paint{.color = ColorOfPart(series, i)}, inside);
            m_page.Draw(std::move(slice), {0xffffffff, 1});
            angle += sweep;
        }
    }

    PrintedPage& m_page;
    const Artist m_artist;
    Typesetter& m_typesetter;
    const Frame m_frame;
    const NumberSigns m_signs = NumberSigns::OfUser();
    std::vector<Group> m_groups;
    std::vector<std::wstring> m_names; // below the axis
    Range m_values;
    Range m_positions;
    std::string m_format;
    bool m_hasValues = true;
    bool m_hasNames = true;
    bool m_hasGrid = true;
    Frame m_plot;
};

} // namespace

void DrawChart(PrintedPage& page, const Xml& graphic, const Artist& artist, Typesetter& typesetter, const Frame& frame)
{
    const Xml& inside = graphic.Find("chart");
    const Xml& chart = inside.IsNothing() && graphic.Name() == "chart"sv ? graphic : inside;
    if (chart.IsNothing() || !(frame.Width() > 1 && frame.Height() > 1))
    {
        return;
    }
    try
    {
        const Part part(artist.archive, artist.part.FileOf(chart));
        if (!part.Root().IsNothing())
        {
            ChartPainter(page, part, artist, typesetter, frame).Draw(part.Root());
        }
    }
    CATCH_LOG(); // Everything around it can still be seen.
}

} // namespace lc
