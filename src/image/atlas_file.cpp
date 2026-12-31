#include "pch.h"

#include "common/json.h"
#include "image/atlas_file.h"
#include "image/drawing.h"

#include <charconv>
#include <cmath>
#include <numbers>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Bytes = std::span<const uint8_t>;
using Color = Drawing::Color;
using Place = Drawing::Place; // to the east and to the north, in degrees or in metres
using Line = std::vector<Place>;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

struct Look
{
    std::optional<Color> fill;
    std::optional<Color> border;
    double opacity = 1;
};

class Atlas
{
public:
    // Other lines in it are holes, or other parts of it.
    void AddArea(std::vector<Line> lines, const Look& look)
    {
        std::erase_if(lines, [](const Line& line) { return line.size() < 3; });
        if (!lines.empty())
        {
            std::ranges::for_each(lines, [&](const Line& line) { Measure(line); });
            m_areas.push_back({std::move(lines), look});
        }
    }
    void AddLine(Line line, const Look& look)
    {
        if (line.size() > 1)
        {
            Measure(line);
            m_lines.push_back({{std::move(line)}, look});
        }
    }
    void AddPoints(Line points, const Look& look)
    {
        // Programs write zeros if they do not know where something is.
        std::erase_if(points, [](const Place& point) { return point.x == 0 && point.y == 0; });
        if (!points.empty())
        {
            Measure(points);
            m_points.push_back({{std::move(points)}, look});
        }
    }

    Drawing Draw()
    {
        Require(m_most.x >= m_least.x && m_most.y >= m_least.y);
        const bool isInDegrees = m_least.x >= -361 && m_most.x <= 361 && m_least.y >= -91 && m_most.y <= 91;
        if (isInDegrees)
        {
            TurnGlobe();
        }
        // Most of the world only looks right without too much space for the poles.
        constexpr double kMostOfWorld = 100;
        const bool isWorld = isInDegrees && m_most.y - m_least.y > kMostOfWorld;
        const auto toPaper = [&](const Place& place) {
            constexpr double kRadian = std::numbers::pi / 180;
            constexpr double kFarthest = 85;
            const double north = std::clamp(place.y, -kFarthest, kFarthest) * kRadian;
            return isInDegrees && !isWorld ? Place{place.x * kRadian, std::asinh(std::tan(north))} : place;
        };
        const Place low = toPaper(m_least);
        const Place high = toPaper(m_most);
        const double size = std::max({high.x - low.x, high.y - low.y, 1e-9});

        constexpr Color kLand = {241, 240, 234};
        constexpr Color kSea = {206, 225, 238};
        constexpr double kLarge = 12; // Whole countries usually have a coast.
        const bool hasSea = isInDegrees && !m_areas.empty() && m_most.x - m_least.x > kLarge;
        Drawing drawing{.paper = hasSea ? kSea : kLand, .isInOrder = true, .narrowest = 0.4};
        const auto toStroke = [&](const std::vector<Line>& lines) {
            Drawing::Stroke stroke;
            for (const Line& line : lines)
            {
                std::ranges::transform(line, std::back_inserter(stroke.places), toPaper);
                stroke.ends.push_back(stroke.places.size());
            }
            return stroke;
        };
        // Those next to each other in the file are often neighbours.
        constexpr std::array<Color, 8> kLands = {{{247, 219, 171},
                                                  {200, 223, 178},
                                                  {244, 194, 180},
                                                  {239, 230, 158},
                                                  {212, 197, 226},
                                                  {184, 221, 210},
                                                  {240, 209, 224},
                                                  {214, 210, 188}}};
        constexpr Color kBorder = {112, 108, 116};
        const double fine = size / (m_areas.size() > 60 ? 700 : 400);
        // If there are too many of them, nobody would see anything else.
        const double seen = std::clamp(300.0 / static_cast<double>(std::max<size_t>(m_areas.size(), 1)), 0.0, 1.0);
        for (size_t i = 0; i < m_areas.size(); ++i)
        {
            Drawing::Stroke area = toStroke(m_areas[i].lines);
            area.color = m_areas[i].look.fill.value_or(kLands[i * 3 % kLands.size()]);
            area.opacity = m_areas[i].look.opacity;
            area.isArea = true;
            drawing.strokes.push_back(std::move(area));
        }
        constexpr double kPalest = 0.1;
        for (const Shape& shape : seen > kPalest ? m_areas : std::vector<Shape>())
        {
            for (Line line : shape.lines)
            {
                line.push_back(line.front());
                Drawing::Stroke border = toStroke({line});
                border.color = shape.look.border.value_or(kBorder);
                border.width = fine;
                border.opacity = seen;
                border.ends.clear();
                drawing.strokes.push_back(std::move(border));
            }
        }
        constexpr std::array<Color, 6> kWays = {
            {{196, 74, 46}, {36, 104, 176}, {34, 136, 88}, {140, 66, 158}, {190, 138, 10}, {10, 136, 148}}};
        for (size_t i = 0; i < m_lines.size(); ++i)
        {
            Drawing::Stroke line = toStroke(m_lines[i].lines);
            line.color = m_lines[i].look.border.value_or(kWays[m_lines.size() > 40 ? 1 : i % kWays.size()]);
            line.width = size / (m_lines.size() > 200 ? 500 : m_lines.size() > 10 ? 260 : 110);
            line.ends.clear();
            drawing.strokes.push_back(std::move(line));
        }
        AddDots(drawing, toPaper, size);
        return drawing;
    }

private:
    struct Shape
    {
        std::vector<Line> lines;
        Look look;
    };

