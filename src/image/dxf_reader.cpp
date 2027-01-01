#include "pch.h"

#include "image/dxf_reader.h"
#include "image/drawing.h"
#include "image/model_reader.h"
#include "image/step_geometry.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Color = Drawing::Color;
using Place = Drawing::Place;

constexpr double kTurn = step::kTurn;

// Where the two axes and the middle of something go
struct Move
{
    Place right = {1, 0};
    Place up = {0, 1};
    Place middle;

    Place operator()(const Place& place) const noexcept
    {
        return {middle.x + right.x * place.x + up.x * place.y, middle.y + right.y * place.x + up.y * place.y};
    }
    // First the other one, and then this one
    Move After(const Move& other) const noexcept
    {
        const auto turn = [&](const Place& way) {
            return Place{right.x * way.x + up.x * way.y, right.y * way.x + up.y * way.y};
        };
        return {turn(other.right), turn(other.up), (*this)(other.middle)};
    }
};

// Nothing if it has the colour of what it belongs to
using Paint = std::optional<Color>;

struct Stroke
{
    std::vector<Place> places;
    Paint paint;
    double width = 0;         // 0 if it is as thin as possible
    bool isArea = false;      // It is filled instead.
    bool isPale = false;      // with a pattern, which nobody could see
    std::vector<size_t> ends; // of the lines around an area
};

struct Insert
{
    std::string_view block;
    Move move;
    Paint paint;
};

struct Block
{
    Place base;
    std::vector<Stroke> strokes;
    std::vector<Insert> inserts;
};

// --- Reading -------------------------------------------------------------------------------------------------------

struct Group
{
    int code = -1; // what the value means
    std::string_view value;
};

double ToNumber(std::string_view text) noexcept
{
    double number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return std::isfinite(number) ? number : 0;
}

int ToInteger(std::string_view text) noexcept
{
    int number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
}

std::string_view Trim(std::string_view text) noexcept
{
    const size_t begin = std::min(text.find_first_not_of(" \t\r"), text.size());
    text.remove_prefix(begin);
    return text.substr(0, text.find_last_not_of(" \t\r") + 1);
}

// Every value has two lines: a number that says what it means, and the value itself.
Group TakeGroup(std::string_view& text) noexcept
{
    const auto takeLine = [&] {
        // On old Macs, a line only had the first of the two letters at its end.
        const size_t end = std::min(text.find_first_of("\r\n"), text.size());
        const std::string_view line = Trim(text.substr(0, end));
        text.remove_prefix(end);
        text.remove_prefix(text.starts_with("\r\n"sv) ? 2 : std::min<size_t>(text.size(), 1));
        return line;
    };
    if (text.empty())
    {
        return {};
    }
    const std::string_view code = takeLine();
    return {code.empty() ? 1000 : ToInteger(code), takeLine()};
}

// The numbers of the palette that all of these programs have in common
Color FromPalette(int number) noexcept
{
    constexpr Color kFirst[] = {{0, 0, 0},   {255, 0, 0},   {255, 255, 0}, {0, 255, 0},     {0, 255, 255},
                                {0, 0, 255}, {255, 0, 255}, {0, 0, 0},     {128, 128, 128}, {192, 192, 192}};
    constexpr uint8_t kGreys[] = {51, 91, 132, 173, 214, 255};
    if (number < 10)
    {
        return kFirst[std::clamp(number, 0, 9)];
    }
    if (number >= 250)
    {
        const uint8_t grey = kGreys[std::min(number - 250, 5)];
        return {grey, grey, grey};
    }
    // Ten kinds of every colour: five that become darker, and the same again half as colourful
    constexpr double kBright[] = {1, 0.74, 0.5, 0.41, 0.31};
    const double hue = (number / 10 - 1) / 4.0; // from 0 to 6
    const double bright = 255 * kBright[number % 10 / 2];
    const double pale = number % 2 == 0 ? 0 : 0.5;
    const auto channel = [&](double middle) {
        const double away = std::abs(std::remainder(hue - middle, 6));
        const double share = std::clamp(2 - away, 0.0, 1.0);
        return static_cast<uint8_t>(bright * (pale + (1 - pale) * share) + 0.5);
    };
    return {channel(0), channel(2), channel(4)};
}

