#include "pch.h"

#include "image/drawing.h"
#include "image/track_reader.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numbers>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Color = Drawing::Color;
using Place = Drawing::Place;

constexpr HRESULT kNothing = WINCODEC_ERR_BADIMAGE;

// How far something is away from Greenwich to the east, and from the equator to the north, in degrees
struct Spot
{
    double east = 0;
    double north = 0;
};

// Everything in a file
class Map
{
public:
    // The next spots belong to another line.
    void Lift() noexcept { m_isDown = false; }
    // The next lines belong to another way, which gets another colour.
    void BeginWay() noexcept
    {
        m_isDown = false;
        m_way += !m_lines.empty() && m_lines.back().way == m_way ? 1 : 0;
    }
    void GoTo(const Spot& spot)
    {
        if (!IsReal(spot))
        {
            return;
        }
        if (!m_isDown)
        {
            m_lines.push_back({.way = m_way});
            m_isDown = true;
        }
        Add(m_lines.back().spots, spot);
    }
    void AddPoint(const Spot& spot)
    {
        if (IsReal(spot))
        {
            Add(m_points, spot);
        }
    }
    void AddArea(const std::vector<Spot>& corners)
    {
        m_areas.emplace_back();
        std::ranges::for_each(corners, [&](const Spot& corner) { Add(m_areas.back(), corner); });
    }

    Drawing Draw() const
    {
        // The colours of a printed map, on which every line can be seen
        constexpr std::array<Color, 8> kWays = {{{228, 78, 38},
                                                 {24, 98, 178},
                                                 {22, 138, 84},
                                                 {142, 60, 162},
                                                 {206, 150, 0},
                                                 {0, 140, 154},
                                                 {200, 40, 110},
                                                 {110, 84, 60}}};
        constexpr Color kBegin = {30, 150, 70};
        constexpr Color kEnd = {40, 40, 48};
        constexpr Color kWhite = {255, 255, 255};
        Drawing drawing{.paper = {236, 235, 228}, .isInOrder = true, .narrowest = 0.62};

        Place least = {INFINITY, INFINITY};
        Place most = {-INFINITY, -INFINITY};
        const auto toPlaces = [&](const std::vector<Spot>& spots) {
            std::vector<Place> places(spots.size());
            std::ranges::transform(spots, places.begin(), ToPlace);
            for (const Place& place : places)
            {
                least = {std::min(least.x, place.x), std::min(least.y, place.y)};
                most = {std::max(most.x, place.x), std::max(most.y, place.y)};
            }
            return places;
        };
        std::vector<std::vector<Place>> areas;
        std::ranges::transform(m_areas, std::back_inserter(areas), toPlaces);
        std::vector<std::vector<Place>> lines;
        std::ranges::transform(m_lines, std::back_inserter(lines),
                               [&](const Line& line) { return toPlaces(line.spots); });
        const std::vector<Place> points = toPlaces(m_points);
        THROW_HR_IF(kNothing, areas.empty() && lines.empty() && points.empty());
        const double size = std::max(most.x - least.x, most.y - least.y);
        constexpr double kSmallest = 1e-7; // less than a metre
        THROW_HR_IF(kNothing, size < kSmallest);

        for (std::vector<Place>& area : areas)
        {
            drawing.strokes.push_back({.places = area, .color = {120, 160, 120}, .opacity = 0.45, .isArea = true});
            area.push_back(area.front());
            drawing.strokes.push_back({.places = std::move(area), .color = {70, 110, 80}, .width = size / 200});
        }
        for (const bool isEdge : {true, false})
        {
            for (size_t i = 0; i < lines.size(); ++i)
            {
                drawing.strokes.push_back({.places = lines[i],
                                           .color = isEdge ? kWhite : kWays[m_lines[i].way % kWays.size()],
                                           .width = size / (isEdge ? 36 : 64)});
            }
        }
        const auto addDot = [&](const Place& middle, double radius, const Color& color) {
            constexpr int kCorners = 24;
            Drawing::Stroke dot{.color = color, .isArea = true};
            for (int i = 0; i < kCorners; ++i)
            {
                const double angle = 2 * std::numbers::pi * i / kCorners;
                dot.places.push_back({middle.x + radius * std::cos(angle), middle.y + radius * std::sin(angle)});
            }
            drawing.strokes.push_back(std::move(dot));
        };
        // Many of them would hide each other.
        const double radius = size / std::clamp(4 * std::sqrt(static_cast<double>(points.size())), 45.0, 160.0);
        for (const Place& point : points)
        {
            addDot(point, 1.35 * radius, kWhite);
            addDot(point, radius, kWays[1]);
        }
        if (!lines.empty())
        {
            for (const auto& [place, color] :
                 {std::pair{lines.back().back(), kEnd}, std::pair{lines.front().front(), kBegin}})
            {
                addDot(place, size / 32, kWhite);
                addDot(place, size / 44, color);
            }
        }
        return drawing;
    }

private:
    struct Line
    {
        size_t way = 0;
        std::vector<Spot> spots;
    };