    void Measure(const Line& line)
    {
        constexpr size_t kMostPlaces = 10'000'000;
        m_count += line.size();
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_count > kMostPlaces);
        for (const Place& place : line)
        {
            m_least = {std::min(m_least.x, place.x), std::min(m_least.y, place.y)};
            m_most = {std::max(m_most.x, place.x), std::max(m_most.y, place.y)};
        }
    }

    // East of Asia, 180 degrees are followed by -180. Countries on both sides of it should stay together, so the map
    // begins where there is nothing for the longest way.
    void TurnGlobe()
    {
        constexpr int kDegrees = 360;
        std::array<bool, kDegrees> isThere{};
        const auto degreeOf = [](double east) {
            return static_cast<size_t>(std::clamp(static_cast<int>(std::floor(east)) + kDegrees / 2, 0, kDegrees - 1));
        };
        const auto forEach = [&](const auto& call) {
            for (std::vector<Shape>* const shapes : {&m_areas, &m_lines, &m_points})
            {
                for (Shape& shape : *shapes)
                {
                    std::ranges::for_each(shape.lines, [&](Line& line) { call(line, shapes == &m_points); });
                }
            }
        };
        forEach([&](const Line& line, bool isPoints) {
            for (size_t i = 0; i < line.size(); ++i)
            {
                const Place& last = line[i > 0 && !isPoints ? i - 1 : i];
                const auto [from, to] = std::minmax(degreeOf(last.x), degreeOf(line[i].x));
                std::fill(isThere.begin() + static_cast<ptrdiff_t>(from),
                          isThere.begin() + static_cast<ptrdiff_t>(to) + 1, true);
            }
        });
        int longest = 0;
        int end = 0;
        int length = 0;
        bool hasBegun = false;
        for (int degree = 0; degree < kDegrees; ++degree)
        {
            if (isThere[static_cast<size_t>(degree)])
            {
                end = hasBegun && length > longest ? degree : end;
                longest = hasBegun ? std::max(longest, length) : longest;
                hasBegun = true;
                length = 0;
            }
            else
            {
                ++length;
            }
        }
        if (longest <= kDegrees - (m_most.x - m_least.x) || longest < kDegrees / 4)
        {
            return;
        }
        const double border = end - kDegrees / 2;
        m_least = {INFINITY, INFINITY};
        m_most = {-INFINITY, -INFINITY};
        forEach([&](Line& line, bool) {
            for (Place& place : line)
            {
                place.x -= place.x >= border ? kDegrees : 0;
                m_least = {std::min(m_least.x, place.x), std::min(m_least.y, place.y)};
                m_most = {std::max(m_most.x, place.x), std::max(m_most.y, place.y)};
            }
        });
    }

    template <typename Projection>
    void AddDots(Drawing& drawing, const Projection& toPaper, double size) const
    {
        size_t count = 0;
        std::ranges::for_each(m_points, [&](const Shape& shape) { count += shape.lines[0].size(); });
        // Many of them would hide each other.
        const double radius = size / std::clamp(5 * std::sqrt(static_cast<double>(count)), 50.0, 330.0);
        constexpr Color kDot = {198, 62, 52};
        constexpr Color kWhite = {255, 255, 255};
        const int corners = count > 5000 ? 6 : count > 500 ? 10 : 20;
        if (count == 1 && m_areas.empty() && m_lines.empty())
        {
            // Only one place, with nothing around it
            const Place middle = toPaper(m_points[0].lines[0][0]);
            const double around = 6 * radius;
            drawing.strokes.push_back({.places = {{middle.x - around, middle.y - around},
                                                  {middle.x + around, middle.y - around},
                                                  {middle.x + around, middle.y + around},
                                                  {middle.x - around, middle.y + around}},
                                       .color = drawing.paper,
                                       .isArea = true});
        }
        for (const bool isEdge : {true, false})
        {
            // Around so many of them, nobody would see the edges.
            constexpr size_t kMostWithEdges = 3000;
            for (const Shape& shape : isEdge&& count > kMostWithEdges ? std::vector<Shape>() : m_points)
            {
                for (const Place& point : shape.lines[0])
                {
                    const Place middle = toPaper(point);
                    Drawing::Stroke dot{.color = isEdge ? kWhite : shape.look.fill.value_or(kDot), .isArea = true};
                    for (int i = 0; i < corners; ++i)
                    {
                        const double angle = 2 * std::numbers::pi * i / corners;
                        const double away = isEdge ? 1.4 * radius : radius;
                        dot.places.push_back({middle.x + away * std::cos(angle), middle.y + away * std::sin(angle)});
                    }
                    drawing.strokes.push_back(std::move(dot));
                }
            }
        }
    }

    std::vector<Shape> m_areas;
    std::vector<Shape> m_lines;
    std::vector<Shape> m_points; // each with only one list
    Place m_least = {INFINITY, INFINITY};
    Place m_most = {-INFINITY, -INFINITY};
    size_t m_count = 0;
};