// These programs have a black background, but paper is white. So what is white becomes black, and yellow darker.
Color OnPaper(const Color& color) noexcept
{
    constexpr int kBrightest = 170;
    const int luma = (77 * color[0] + 150 * color[1] + 29 * color[2]) / 256;
    if (luma > 230)
    {
        return {0, 0, 0};
    }
    Color darker = color;
    for (uint8_t& channel : darker)
    {
        channel = luma > kBrightest ? static_cast<uint8_t>(channel * kBrightest / luma) : channel;
    }
    return darker;
}

// The numbers of one line, circle or whatever it is
class Entity
{
public:
    std::string_view kind;
    std::vector<Group> groups;

    double Number(int code, double usual = 0) const noexcept
    {
        const auto found = std::ranges::find(groups, code, &Group::code);
        return found != groups.end() ? ToNumber(found->value) : usual;
    }
    int Integer(int code, int usual = 0) const noexcept
    {
        const auto found = std::ranges::find(groups, code, &Group::code);
        return found != groups.end() ? ToInteger(found->value) : usual;
    }
    std::string_view Text(int code) const noexcept
    {
        const auto found = std::ranges::find(groups, code, &Group::code);
        return found != groups.end() ? found->value : std::string_view();
    }
    Place PlaceAt(int code) const noexcept { return {Number(code), Number(code + 10)}; }
};

class DxfFile
{
public:
    explicit DxfFile(std::string_view text)
    {
        std::string_view section;
        Block* block = &m_whole;
        Entity entity;
        for (Group group = TakeGroup(text); group.code >= 0;)
        {
            if (group.code != 0)
            {
                section = group.code == 2 && section == "SECTION"sv ? group.value : section;
                group = TakeGroup(text);
                continue;
            }
            // Everything begins with a zero, and goes on until the next one.
            entity.kind = group.value;
            entity.groups.clear();
            if (entity.kind == "SECTION"sv || entity.kind == "ENDSEC"sv)
            {
                section = entity.kind;
                group = TakeGroup(text);
                continue;
            }
            constexpr size_t kMostGroups = 5'000'000;
            for (group = TakeGroup(text); group.code > 0; group = TakeGroup(text))
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), entity.groups.size() >= kMostGroups);
                entity.groups.push_back(group);
            }
            if (section == "TABLES"sv && entity.kind == "LAYER"sv)
            {
                const int color = entity.Integer(62, 7);
                const bool isFrozen = (entity.Integer(70) & 1) != 0;
                m_layers[entity.Text(2)] = {ColorOf(entity, std::abs(color)), color >= 0 && !isFrozen};
            }
            else if (section == "BLOCKS"sv && entity.kind == "BLOCK"sv)
            {
                block = &m_blocks[entity.Text(2)];
                block->base = entity.PlaceAt(10);
            }
            else if (section == "BLOCKS"sv || section == "ENTITIES"sv)
            {
                Add(entity, section == "BLOCKS"sv ? *block : entity.Integer(67) == 1 ? m_paper : m_whole);
            }
        }
        Flush();
    }

    // Everything at its place, with its colour
    std::vector<Drawing::Stroke> Draw()
    {
        for (const Block* sheet : {&m_whole, &m_paper})
        {
            if (m_drawn.empty())
            {
                Draw(*sheet, {}, Color{0, 0, 0}, 0);
            }
        }
        return std::move(m_drawn);
    }

    // Some of them only have surfaces.
    Model TakeModel() noexcept { return std::move(m_model); }