    // Devices write zeros until they know where they are.
    static bool IsReal(const Spot& spot) noexcept
    {
        return std::abs(spot.east) <= 360 && std::abs(spot.north) <= 90 && (spot.east != 0 || spot.north != 0);
    }

    // As on all maps on the web, where every angle is right
    static Place ToPlace(const Spot& spot) noexcept
    {
        constexpr double kRadian = std::numbers::pi / 180;
        constexpr double kFarthest = 85;
        const double north = std::clamp(spot.north, -kFarthest, kFarthest) * kRadian;
        return {spot.east * kRadian, std::asinh(std::tan(north))};
    }

    void Add(std::vector<Spot>& spots, Spot spot)
    {
        constexpr size_t kMost = 5'000'000;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_count > kMost);
        if (!spots.empty())
        {
            // In the Pacific, 180 degrees to the east are followed by 180 degrees to the west.
            spot.east += 360 * std::round((spots.back().east - spot.east) / 360);
        }
        spots.push_back(spot);
    }

    std::vector<Line> m_lines;
    std::vector<Spot> m_points;
    std::vector<std::vector<Spot>> m_areas;
    size_t m_count = 0;
    size_t m_way = 0;
    bool m_isDown = false;
};

// --- Texts ---------------------------------------------------------------------------------------------------------

double ToNumber(std::string_view text) noexcept
{
    text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n+"), text.size()));
    double number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : NAN;
}

double NumberIn(std::string_view tag, std::string_view name) noexcept
{
    const size_t place = tag.find(name);
    const size_t quote = place == tag.npos ? tag.npos : tag.find_first_of("\"'", place + name.size());
    return quote == tag.npos ? NAN : ToNumber(tag.substr(quote + 1));
}

// Calls something for every element, with its name, what else is in the tag, and the text behind it.
template <typename F>
void ForElements(std::string_view text, F call)
{
    for (size_t place = text.find('<'); place != text.npos;)
    {
        const size_t end = std::min(text.find('>', place), text.size());
        const size_t next = text.find('<', place + 1);
        const std::string_view tag = text.substr(place + 1, end - place - 1);
        const size_t length = std::min(tag.find_first_of(" \t\r\n/", 1), tag.size());
        std::string_view name = tag.substr(0, length);
        const bool isEnd = name.starts_with('/');
        name.remove_prefix(isEnd ? 1 : 0);
        name.remove_prefix(name.find(':') + 1); // 0 if there is none
        const size_t begin = std::min(end + 1, text.size());
        call(name, isEnd, tag, text.substr(begin, next == text.npos ? text.npos : std::max(next, begin) - begin));
        place = next;
    }
}