bool IsNumber(const Place& place) noexcept
{
    constexpr double kFarthest = 1e9;
    return std::abs(place.x) < kFarthest && std::abs(place.y) < kFarthest;
}

// --- GeoJSON --------------------------------------------------------------------------------------------------------

constexpr int kDeepest = 20; // Collections can be in others.

Line ReadLine(const Json& list)
{
    Line line;
    for (const Json& item : list.Items())
    {
        const Place place = {item[size_t{0}].Number(NAN), item[1].Number(NAN)};
        if (IsNumber(place))
        {
            line.push_back(place);
        }
    }
    return line;
}

std::vector<Line> ReadLines(const Json& list)
{
    std::vector<Line> lines;
    std::ranges::transform(list.Items(), std::back_inserter(lines), ReadLine);
    return lines;
}

// "#ff0000" or "#f00"
std::optional<Color> ReadColor(const Json& value) noexcept
{
    std::string_view text = value.Text();
    text.remove_prefix(text.starts_with('#') ? 1 : 0);
    uint32_t number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number, 16);
    if (error != std::errc() || end != text.data() + text.size() || (text.size() != 6 && text.size() != 3))
    {
        return std::nullopt;
    }
    number =
        text.size() == 6 ? number : (number >> 8 & 15) * 0x110000 | (number >> 4 & 15) * 0x1100 | (number & 15) * 0x11;
    return Color{static_cast<uint8_t>(number >> 16), static_cast<uint8_t>(number >> 8), static_cast<uint8_t>(number)};
}