private:
    struct Layer
    {
        Color color{};
        bool isVisible = true;
    };

    static Color ColorOf(const Entity& entity, int number) noexcept
    {
        const int exact = entity.Integer(420, -1);
        return exact >= 0 ? Color{static_cast<uint8_t>(exact >> 16), static_cast<uint8_t>(exact >> 8),
                                  static_cast<uint8_t>(exact)}
                          : FromPalette(number);
    }

    // What is on the first layer looks like the thing it belongs to.
    Paint PaintOf(const Entity& entity) const
    {
        constexpr int kLikeBlock = 0;
        constexpr int kLikeLayer = 256;
        const int number = entity.Integer(62, kLikeLayer);
        if (number == kLikeBlock)
        {
            return std::nullopt;
        }
        if (number != kLikeLayer || entity.Integer(420, -1) >= 0)
        {
            return ColorOf(entity, number);
        }
        const std::string_view name = entity.Text(8);
        const auto layer = m_layers.find(name);
        return name == "0"sv && m_isInBlock ? std::nullopt
               : layer != m_layers.end()    ? Paint(layer->second.color)
                                            : Paint(Color{0, 0, 0});
    }

    // --- Shapes -----------------------------------------------------------------------------------------------------

    template <typename At>
    static void AddCurve(std::vector<Place>& places, double from, double to, const At& at)
    {
        constexpr double kStep = kTurn / 64;
        const double steps = std::clamp(std::ceil(std::abs(to - from) / kStep), 1.0, 1000.0);
        for (double i = 0; i <= steps; ++i)
        {
            places.push_back(at(from + (to - from) * i / steps));
        }
    }

    // In degrees, and always to the left
    static void AddArc(std::vector<Place>& places, const Place& middle, double radius, double from, double to)
    {
        const double begin = from * kTurn / 360;
        double way = to * kTurn / 360 - begin;
        way -= std::floor(way / kTurn) * kTurn;
        AddCurve(places, begin, begin + (way > 1e-9 ? way : kTurn), [&](double angle) {
            return Place{middle.x + radius * std::cos(angle), middle.y + radius * std::sin(angle)};
        });
    }

    // The number says how much the way to the next point is bent: 1 is half a circle.
    static void AddBend(std::vector<Place>& places, const Place& from, const Place& to, double bend)
    {
        places.push_back(from);
        const Place way = {to.x - from.x, to.y - from.y};
        const double length = std::hypot(way.x, way.y);
        if (std::abs(bend) < 1e-6 || !(length > 0))
        {
            return;
        }
        const double angle = 4 * std::atan(bend);
        const double away = (1 - bend * bend) / (4 * bend); // of the middle, to the left
        const Place middle = {(from.x + to.x) / 2 - way.y * away, (from.y + to.y) / 2 + way.x * away};
        const double radius = std::hypot(from.x - middle.x, from.y - middle.y);
        const double begin = std::atan2(from.y - middle.y, from.x - middle.x);
        AddCurve(places, begin, begin + angle, [&](double each) {
            return Place{middle.x + radius * std::cos(each), middle.y + radius * std::sin(each)};
        });
    }

    static void AddEllipse(std::vector<Place>& places, const Place& middle, const Place& axis, double ratio,
                           double from, double to)
    {
        double way = to - from;
        way -= std::floor(way / kTurn) * kTurn;
        AddCurve(places, from, from + (way > 1e-9 ? way : kTurn), [&](double angle) {
            const double along = std::cos(angle);
            const double across = std::sin(angle) * ratio;
            return Place{middle.x + axis.x * along - axis.y * across, middle.y + axis.y * along + axis.x * across};
        });
    }

    static void AddSpline(std::vector<Place>& places, size_t degree, std::vector<double> knots,
                          const std::vector<Place>& points, const std::vector<double>& weights)
    {
        const step::Knots curve{degree, std::move(knots)};
        const bool isUsable = degree > 0 && degree <= step::Knots::kMostDegree && points.size() > degree &&
                              curve.values.size() == points.size() + degree + 1 &&
                              std::ranges::is_sorted(curve.values) && curve.End() > curve.Begin();
        if (!isUsable)
        {
            // At least it goes along there.
            places.insert(places.end(), points.begin(), points.end());
            return;
        }
        const size_t steps = std::clamp<size_t>(6 * (points.size() - degree), 12, 5000);
        for (size_t i = 0; i <= steps; ++i)
        {
            step::Knots::Shares shares{};
            const double share = static_cast<double>(i) / static_cast<double>(steps);
            const size_t first = curve.SharesAt(curve.Begin() + (curve.End() - curve.Begin()) * share, shares);
            Place sum;
            double weight = 0;
            for (size_t j = 0; j <= degree; ++j)
            {
                const double each = shares[j] * (first + j < weights.size() ? weights[first + j] : 1);
                sum = {sum.x + points[first + j].x * each, sum.y + points[first + j].y * each};
                weight += each;
            }
            if (weight != 0)
            {
                places.push_back({sum.x / weight, sum.y / weight});
            }
        }
    }

    void Add(const Entity& entity, Block& block)
    {
        m_isInBlock = &block != &m_whole && &block != &m_paper;
        const std::string_view kind = entity.kind;
        const auto layer = m_layers.find(entity.Text(8));
        if (kind == "VERTEX"sv && m_line)
        {
            m_vertices.push_back({entity.PlaceAt(10), entity.Number(42)});
            return;
        }
        Flush();
        if ((layer != m_layers.end() && !layer->second.isVisible) || entity.Integer(60) == 1)
        {
            return;
        }
        Stroke stroke{.paint = PaintOf(entity)};
        std::vector<Place>& places = stroke.places;
        const bool isMirrored = entity.Number(230, 1) < 0;
        const auto finish = [&](bool mayBeMirrored) {
            for (Place& place : places)
            {
                place.x = mayBeMirrored && isMirrored ? -place.x : place.x;
            }
            if (places.size() > 1)
            {
                block.strokes.push_back(std::move(stroke));
            }
        };
        if (kind == "LINE"sv)
        {
            places = {entity.PlaceAt(10), entity.PlaceAt(11)};
            finish(false);
        }
        else if (kind == "CIRCLE"sv || kind == "ARC"sv)
        {
            const bool isWhole = kind == "CIRCLE"sv;
            AddArc(places, entity.PlaceAt(10), entity.Number(40), isWhole ? 0 : entity.Number(50),
                   isWhole ? 360 : entity.Number(51));
            finish(true);
        }
        else if (kind == "ELLIPSE"sv)
        {
            AddEllipse(places, entity.PlaceAt(10), entity.PlaceAt(11), entity.Number(40) * (isMirrored ? -1 : 1),
                       entity.Number(41), entity.Number(42, kTurn));
            finish(false);
        }
        else if (kind == "LWPOLYLINE"sv)
        {
            for (const Group& group : entity.groups)
            {
                if (group.code == 10)
                {
                    m_vertices.push_back({{ToNumber(group.value), 0}, 0});
                }
                else if (!m_vertices.empty() && (group.code == 20 || group.code == 42))
                {
                    (group.code == 20 ? m_vertices.back().place.y : m_vertices.back().bend) = ToNumber(group.value);
                }
            }
            Join(places, (entity.Integer(70) & 1) != 0);
            finish(true);
        }
        else if (kind == "POLYLINE"sv)
        {
            // Its points follow, each as something of its own. Those of surfaces are left out.
            constexpr int kSurfaces = 16 | 64;
            const int flags = entity.Integer(70);
            if ((flags & kSurfaces) == 0)
            {
                m_line = std::move(stroke);
                m_isLineClosed = (flags & 1) != 0;
                m_isLineMirrored = isMirrored;
                m_lineBlock = &block;
            }
        }
        else if (kind == "SPLINE"sv)
        {
            std::vector<double> knots;
            std::vector<double> weights;
            std::vector<Place> points;
            std::vector<Place> passed; // where it goes through, if nothing else is known
            for (const Group& group : entity.groups)
            {
                const double number = ToNumber(group.value);
                switch (group.code)
                {
                case 40:
                    knots.push_back(number);
                    break;
                case 41:
                    weights.push_back(number);
                    break;
                case 10:
                case 11:
                    (group.code == 10 ? points : passed).push_back({number, 0});
                    break;
                case 20:
                case 21:
                    if (std::vector<Place>& list = group.code == 20 ? points : passed; !list.empty())
                    {
                        list.back().y = number;
                    }
                    break;
                default:
                    break;
                }
            }
            AddSpline(places, static_cast<size_t>(std::clamp(entity.Integer(71), 0, 100)), std::move(knots),
                      points.empty() ? passed : points, weights);
            finish(false);
        }
        else if (kind == "SOLID"sv || kind == "TRACE"sv)
        {
            const bool isTriangle = entity.Text(13).empty();
            places = {entity.PlaceAt(10), entity.PlaceAt(11), entity.PlaceAt(isTriangle ? 12 : 13), entity.PlaceAt(12)};
            stroke.isArea = true;
            finish(true);
        }
        else if (kind == "HATCH"sv)
        {
            ReadArea(entity, stroke);
            stroke.isArea = true;
            stroke.isPale = entity.Integer(70) != 1;
            finish(true);
        }
        else if (kind == "3DFACE"sv)
        {
            const auto pointAt = [&](int code) {
                return Model::Point{static_cast<float>(entity.Number(code)),
                                    static_cast<float>(entity.Number(code + 10)),
                                    static_cast<float>(entity.Number(code + 20))};
            };
            constexpr size_t kMostFaces = 2'000'000;
            const std::array<Model::Point, 4> corners = {pointAt(10), pointAt(11), pointAt(12),
                                                         pointAt(entity.Text(13).empty() ? 12 : 13)};
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_model.triangles.size() >= kMostFaces);
            const Model::Color color = stroke.paint && *stroke.paint != Color{} ? *stroke.paint : Model::kPlastic;
            m_model.triangles.push_back({{corners[0], corners[1], corners[2]}, color});
            m_model.triangles.push_back({{corners[0], corners[2], corners[3]}, color});
        }
        else if (kind == "TEXT"sv || kind == "ATTRIB"sv || kind == "MTEXT"sv)
        {
            AddText(entity, stroke, block);
        }
        else if (kind == "INSERT"sv || kind == "DIMENSION"sv)
        {
            AddInsert(entity, stroke.paint, isMirrored, block);
        }
        else if (kind == "LEADER"sv)
        {
            for (const Group& group : entity.groups)
            {
                if (group.code == 10)
                {
                    places.push_back({ToNumber(group.value), 0});
                }
                else if (group.code == 20 && !places.empty())
                {
                    places.back().y = ToNumber(group.value);
                }
            }
            finish(false);
        }
    }

    // An old kind of line ends when something else begins.
    void Flush()
    {
        if (m_line)
        {
            Join(m_line->places, m_isLineClosed);
            for (Place& place : m_line->places)
            {
                place.x = m_isLineMirrored ? -place.x : place.x;
            }
            if (m_line->places.size() > 1)
            {
                m_lineBlock->strokes.push_back(std::move(*m_line));
            }
            m_line.reset();
        }
        m_vertices.clear();
    }

    void Join(std::vector<Place>& places, bool isClosed)
    {
        for (size_t i = 0; i < m_vertices.size(); ++i)
        {
            const bool isLast = i + 1 == m_vertices.size();
            if (isLast && !isClosed)
            {
                places.push_back(m_vertices[i].place);
                break;
            }
            AddBend(places, m_vertices[i].place, m_vertices[isLast ? 0 : i + 1].place, m_vertices[i].bend);
        }
        if (isClosed && !places.empty())
        {
            places.push_back(places.front());
        }
        m_vertices.clear();
    }

    // The lines around an area. Each may consist of several parts, which are written down one after the other.
    static void ReadArea(const Entity& entity, Stroke& stroke)
    {
        size_t index = 0;
        const auto& groups = entity.groups;
        const auto skipTo = [&](int code) {
            while (index < groups.size() && groups[index].code != code)
            {
                ++index;
            }
            return index < groups.size() ? ToNumber(groups[index++].value) : 0;
        };
        const auto next = [&](int code) {
            const bool isIt = index < groups.size() && groups[index].code == code;
            return isIt ? ToNumber(groups[index++].value) : 0;
        };
        const auto isNext = [&](int code) { return index < groups.size() && groups[index].code == code; };
        const auto placeAt = [&](int code) {
            const double x = next(code);
            return Place{x, next(code + 10)};
        };
        const double paths = skipTo(91);
        for (double path = 0; path < paths && index < groups.size(); ++path)
        {
            constexpr int kLine = 2;
            const int flags = static_cast<int>(std::clamp(skipTo(92), 0.0, 1e6));
            if ((flags & kLine) != 0)
            {
                std::vector<Place> corners;
                std::vector<double> bends;
                const double count = skipTo(93);
                for (double i = 0; i < count && isNext(10); ++i)
                {
                    corners.push_back(placeAt(10));
                    bends.push_back(next(42));
                }
                for (size_t i = 0; i < corners.size(); ++i)
                {
                    AddBend(stroke.places, corners[i], corners[(i + 1) % corners.size()], bends[i]);
                }
            }
            else
            {
                const double count = skipTo(93);
                for (double i = 0; i < count && index < groups.size(); ++i)
                {
                    ReadSide(static_cast<int>(std::clamp(skipTo(72), 0.0, 9.0)), next, placeAt, skipTo, isNext,
                             stroke.places);
                }
            }
            stroke.ends.push_back(stroke.places.size());
        }
    }

    template <typename Next, typename PlaceAt, typename SkipTo, typename IsNext>
    static void ReadSide(int kind, const Next& next, const PlaceAt& placeAt, const SkipTo& skipTo, const IsNext& isNext,
                         std::vector<Place>& places)
    {
        std::vector<Place> side;
        if (kind == 1)
        {
            side.push_back(placeAt(10));
            side.push_back(placeAt(11));
        }
        else if (kind == 2 || kind == 3)
        {
            const Place middle = placeAt(10);
            const Place axis = kind == 3 ? placeAt(11) : Place();
            const double radius = next(40);
            const double from = next(50);
            const double to = next(51);
            const bool isLeft = next(73) != 0;
            // To the right, the angles are counted to the right as well.
            const double begin = isLeft ? from : 360 - to;
            const double end = isLeft ? to : 360 - from;
            if (kind == 2)
            {
                AddArc(side, middle, radius, begin, end);
            }
            else
            {
                AddEllipse(side, middle, axis, radius, begin * kTurn / 360, end * kTurn / 360);
            }
            if (!isLeft)
            {
                std::ranges::reverse(side);
            }
        }
        else if (kind == 4)
        {
            const double degree = skipTo(94);
            const double knotCount = skipTo(95);
            const double pointCount = skipTo(96);
            std::vector<double> knots;
            std::vector<Place> points;
            std::vector<double> weights;
            for (double i = 0; i < knotCount && isNext(40); ++i)
            {
                knots.push_back(next(40));
            }
            for (double i = 0; i < pointCount && isNext(10); ++i)
            {
                points.push_back(placeAt(10));
                if (isNext(42))
                {
                    weights.push_back(next(42));
                }
            }
            AddSpline(side, static_cast<size_t>(std::clamp(degree, 0.0, 100.0)), std::move(knots), points, weights);
        }
        places.insert(places.end(), side.begin(), side.end());
    }

    // Nobody can read letters in a thumbnail, so a bar says where they are.
    void AddText(const Entity& entity, Stroke& stroke, Block& block)
    {
        const bool isLong = entity.kind == "MTEXT"sv;
        const double height = entity.Number(40);
        const double angle = entity.Number(50) * kTurn / 360;
        Place way = {std::cos(angle), std::sin(angle)};
        if (const Place other = entity.PlaceAt(11); isLong && std::hypot(other.x, other.y) > 0)
        {
            way = {other.x / std::hypot(other.x, other.y), other.y / std::hypot(other.x, other.y)};
        }
        std::vector<double> lengths = {0};
        const std::string_view text = entity.Text(1);
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (isLong && text[i] == '\\' && i + 1 < text.size())
            {
                // Most of what follows ends with a semicolon, and is about how the letters look.
                const char kind = text[++i];
                if (kind == 'P')
                {
                    lengths.push_back(0);
                }
                else if (std::string_view("ACcfFHhQTWp").find(kind) != std::string_view::npos)
                {
                    i = std::min(text.find(';', i), text.size());
                }
                continue;
            }
            lengths.back() += text[i] == '{' || text[i] == '}' ? 0 : 0.7 * height;
        }
        const double most = std::ranges::max(lengths);
        const int attach = std::clamp(entity.Integer(71, 1), 1, 9) - 1;
        const int across = isLong ? attach % 3 : std::clamp(entity.Integer(72), 0, 2);
        const int down = isLong ? attach / 3 : 0;
        const bool isAligned = !isLong && (entity.Integer(72) != 0 || entity.Integer(73) != 0);
        const Place begin = entity.PlaceAt(isAligned ? 11 : 10);
        const double all = height * 1.6 * static_cast<double>(lengths.size());
        for (size_t i = 0; i < lengths.size() && i < 200 && most > 0 && height > 0; ++i)
        {
            // From the first letter, up from the lower edge of the line
            const double left = -lengths[i] * across / 2;
            const double low = isLong ? all * down / 2 - height * (1.6 * static_cast<double>(i) + 1) : 0;
            const auto place = [&](double right, double up) {
                return Place{begin.x + way.x * right - way.y * up, begin.y + way.y * right + way.x * up};
            };
            Stroke bar{.places = {place(left, low + height / 2), place(left + lengths[i], low + height / 2)},
                       .paint = stroke.paint,
                       .width = 0.45 * height};
            if (lengths[i] > 0)
            {
                block.strokes.push_back(std::move(bar));
            }
        }
    }

    void AddInsert(const Entity& entity, const Paint& paint, bool isMirrored, Block& block)
    {
        const bool isDimension = entity.kind == "DIMENSION"sv;
        const std::string_view name = entity.Text(2);
        if (isDimension)
        {
            block.inserts.push_back({name, {}, paint});
            return;
        }
        const double angle = entity.Number(50) * kTurn / 360;
        const double wide = entity.Number(41, 1);
        const double high = entity.Number(42, 1);
        const double side = isMirrored ? -1 : 1;
        const int columns = std::clamp(entity.Integer(70, 1), 1, 1000);
        const int rows = std::clamp(entity.Integer(71, 1), 1, 1000);
        const Place begin = entity.PlaceAt(10);
        for (int i = 0; i < columns * rows; ++i)
        {
            const double right = entity.Number(44) * (i % columns);
            const double up = entity.Number(45) * (i / columns);
            Move move{
                {side * wide * std::cos(angle), wide * std::sin(angle)},
                {side * -high * std::sin(angle), high * std::cos(angle)},
                {side * (begin.x + std::cos(angle) * right - std::sin(angle) * up),
                 begin.y + std::sin(angle) * right + std::cos(angle) * up},
            };
            block.inserts.push_back({name, move, paint});
        }
    }

    // --- Putting it together ----------------------------------------------------------------------------------------

    void Draw(const Block& block, const Move& move, const Color& usual, int depth)
    {
        constexpr int kDeepest = 20;
        constexpr size_t kMostInserts = 300'000;
        constexpr size_t kMostPlaces = 10'000'000;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_inserts > kMostInserts);
        for (const Stroke& stroke : block.strokes)
        {
            m_places += stroke.places.size();
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_places > kMostPlaces);
            Drawing::Stroke& drawn = m_drawn.emplace_back();
            drawn.places.resize(stroke.places.size());
            std::ranges::transform(stroke.places, drawn.places.begin(), move);
            drawn.color = OnPaper(stroke.paint.value_or(usual));
            drawn.width = stroke.width * std::hypot(move.up.x, move.up.y);
            drawn.opacity = stroke.isPale ? 0.2 : 1;
            drawn.isArea = stroke.isArea;
            drawn.ends = stroke.ends;
        }
        for (const Insert& insert : block.inserts)
        {
            const auto found = m_blocks.find(insert.block);
            if (found != m_blocks.end() && depth < kDeepest)
            {
                const Place& base = found->second.base;
                const Move part = move.After(insert.move).After({{1, 0}, {0, 1}, {-base.x, -base.y}});
                Draw(found->second, part, insert.paint.value_or(usual), depth + 1);
            }
        }
    }

    struct Vertex
    {
        Place place;
        double bend = 0;
    };

    std::map<std::string_view, Layer> m_layers;
    std::map<std::string_view, Block> m_blocks;
    Block m_whole;
    Block m_paper; // how it is put on a sheet
    std::vector<Vertex> m_vertices;
    std::optional<Stroke> m_line; // whose points are still to come
    Block* m_lineBlock = nullptr;
    bool m_isLineClosed = false;
    bool m_isLineMirrored = false;
    bool m_isInBlock = false;
    std::vector<Drawing::Stroke> m_drawn;
    size_t m_inserts = 0;
    size_t m_places = 0;
    Model m_model;
};