// GPS Exchange Format
void ReadGpx(std::string_view text, Map& map)
{
    ForElements(text, [&](std::string_view name, bool isEnd, std::string_view tag, std::string_view) {
        const auto spot = [&] { return Spot{NumberIn(tag, "lon"), NumberIn(tag, "lat")}; };
        if (isEnd)
        {
            return;
        }
        if (name == "trkpt" || name == "rtept")
        {
            map.GoTo(spot());
        }
        else if (name == "wpt")
        {
            map.AddPoint(spot());
        }
        else if (name == "trkseg")
        {
            map.Lift();
        }
        else if (name == "trk" || name == "rte")
        {
            map.BeginWay();
        }
    });
}

// Google Earth. The places are lists of three numbers.
void ReadKml(std::string_view text, Map& map)
{
    bool isArea = false;
    bool isPoint = false;
    ForElements(text, [&](std::string_view name, bool isEnd, std::string_view, std::string_view content) {
        if (name == "Polygon")
        {
            isArea = !isEnd;
        }
        else if (name == "Point")
        {
            isPoint = !isEnd;
        }
        else if (isEnd)
        {
            return;
        }
        else if (name == "Placemark" || name == "Track")
        {
            map.BeginWay();
        }
        else if (name == "coord")
        {
            const size_t gap = content.find(' ');
            map.GoTo({ToNumber(content), gap == content.npos ? NAN : ToNumber(content.substr(gap))});
        }
        else if (name == "coordinates")
        {
            std::vector<Spot> spots;
            for (size_t i = content.find_first_not_of(" \t\r\n"); i < content.size();)
            {
                const size_t end = std::min(content.find_first_of(" \t\r\n", i), content.size());
                const std::string_view numbers = content.substr(i, end - i);
                const size_t comma = numbers.find(',');
                if (comma != numbers.npos)
                {
                    spots.push_back({ToNumber(numbers), ToNumber(numbers.substr(comma + 1))});
                }
                i = content.find_first_not_of(" \t\r\n", end);
            }
            std::erase_if(spots, [](const Spot& spot) { return std::isnan(spot.east) || std::isnan(spot.north); });
            if (isPoint || spots.size() == 1)
            {
                std::ranges::for_each(spots, [&](const Spot& spot) { map.AddPoint(spot); });
            }
            else if (isArea && !spots.empty())
            {
                map.AddArea(spots);
            }
            else
            {
                map.Lift();
                std::ranges::for_each(spots, [&](const Spot& spot) { map.GoTo(spot); });
            }
        }
    });
}

// Garmin Training Center
void ReadTcx(std::string_view text, Map& map)
{
    Spot spot;
    ForElements(text, [&](std::string_view name, bool isEnd, std::string_view, std::string_view content) {
        if (name == "LatitudeDegrees" && !isEnd)
        {
            spot.north = ToNumber(content);
        }
        else if (name == "LongitudeDegrees" && !isEnd)
        {
            spot.east = ToNumber(content);
        }
        else if (name == "Position" && isEnd)
        {
            map.GoTo(spot);
        }
        else if ((name == "Activity" || name == "Course") && !isEnd)
        {
            map.BeginWay();
        }
    });
}

// What pilots of gliders record: B, the time, and degrees and minutes with three more digits
void ReadIgc(std::string_view text, Map& map)
{
    while (!text.empty())
    {
        const size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (!line.starts_with('B') || line.size() < 24)
        {
            continue;
        }
        const auto toDegrees = [&](size_t place, size_t digits, char other) {
            const double degrees = ToNumber(line.substr(place, digits));
            const double minutes = ToNumber(line.substr(place + digits, 5)) / 1000;
            return (line[place + digits + 5] == other ? -1 : 1) * (degrees + minutes / 60);
        };
        map.GoTo({toDegrees(15, 3, 'W'), toDegrees(7, 2, 'S')});
    }
}

// --- Watches -------------------------------------------------------------------------------------------------------