void ReadGeometry(const Json& geometry, const Look& look, Atlas& atlas, int depth)
{
    const std::string_view kind = geometry["type"].Text();
    const Json& places = geometry["coordinates"];
    if (kind == "Polygon"sv)
    {
        atlas.AddArea(ReadLines(places), look);
    }
    else if (kind == "MultiPolygon"sv)
    {
        std::vector<Line> lines;
        for (const Json& polygon : places.Items())
        {
            std::ranges::move(ReadLines(polygon), std::back_inserter(lines));
        }
        atlas.AddArea(std::move(lines), look);
    }
    else if (kind == "LineString"sv)
    {
        atlas.AddLine(ReadLine(places), look);
    }
    else if (kind == "MultiLineString"sv)
    {
        std::ranges::for_each(ReadLines(places), [&](Line& line) { atlas.AddLine(std::move(line), look); });
    }
    else if (kind == "MultiPoint"sv)
    {
        atlas.AddPoints(ReadLine(places), look);
    }
    else if (kind == "Point"sv)
    {
        const Place place = {places[size_t{0}].Number(NAN), places[1].Number(NAN)};
        atlas.AddPoints(IsNumber(place) ? Line{place} : Line(), look);
    }
    else if (depth < kDeepest)
    {
        for (const Json& part : geometry["geometries"].Items())
        {
            ReadGeometry(part, look, atlas, depth + 1);
        }
    }
}

void ReadGeoJson(const Json& root, Atlas& atlas, int depth = 0)
{
    const std::string_view kind = root["type"].Text();
    if (kind == "FeatureCollection"sv && depth < kDeepest)
    {
        std::ranges::for_each(root["features"].Items(), [&](const Json& item) { ReadGeoJson(item, atlas, depth + 1); });
        return;
    }
    // What GitHub and others understand
    const Json& details = root["properties"];
    const std::optional<Color> marker = ReadColor(details["marker-color"]);
    const Look look{.fill = marker ? marker : ReadColor(details["fill"]),
                    .border = ReadColor(details["stroke"]),
                    .opacity = std::clamp(details["fill-opacity"].Number(1), 0.05, 1.0)};
    ReadGeometry(kind == "Feature"sv ? root["geometry"] : root, look, atlas, 0);
}

// --- TopoJSON -------------------------------------------------------------------------------------------------------

// Every border is only written once, although it belongs to two neighbours.
class Topology
{
public:
    explicit Topology(const Json& root) : m_root(root)
    {
        const Json& scale = root["transform"]["scale"];
        const Json& moved = root["transform"]["translate"];
        const bool isPacked = !scale.IsNothing();
        for (const Json& arc : root["arcs"].Items())
        {
            Line line = ReadLine(arc);
            Place last;
            for (Place& place : line)
            {
                if (isPacked)
                {
                    // Whole numbers, each of which says how far it is from the last one
                    last = {last.x + place.x, last.y + place.y};
                    place = {last.x * scale[size_t{0}].Number(1) + moved[size_t{0}].Number(),
                             last.y * scale[1].Number(1) + moved[1].Number()};
                }
            }
            m_arcs.push_back(std::move(line));
        }
        m_scale = {isPacked ? scale[size_t{0}].Number(1) : 1, isPacked ? scale[1].Number(1) : 1};
        m_moved = {moved[size_t{0}].Number(), moved[1].Number()};
    }