// --- Without text --------------------------------------------------------------------------------------------------

constexpr std::string_view kBinary = "AutoCAD Binary DXF\r\n\x1a\0"sv;

// The same groups can be written with the numbers as a computer has them. They become the usual text.
std::string ToText(std::span<const uint8_t> data)
{
    enum class Kind : uint8_t
    {
        Text,
        Real,
        Byte,
        Short,
        Long,
        LongLong,
        Bytes,
    };
    const auto kindOf = [](int code) {
        struct Range
        {
            int first;
            int last;
            Kind kind;
        };
        constexpr Range kRanges[] = {
            {10, 59, Kind::Real},       {60, 79, Kind::Short},     {90, 99, Kind::Long},     {110, 149, Kind::Real},
            {160, 169, Kind::LongLong}, {170, 179, Kind::Short},   {210, 239, Kind::Real},   {270, 289, Kind::Short},
            {290, 299, Kind::Byte},     {310, 319, Kind::Bytes},   {370, 389, Kind::Short},  {400, 409, Kind::Short},
            {420, 429, Kind::Long},     {440, 459, Kind::Long},    {460, 469, Kind::Real},   {1004, 1004, Kind::Bytes},
            {1010, 1059, Kind::Real},   {1060, 1070, Kind::Short}, {1071, 1071, Kind::Long},
        };
        const auto found = std::ranges::find_if(
            kRanges, [&](const Range& range) { return code >= range.first && code <= range.last; });
        return found != std::end(kRanges) ? found->kind : Kind::Text;
    };
    std::string text;
    size_t place = kBinary.size();
    // In old versions, the number of a group has only one byte.
    const bool isOld = place + 1 < data.size() && data[place + 1] != 0;
    const auto has = [&](size_t length) { return length <= data.size() - place; };
    const auto take = [&]<typename Number>(Number) {
        Number number{};
        memcpy(&number, &data[place], sizeof(number));
        place += sizeof(number);
        return number;
    };
    while (has(isOld ? 1 : 2))
    {
        int code = isOld ? data[place] : 0;
        place += isOld ? 1 : 0;
        if (!isOld || code == 255)
        {
            if (!has(2))
            {
                break;
            }
            code = take(int16_t{});
        }
        const Kind kind = kindOf(code);
        constexpr std::array<size_t, 7> kLengths = {0, 8, 1, 2, 4, 8, 1};
        if (!has(kLengths[static_cast<size_t>(kind)]))
        {
            break;
        }
        std::string value;
        switch (kind)
        {
        case Kind::Text:
        {
            const auto rest = data.subspan(place);
            const auto end = std::ranges::find(rest, uint8_t{0});
            value.assign(rest.begin(), end);
            place += std::min(value.size() + 1, rest.size());
            break;
        }
        case Kind::Real:
            value = std::format("{}", take(double{}));
            break;
        case Kind::Byte:
            value = std::to_string(take(uint8_t{}));
            break;
        case Kind::Short:
            value = std::to_string(take(int16_t{}));
            break;
        case Kind::Long:
            value = std::to_string(take(int32_t{}));
            break;
        case Kind::LongLong:
            value = std::to_string(take(int64_t{}));
            break;
        case Kind::Bytes:
            place += std::min<size_t>(size_t{1} + data[place], data.size() - place); // pictures and the like
            break;
        }
        text += std::to_string(code) + "\n" + value + "\n";
    }
    return text;
}

} // namespace

bool IsDxf(std::span<const uint8_t> beginning) noexcept
{
    std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    if (text.starts_with(kBinary))
    {
        return true;
    }
    constexpr int kRemark = 999;
    Group group = TakeGroup(text);
    for (int i = 0; i < 100 && group.code == kRemark; ++i)
    {
        group = TakeGroup(text);
    }
    return group.code == 0 && group.value == "SECTION"sv;
}

std::unique_ptr<PictureReader> OpenDxf(std::span<const uint8_t> data)
{
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    const std::string converted = text.starts_with(kBinary) ? ToText(data) : std::string();
    DxfFile file(converted.empty() ? text : std::string_view(converted));
    std::vector<Drawing::Stroke> strokes = file.Draw();
    Model model = file.TakeModel();
    if (strokes.empty() || model.triangles.size() > strokes.size())
    {
        return std::make_unique<ModelReader>(std::move(model));
    }
    return std::make_unique<DrawingReader>(Drawing{.strokes = std::move(strokes)});
}

} // namespace lc