// Garmin and many others. Every message has a number, and its fields were described before. See
// https://developer.garmin.com/fit/protocol.
void ReadFit(std::span<const uint8_t> data, Map& map)
{
    struct Message
    {
        bool isPlace = false;
        bool isBigEndian = false;
        size_t length = 0;
        size_t east = SIZE_MAX;
        size_t north = SIZE_MAX;
    };
    constexpr int kRecord = 20;
    constexpr size_t kPlaceLength = 4;
    std::array<Message, 16> messages{};
    const size_t end = std::min<size_t>(data.size(), data[0] + size_t{AV_RL32(&data[4])});
    for (size_t place = data[0]; place < end;)
    {
        const int header = data[place++];
        const bool isShort = (header & 0x80) != 0; // with a time
        Message& message = messages[isShort ? header >> 5 & 3 : header & 0xf];
        if (!isShort && (header & 0x40) != 0)
        {
            if (place + 5 > end)
            {
                break;
            }
            message = {.isBigEndian = data[place + 1] == 1};
            const uint8_t* const number = &data[place + 2];
            message.isPlace = (message.isBigEndian ? AV_RB16(number) : AV_RL16(number)) == kRecord;
            size_t count = data[place + 4];
            place += 5;
            for (; count > 0 && place + 3 <= end; --count, place += 3)
            {
                const bool isWhole = data[place + 1] == kPlaceLength;
                message.north = data[place] == 0 && isWhole ? message.length : message.north;
                message.east = data[place] == 1 && isWhole ? message.length : message.east;
                message.length += data[place + 1];
            }
            if ((header & 0x20) != 0 && place < end) // those of other makers
            {
                for (count = data[place++]; count > 0 && place + 3 <= end; --count, place += 3)
                {
                    message.length += data[place + 1];
                }
            }
            continue;
        }
        if (message.length == 0 || message.length > end - place)
        {
            break;
        }
        if (message.isPlace && message.east != SIZE_MAX && message.north != SIZE_MAX)
        {
            constexpr int32_t kUnknown = 0x7fffffff;
            const auto read = [&](size_t offset) {
                const uint8_t* const number = &data[place + offset];
                return static_cast<int32_t>(message.isBigEndian ? AV_RB32(number) : AV_RL32(number));
            };
            const int32_t east = read(message.east);
            const int32_t north = read(message.north);
            if (east != kUnknown && north != kUnknown)
            {
                constexpr double kUnit = 180.0 / 0x80000000;
                map.GoTo({kUnit * east, kUnit * north});
            }
        }
        place += message.length;
    }
}

bool IsFit(std::span<const uint8_t> data) noexcept
{
    constexpr std::string_view kMark = ".FIT";
    return data.size() > 12 && data[0] >= 12 && std::ranges::equal(data.subspan(8, 4), kMark, {}, {}, [](char letter) {
               return static_cast<uint8_t>(letter);
           });
}

using Read = void (*)(std::string_view text, Map& map);

Read FindRead(std::string_view text) noexcept
{
    return text.find("<gpx"sv) != text.npos                      ? ReadGpx
           : text.find("<kml"sv) != text.npos                    ? ReadKml
           : text.find("<TrainingCenterDatabase"sv) != text.npos ? ReadTcx
                                                                 : nullptr;
}

} // namespace

bool IsTrack(std::span<const uint8_t> beginning, const wchar_t* name) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    const size_t first = text.find_first_not_of("\xef\xbb\xbf \t\r\n");
    const bool isText = first != text.npos && text[first] == '<' && FindRead(text) != nullptr;
    const bool isFlight = name && _wcsicmp(PathFindExtensionW(name), L".igc") == 0 && text.starts_with('A');
    return IsFit(beginning) || isText || isFlight;
}

std::unique_ptr<PictureReader> OpenTrack(std::span<const uint8_t> file)
{
    const std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    Map map;
    if (IsFit(file))
    {
        ReadFit(file, map);
    }
    else
    {
        constexpr size_t kBeginning = 4096;
        const Read read = FindRead(text.substr(0, kBeginning));
        (read ? read : ReadIgc)(text, map);
    }
    return std::make_unique<DrawingReader>(map.Draw());
}

} // namespace lc