    void Read(Atlas& atlas) const
    {
        // Whole countries come before their parts, which are more.
        std::vector<const Json*> objects;
        std::ranges::transform(m_root["objects"].Items(), std::back_inserter(objects),
                               [](const Json& each) { return &each; });
        std::ranges::stable_sort(objects, {}, [](const Json* each) { return (*each)["geometries"].Items().size(); });
        std::ranges::for_each(objects, [&](const Json* object) { ReadObject(*object, atlas, 0); });
    }

private:
    Line Join(const Json& numbers) const
    {
        Line line;
        for (const Json& item : numbers.Items())
        {
            const double number = item.Number(1e9);
            const bool isBackwards = number < 0; // Then -1 is the first one.
            const auto index = static_cast<size_t>(std::min(isBackwards ? -number - 1 : number, 1e9));
            if (index < m_arcs.size())
            {
                const Line& arc = m_arcs[index];
                isBackwards ? line.insert(line.end(), arc.rbegin(), arc.rend())
                            : line.insert(line.end(), arc.begin(), arc.end());
            }
        }
        return line;
    }

    void ReadObject(const Json& object, Atlas& atlas, int depth) const
    {
        const std::string_view kind = object["type"].Text();
        const Json& arcs = object["arcs"];
        const auto join = [&](const Json& item) { return Join(item); };
        if (kind == "Polygon"sv || kind == "MultiLineString"sv)
        {
            std::vector<Line> lines;
            std::ranges::transform(arcs.Items(), std::back_inserter(lines), join);
            if (kind == "Polygon"sv)
            {
                atlas.AddArea(std::move(lines), {});
                return;
            }
            std::ranges::for_each(lines, [&](Line& line) { atlas.AddLine(std::move(line), {}); });
        }
        else if (kind == "MultiPolygon"sv)
        {
            std::vector<Line> lines;
            for (const Json& polygon : arcs.Items())
            {
                std::ranges::transform(polygon.Items(), std::back_inserter(lines), join);
            }
            atlas.AddArea(std::move(lines), {});
        }
        else if (kind == "LineString"sv)
        {
            atlas.AddLine(Join(arcs), {});
        }
        else if (kind == "Point"sv || kind == "MultiPoint"sv)
        {
            const Json& places = object["coordinates"];
            Line points = kind == "MultiPoint"sv ? ReadLine(places)
                                                 : Line{{places[size_t{0}].Number(NAN), places[1].Number(NAN)}};
            std::erase_if(points, [](const Place& point) { return !IsNumber(point); });
            std::ranges::for_each(points, [&](Place& point) {
                point = {point.x * m_scale.x + m_moved.x, point.y * m_scale.y + m_moved.y};
            });
            atlas.AddPoints(std::move(points), {});
        }
        else if (depth < kDeepest)
        {
            std::ranges::for_each(object["geometries"].Items(),
                                  [&](const Json& part) { ReadObject(part, atlas, depth + 1); });
        }
    }

    const Json& m_root;
    std::vector<Line> m_arcs;
    Place m_scale{1, 1};
    Place m_moved;
};

// --- Shapefiles -----------------------------------------------------------------------------------------------------

constexpr size_t kHead = 100;

bool IsShapefile(Bytes file) noexcept
{
    constexpr uint32_t kMark = 9994;
    constexpr uint32_t kVersion = 1000;
    return file.size() >= kHead && AV_RB32(file.data()) == kMark && AV_RL32(&file[28]) == kVersion;
}

void ReadShapefile(Bytes file, Atlas& atlas)
{
    const auto placeAt = [](Bytes data, size_t offset) {
        return Place{std::bit_cast<double>(AV_RL64(&data[offset])), std::bit_cast<double>(AV_RL64(&data[offset + 8]))};
    };
    Line all; // points of which each is a record of its own
    for (Bytes rest = file.subspan(kHead); rest.size() > 12;)
    {
        // The number of the record, how many pairs of bytes it has, and what it is
        const size_t length = std::min<size_t>(size_t{2} * AV_RB32(&rest[4]), rest.size() - 8);
        const Bytes record = rest.subspan(8, length);
        rest = rest.subspan(8 + length);
        if (record.size() < 20)
        {
            continue; // It is empty.
        }
        constexpr uint32_t kPatches = 31;
        const uint32_t whole = AV_RL32(record.data());
        const uint32_t kind = whole == kPatches ? 5 : whole % 10; // The others have a height or a measure as well.
        if (kind == 1)
        {
            all.push_back(placeAt(record, 4));
            continue;
        }
        constexpr size_t kBounds = 36;
        const bool hasParts = kind == 3 || kind == 5;
        if ((!hasParts && kind != 8) || record.size() < kBounds + 8)
        {
            continue;
        }
        const size_t parts = hasParts ? AV_RL32(&record[kBounds]) : 0;
        const size_t count = AV_RL32(&record[kBounds + (hasParts ? 4 : 0)]);
        const size_t kinds = whole == kPatches ? parts : 0;
        const size_t offset = kBounds + (hasParts ? 8 : 4);
        if (parts > record.size() / 4 || count > record.size() / 16 ||
            offset + 4 * (parts + kinds) + 16 * count > record.size())
        {
            continue;
        }
        const size_t begin = offset + 4 * (parts + kinds);
        std::vector<Line> lines;
        for (size_t part = 0; part < std::max<size_t>(parts, 1); ++part)
        {
            const size_t from = parts > 0 ? AV_RL32(&record[offset + 4 * part]) : 0;
            const size_t to = part + 1 < parts ? AV_RL32(&record[offset + 4 * (part + 1)]) : count;
            Line line;
            for (size_t i = from; i < std::min(to, count); ++i)
            {
                if (const Place place = placeAt(record, begin + 16 * i); IsNumber(place))
                {
                    line.push_back(place);
                }
            }
            lines.push_back(std::move(line));
        }
        if (kind == 5)
        {
            atlas.AddArea(std::move(lines), {});
        }
        else if (kind == 3)
        {
            std::ranges::for_each(lines, [&](Line& line) { atlas.AddLine(std::move(line), {}); });
        }
        else
        {
            atlas.AddPoints(std::move(lines[0]), {});
        }
    }
    std::erase_if(all, [](const Place& place) { return !IsNumber(place); });
    atlas.AddPoints(std::move(all), {});
}

} // namespace

bool IsAtlas(std::span<const uint8_t> beginning) noexcept
{
    if (IsShapefile(beginning))
    {
        return true;
    }
    constexpr size_t kEnough = 8000;
    std::string_view text(reinterpret_cast<const char*>(beginning.data()), std::min(beginning.size(), kEnough));
    text.remove_prefix(std::min(text.find_first_not_of("\xef\xbb\xbf \t\r\n"), text.size()));
    const auto has = [&](std::string_view word) { return text.find(word) != text.npos; };
    return text.starts_with('{') && has("\"type\""sv) &&
           (has("\"FeatureCollection\""sv) || has("\"Topology\""sv) ||
            ((has("\"Feature\""sv) || has("\"geometries\""sv) || has("Polygon\""sv) || has("LineString\""sv)) &&
             has("\"coordinates\""sv)));
}

std::unique_ptr<PictureReader> OpenAtlas(std::span<const uint8_t> file)
{
    Atlas atlas;
    if (IsShapefile(file))
    {
        ReadShapefile(file, atlas);
        return std::make_unique<DrawingReader>(atlas.Draw());
    }
    // Every number becomes something that needs much more memory than its text.
    constexpr size_t kLargest = 64 << 20;
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), file.size() > kLargest);
    std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    text.remove_prefix(text.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
    const Json root = Json::Parse(text);
    root["type"].Text() == "Topology"sv ? Topology(root).Read(atlas) : ReadGeoJson(root, atlas);
    return std::make_unique<DrawingReader>(atlas.Draw());
}

} // namespace lc
