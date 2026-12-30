#include "pch.h"

#include "image/step_file.h"
#include "image/step_geometry.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <unordered_map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using namespace step;

constexpr size_t kMostTriangles = 4'000'000;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

// --- The text ------------------------------------------------------------------------------------------------------

std::string_view Trim(std::string_view text) noexcept
{
    constexpr std::string_view kSpace = " \t\r\n";
    const size_t begin = std::min(text.find_first_not_of(kSpace), text.size());
    text.remove_prefix(begin);
    return text.substr(0, text.find_last_not_of(kSpace) + 1);
}

// Where the text ends that begins with a quote or a bracket at this place, or the text itself.
size_t EndOf(std::string_view text, size_t place) noexcept
{
    int depth = 0;
    for (; place < text.size(); ++place)
    {
        const char character = text[place];
        if (character == '\'')
        {
            place = std::min(text.find('\'', place + 1), text.size());
        }
        depth += character == '(' ? 1 : character == ')' ? -1 : 0;
        if (depth <= 0)
        {
            return std::min(place + 1, text.size());
        }
    }
    return text.size();
}

// What is between commas
std::vector<std::string_view> Split(std::string_view text)
{
    std::vector<std::string_view> values;
    size_t begin = 0;
    for (size_t place = 0; place <= text.size();)
    {
        if (place == text.size() || text[place] == ',')
        {
            constexpr size_t kMostValues = 5'000'000;
            Require(values.size() < kMostValues);
            values.push_back(Trim(text.substr(begin, place - begin)));
            begin = ++place;
            continue;
        }
        place = text[place] == '(' || text[place] == '\'' ? EndOf(text, place) : place + 1;
    }
    return values;
}

// The text in the first pair of brackets
std::string_view Inside(std::string_view text) noexcept
{
    const size_t begin = text.find('(');
    return begin == text.npos ? std::string_view() : text.substr(begin + 1, EndOf(text, begin) - begin - 2);
}

double ToNumber(std::string_view text) noexcept
{
    double number = 0;
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    std::from_chars(text.data(), text.data() + text.size(), number);
    return std::isfinite(number) ? number : 0;
}

// The number of another thing. 0 if it is something else.
uint32_t ToId(std::string_view text) noexcept
{
    uint32_t id = 0;
    if (text.starts_with('#'))
    {
        std::from_chars(text.data() + 1, text.data() + text.size(), id);
    }
    return id;
}

bool IsTrue(std::string_view text) noexcept
{
    return text == ".T."sv || text == ".TRUE."sv;
}

std::string_view NameOf(std::string_view text) noexcept
{
    return Trim(text.substr(0, text.find('(')));
}

// The values of something with this name. Some things have several names at the same time, each with values of its own.
std::vector<std::string_view> ValuesOf(std::string_view text, std::string_view name)
{
    if (!text.starts_with('('))
    {
        return NameOf(text) == name ? Split(Inside(text)) : std::vector<std::string_view>();
    }
    std::string_view rest = Inside(text);
    while (!rest.empty())
    {
        const size_t bracket = rest.find('(');
        if (bracket == rest.npos)
        {
            break;
        }
        const size_t end = EndOf(rest, bracket);
        if (NameOf(rest) == name)
        {
            return Split(Inside(rest));
        }
        rest.remove_prefix(end);
    }
    return {};
}

// --- The file ------------------------------------------------------------------------------------------------------

class StepFile
{
public:
    explicit StepFile(std::string_view text)
    {
        // Every statement ends with a semicolon, unless that is in a text.
        for (size_t begin = 0; begin < text.size();)
        {
            size_t end = begin;
            while (end < text.size() && text[end] != ';')
            {
                if (text[end] == '\'')
                {
                    end = std::min(text.find('\'', end + 1), text.size() - 1);
                }
                else if (text[end] == '/' && end + 1 < text.size() && text[end + 1] == '*')
                {
                    end = std::min(text.find("*/", end + 2), text.size() - 1);
                }
                ++end;
            }
            const std::string_view statement = Trim(text.substr(begin, end - begin));
            const size_t sign = statement.find('=');
            if (statement.starts_with('#') && sign != statement.npos)
            {
                m_things.push_back({ToId(statement), Trim(statement.substr(sign + 1))});
            }
            begin = end + 1;
        }
        std::ranges::stable_sort(m_things, {}, &Thing::id);
    }

    Model Read()
    {
        ReadUnits();
        ReadColors();
        ReadAssembly();
        std::set<uint32_t> parts;
        for (const auto& [parent, children] : m_children)
        {
            std::ranges::for_each(children, [&](const Child& child) { parts.insert(child.shape); });
        }
        // What is no part of something else stands for itself.
        for (const uint32_t shape : m_shapes)
        {
            const auto& same = m_same[shape];
            const bool isPart =
                parts.contains(shape) || std::ranges::any_of(same, [&](uint32_t each) { return parts.contains(each); });
            if (!isPart && !m_drawn.contains(shape))
            {
                AddShape(shape, {}, 0);
            }
        }
        if (m_model.triangles.empty())
        {
            // Nobody has said what belongs together, so everything does.
            for (const Thing& thing : m_things)
            {
                const std::string_view name = NameOf(thing.text);
                if (name == "CLOSED_SHELL"sv || name == "OPEN_SHELL"sv)
                {
                    AddPiece(PieceOf(thing.id), {});
                }
            }
        }
        m_model.materials.push_back({.threshold = 1});
        return std::move(m_model);
    }

private:
    struct Thing
    {
        uint32_t id = 0;
        std::string_view text;
    };
    // The triangles of a body, before it is put to its place
    struct Piece
    {
        std::vector<Model::Triangle> triangles;
        std::vector<std::array<Model::Point, 3>> normals;
    };
    struct Child
    {
        uint32_t shape = 0;
        Frame frame;
    };
    struct Spot
    {
        Model::Point place{};
        Model::Point normal{};
    };
    struct Corner
    {
        double u = 0;
        double v = 0;
    };
    struct Loop
    {
        std::vector<Corner> corners;
        bool isForward = true;
        std::array<int, 2> turns{}; // how often it goes around the surface
    };

    // A file that somebody has made for that could keep us busy for hours. The largest of real ones need a tenth of it.
    void Work(uint64_t steps)
    {
        constexpr uint64_t kMostWork = 4'000'000'000;
        m_work += std::min(steps, kMostWork);
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_work > kMostWork);
    }

    static Model::Point ToPoint(const Vector& vector) noexcept
    {
        return {static_cast<float>(vector.x), static_cast<float>(vector.y), static_cast<float>(vector.z)};
    }

    std::string_view Find(uint32_t id) const noexcept
    {
        const auto found = std::ranges::lower_bound(m_things, id, {}, &Thing::id);
        return found != m_things.end() && found->id == id ? found->text : std::string_view();
    }

    std::vector<std::string_view> ValuesOf(uint32_t id, std::string_view name) const
    {
        return lc::ValuesOf(Find(id), name);
    }

    // --- Places -----------------------------------------------------------------------------------------------------

    Vector ReadNumbers(std::string_view list) const
    {
        const auto numbers = Split(Inside(list));
        return {
            numbers.empty() ? 0 : ToNumber(numbers[0]),
            numbers.size() > 1 ? ToNumber(numbers[1]) : 0,
            numbers.size() > 2 ? ToNumber(numbers[2]) : 0,
        };
    }

    // A point or a direction
    Vector ReadVector(uint32_t id) const
    {
        const auto values = Split(Inside(Find(id)));
        return values.size() > 1 ? ReadNumbers(values[1]) : Vector();
    }

    Frame ReadFrame(uint32_t id) const
    {
        const auto values = Split(Inside(Find(id)));
        Frame frame;
        if (values.size() < 2)
        {
            return frame;
        }
        frame.origin = ReadVector(ToId(values[1]));
        const uint32_t axis = values.size() > 2 ? ToId(values[2]) : 0;
        const uint32_t reference = values.size() > 3 ? ToId(values[3]) : 0;
        frame.z = axis ? Normalize(ReadVector(axis)) : frame.z;
        Vector across = reference ? ReadVector(reference) : Vector{1, 0, 0};
        across = across - frame.z * Dot(across, frame.z);
        if (Length(across) < 1e-9)
        {
            across = std::abs(frame.z.x) < 0.9 ? Vector{1, 0, 0} : Vector{0, 1, 0};
            across = across - frame.z * Dot(across, frame.z);
        }
        frame.x = Normalize(across);
        frame.y = Cross(frame.z, frame.x);
        return frame;
    }

    Vector ReadVertex(uint32_t id) const
    {
        const auto values = Split(Inside(Find(id)));
        return values.size() > 1 ? ReadVector(ToId(values[1])) : Vector();
    }

    // --- Curves and surfaces ----------------------------------------------------------------------------------------

    static Knots ReadKnots(size_t degree, std::string_view counts, std::string_view values)
    {
        Knots knots{.degree = degree};
        const auto count = Split(Inside(counts));
        const auto value = Split(Inside(values));
        constexpr size_t kMostKnots = 100'000;
        for (size_t i = 0; i < std::min(count.size(), value.size()) && knots.values.size() < kMostKnots; ++i)
        {
            const double times = std::clamp(ToNumber(count[i]), 0.0, 100.0);
            knots.values.insert(knots.values.end(), static_cast<size_t>(times), ToNumber(value[i]));
        }
        return knots;
    }

    static bool IsUsable(const Knots& knots, size_t count) noexcept
    {
        return knots.degree > 0 && knots.degree <= Knots::kMostDegree && count > knots.degree &&
               knots.values.size() == count + knots.degree + 1 && std::ranges::is_sorted(knots.values) &&
               knots.End() > knots.Begin();
    }

    Curve ReadCurve(uint32_t id, int depth = 0) const
    {
        Curve curve;
        const std::string_view text = Find(id);
        const std::string_view name = NameOf(text);
        const auto values = Split(Inside(text));
        if (text.starts_with('('))
        {
            ReadSpline(text, curve);
            return curve;
        }
        if (depth > 8 || values.size() < 2)
        {
            return curve;
        }
        if (name == "LINE"sv && values.size() > 2)
        {
            curve.kind = Curve::Kind::Line;
            curve.frame.origin = ReadVector(ToId(values[1]));
            const auto vector = ValuesOf(ToId(values[2]), "VECTOR");
            curve.frame.x = vector.size() > 2 ? ReadVector(ToId(vector[1])) * ToNumber(vector[2]) : Vector();
        }
        else if (name == "CIRCLE"sv || name == "ELLIPSE"sv || name == "HYPERBOLA"sv || name == "PARABOLA"sv)
        {
            curve.kind = name == "HYPERBOLA"sv  ? Curve::Kind::Hyperbola
                         : name == "PARABOLA"sv ? Curve::Kind::Parabola
                                                : Curve::Kind::Ellipse;
            curve.frame = ReadFrame(ToId(values[1]));
            curve.width = values.size() > 2 ? std::abs(ToNumber(values[2])) : 0;
            curve.height = values.size() > 3 ? std::abs(ToNumber(values[3])) : curve.width;
            curve.kind = curve.width > 0 && curve.height > 0 ? curve.kind : Curve::Kind::Unknown;
        }
        else if (name == "POLYLINE"sv)
        {
            for (const std::string_view point : Split(Inside(values[1])))
            {
                curve.points.push_back(ReadVector(ToId(point)));
            }
            curve.kind = curve.points.size() > 1 ? Curve::Kind::Points : Curve::Kind::Unknown;
        }
        else if (name == "TRIMMED_CURVE"sv || name.ends_with("SURFACE_CURVE"sv) || name == "SEAM_CURVE"sv ||
                 name == "INTERSECTION_CURVE"sv)
        {
            return ReadCurve(ToId(values[1]), depth + 1);
        }
        else
        {
            ReadSpline(text, curve);
        }
        return curve;
    }

    // If something has several names, each of them has its own values, and only one name says how it is called.
    static std::array<std::vector<std::string_view>, 3> SplineValues(std::string_view text, std::string_view kind,
                                                                     size_t count)
    {
        const std::string whole = "B_SPLINE_" + std::string(kind);
        auto knots = lc::ValuesOf(text, whole + "_WITH_KNOTS");
        if (text.starts_with('('))
        {
            return {lc::ValuesOf(text, whole), std::move(knots), lc::ValuesOf(text, "RATIONAL_" + whole)};
        }
        if (knots.size() <= count + 1)
        {
            return {};
        }
        const auto middle = knots.begin() + static_cast<ptrdiff_t>(count) + 1;
        return {std::vector(knots.begin() + 1, middle), std::vector(middle, knots.end()), {}};
    }

    void ReadSpline(std::string_view text, Curve& curve) const
    {
        const auto [base, knots, weights] = SplineValues(text, "CURVE", 5);
        if (base.size() < 2 || knots.size() < 2)
        {
            return;
        }
        const auto weight = weights.empty() ? std::vector<std::string_view>() : Split(Inside(weights[0]));
        for (const std::string_view point : Split(Inside(base[1])))
        {
            const size_t index = curve.controls.size();
            const double share = index < weight.size() ? ToNumber(weight[index]) : 1;
            curve.controls.push_back({ReadVector(ToId(point)) * share, share});
        }
        curve.knots = ReadKnots(static_cast<size_t>(std::clamp(ToNumber(base[0]), 0.0, 100.0)), knots[0], knots[1]);
        curve.kind = IsUsable(curve.knots, curve.controls.size()) ? Curve::Kind::Spline : Curve::Kind::Unknown;
    }

    void ReadSpline(std::string_view text, Surface& surface)
    {
        const auto [base, knots, weights] = SplineValues(text, "SURFACE", 7);
        if (base.size() < 3 || knots.size() < 4)
        {
            return;
        }
        const auto rows = Split(Inside(base[2]));
        const auto weightRows = weights.empty() ? std::vector<std::string_view>() : Split(Inside(weights[0]));
        size_t count = 0;
        for (size_t row = 0; row < rows.size(); ++row)
        {
            const auto points = Split(Inside(rows[row]));
            const auto weight =
                row < weightRows.size() ? Split(Inside(weightRows[row])) : std::vector<std::string_view>();
            count = row == 0 ? points.size() : count;
            if (points.size() != count)
            {
                return;
            }
            for (size_t i = 0; i < points.size(); ++i)
            {
                const double share = i < weight.size() ? ToNumber(weight[i]) : 1;
                surface.controls.push_back({ReadVector(ToId(points[i])) * share, share});
            }
        }
        const auto degree = [&](size_t index) {
            return static_cast<size_t>(std::clamp(ToNumber(base[index]), 0.0, 100.0));
        };
        surface.right = ReadKnots(degree(0), knots[0], knots[2]);
        surface.up = ReadKnots(degree(1), knots[1], knots[3]);
        if (!IsUsable(surface.right, rows.size()) || !IsUsable(surface.up, count))
        {
            return;
        }
        constexpr size_t kGrid = 60 * 60;
        Work(surface.controls.size() + kGrid * (surface.right.degree + 1) * (surface.up.degree + 1));
        surface.kind = Surface::Kind::Spline;
        const auto sizeOf = [](const Knots& each, size_t points) {
            return std::clamp<size_t>(each.degree > 1 ? 2 * points + 1 : points, 4, 60);
        };
        surface.columns = sizeOf(surface.right, rows.size());
        surface.rows = sizeOf(surface.up, count);
        const auto placeOf = [](const Knots& each, size_t index, size_t points) {
            return each.Begin() +
                   (each.End() - each.Begin()) * static_cast<double>(index) / static_cast<double>(points - 1);
        };
        for (size_t i = 0; i < surface.columns; ++i)
        {
            for (size_t j = 0; j < surface.rows; ++j)
            {
                surface.grid.push_back(
                    surface.At(placeOf(surface.right, i, surface.columns), placeOf(surface.up, j, surface.rows)));
            }
        }
        // It may come back to where it began.
        double most = 0;
        double across = 0;
        double along = 0;
        for (size_t j = 0; j < surface.rows; ++j)
        {
            across = std::max(across, Length(surface.grid[j] - surface.grid[(surface.columns - 1) * surface.rows + j]));
        }
        for (size_t i = 0; i < surface.columns; ++i)
        {
            along = std::max(along, Length(surface.grid[i * surface.rows] - surface.grid[(i + 1) * surface.rows - 1]));
        }
        for (const Vector& each : surface.grid)
        {
            most = std::max(most, Length(each - surface.grid[0]));
        }
        surface.period[0] = across < 1e-5 * most ? surface.right.End() - surface.right.Begin() : 0;
        surface.period[1] = along < 1e-5 * most ? surface.up.End() - surface.up.Begin() : 0;
    }

    Surface ReadSurface(uint32_t id)
    {
        Surface surface;
        const std::string_view text = Find(id);
        const std::string_view name = NameOf(text);
        const auto values = Split(Inside(text));
        const auto number = [&](size_t index) { return values.size() > index ? ToNumber(values[index]) : 0; };
        const auto setRound = [&](Surface::Kind kind, double radius, double other) {
            surface.kind = kind;
            surface.frame = ReadFrame(ToId(values[1]));
            surface.radius = radius;
            surface.other = other;
            surface.period = {kTurn, kind == Surface::Kind::Torus ? kTurn : 0};
        };
        if (text.starts_with('('))
        {
            ReadSpline(text, surface);
            return surface;
        }
        if (values.size() < 2)
        {
            return surface;
        }
        if (name == "PLANE"sv)
        {
            surface.kind = Surface::Kind::Plane;
            surface.frame = ReadFrame(ToId(values[1]));
        }
        else if (name == "CYLINDRICAL_SURFACE"sv)
        {
            setRound(Surface::Kind::Cylinder, number(2), 0);
        }
        else if (name == "CONICAL_SURFACE"sv)
        {
            setRound(Surface::Kind::Cone, number(2), std::tan(number(3) * (m_hasDegrees ? kTurn / 360 : 1)));
        }
        else if (name == "SPHERICAL_SURFACE"sv)
        {
            setRound(Surface::Kind::Sphere, number(2), 0);
        }
        else if (name == "TOROIDAL_SURFACE"sv || name == "DEGENERATE_TOROIDAL_SURFACE"sv)
        {
            setRound(Surface::Kind::Torus, number(2), number(3));
        }
        else if ((name == "SURFACE_OF_LINEAR_EXTRUSION"sv || name == "SURFACE_OF_REVOLUTION"sv) && values.size() > 2)
        {
            surface.curve = ReadCurve(ToId(values[1]));
            if (surface.curve.kind == Curve::Kind::Unknown)
            {
                return surface;
            }
            const double period = surface.curve.IsClosed() ? surface.curve.End() - surface.curve.Begin() : 0;
            if (name == "SURFACE_OF_REVOLUTION"sv)
            {
                surface.kind = Surface::Kind::Revolution;
                surface.frame = ReadFrame(ToId(values[2]));
                surface.period = {kTurn, period};
            }
            else
            {
                const auto vector = ValuesOf(ToId(values[2]), "VECTOR");
                surface.kind = Surface::Kind::Extrusion;
                surface.frame.z = vector.size() > 1 ? Normalize(ReadVector(ToId(vector[1]))) : surface.frame.z;
                surface.period[0] = period;
            }
            const size_t steps = surface.curve.Steps();
            for (size_t i = 0; i <= steps; ++i)
            {
                const double share = static_cast<double>(i) / static_cast<double>(steps);
                surface.samples.push_back(
                    surface.curve.At(surface.curve.Begin() + (surface.curve.End() - surface.curve.Begin()) * share));
                const Vector local = surface.frame.ToLocal(surface.samples.back());
                surface.radius = std::max(surface.radius, std::hypot(local.x, local.y));
            }
        }
        else
        {
            ReadSpline(text, surface);
        }
        return surface;
    }

    // --- Faces ------------------------------------------------------------------------------------------------------

    // How far to turn for the next corner, so that a small circle does not get as many as a large one.
    double StepOf(double radius) const noexcept
    {
        const double fine = m_size / 2000;
        return std::clamp(std::sqrt(8 * fine / std::max(radius, 1e-12)), 0.09, 0.8);
    }

    // How many parts of something with this length can be told apart
    size_t PartsOf(double length) const noexcept
    {
        constexpr double kFinest = 500; // for the largest pictures
        return static_cast<size_t>(std::clamp(kFinest * length / m_size, 6.0, 300.0));
    }

    static double LengthOf(const Curve& curve) noexcept
    {
        double length = 0;
        for (size_t i = 1; i < curve.controls.size(); ++i)
        {
            const Weighted& from = curve.controls[i - 1];
            const Weighted& to = curve.controls[i];
            const bool isUsual = from.weight > 0 && to.weight > 0;
            length += isUsual ? Length(to.place * (1 / to.weight) - from.place * (1 / from.weight)) : 0;
        }
        for (size_t i = 1; i < curve.points.size(); ++i)
        {
            length += Length(curve.points[i] - curve.points[i - 1]);
        }
        return length;
    }

    const std::vector<Vector>& PointsOf(uint32_t edge)
    {
        const auto [known, isNew] = m_edges.try_emplace(edge);
        std::vector<Vector>& points = known->second;
        const auto values = isNew ? ValuesOf(edge, "EDGE_CURVE") : std::vector<std::string_view>();
        if (values.size() < 5)
        {
            return points;
        }
        const Vector from = ReadVertex(ToId(values[1]));
        const Vector to = ReadVertex(ToId(values[2]));
        const bool isForward = IsTrue(values[4]);
        const Curve curve = ReadCurve(ToId(values[3]));
        points.push_back(from);
        const auto add = [&](double begin, double end, size_t steps) {
            for (size_t i = 1; i < steps; ++i)
            {
                points.push_back(curve.At(begin + (end - begin) * static_cast<double>(i) / static_cast<double>(steps)));
            }
        };
        const Vector first = curve.frame.ToLocal(from);
        const Vector last = curve.frame.ToLocal(to);
        const bool isClosed = Length(from - to) < 1e-7 * std::max(m_size, 1e-9);
        if (curve.kind == Curve::Kind::Ellipse)
        {
            const double begin = std::atan2(first.y / curve.height, first.x / curve.width);
            double way = std::atan2(last.y / curve.height, last.x / curve.width) - begin;
            way -= std::floor(way / kTurn) * kTurn;
            way = isClosed || way < 1e-9 ? kTurn : way;
            way = isForward ? way : isClosed ? -kTurn : way - kTurn;
            const double step = StepOf(std::max(curve.width, curve.height));
            add(begin, begin + way, static_cast<size_t>(std::ceil(std::abs(way) / step)));
        }
        else if (curve.kind == Curve::Kind::Hyperbola)
        {
            add(std::asinh(first.y / curve.height), std::asinh(last.y / curve.height), 12);
        }
        else if (curve.kind == Curve::Kind::Parabola)
        {
            add(first.y / (2 * curve.width), last.y / (2 * curve.width), 12);
        }
        else if (curve.kind == Curve::Kind::Spline || curve.kind == Curve::Kind::Points)
        {
            // An edge may only be a part of it.
            const size_t steps = std::min(curve.Steps(), PartsOf(LengthOf(curve)));
            const double width = (curve.End() - curve.Begin()) / static_cast<double>(steps);
            const auto closestTo = [&](const Vector& point, bool isLast) {
                size_t best = isLast ? steps : 0;
                double least = Length(curve.At(isLast ? curve.End() : curve.Begin()) - point);
                for (size_t i = 0; i <= steps; ++i)
                {
                    const double each = Length(curve.At(curve.Begin() + width * static_cast<double>(i)) - point);
                    best = each < least * 0.999 ? i : best;
                    least = std::min(each, least);
                }
                return best;
            };
            const auto all = static_cast<ptrdiff_t>(steps);
            const auto begin = static_cast<ptrdiff_t>(closestTo(from, !isForward));
            auto count = static_cast<ptrdiff_t>(closestTo(to, isForward)) - begin;
            // It may go on over the place where a closed curve begins.
            const bool isOver = curve.IsClosed() && (isForward ? count <= 0 : count >= 0);
            count += !isOver ? 0 : isForward ? all : -all;
            for (ptrdiff_t i = 1; i < std::abs(count); ++i)
            {
                const ptrdiff_t index = begin + (count < 0 ? -i : i);
                const ptrdiff_t inside = isOver ? (index + all) % all : index;
                points.push_back(curve.At(curve.Begin() + width * static_cast<double>(inside)));
            }
        }
        points.push_back(to);
        return points;
    }

    // The corners of a loop, each only once
    std::vector<Vector> CornersOf(uint32_t id)
    {
        std::vector<Vector> corners;
        for (const std::string_view point : PolyLoopOf(id))
        {
            corners.push_back(ReadVector(ToId(point)));
        }
        const auto loop = ValuesOf(id, "EDGE_LOOP");
        for (const std::string_view each : loop.size() > 1 ? Split(Inside(loop[1])) : loop)
        {
            const auto values = ValuesOf(ToId(each), "ORIENTED_EDGE");
            if (values.size() < 5)
            {
                continue;
            }
            const std::vector<Vector>& points = PointsOf(ToId(values[3]));
            const auto add = [&](auto begin, auto end) {
                corners.insert(corners.end(), begin, points.empty() ? end : end - 1);
            };
            IsTrue(values[4]) ? add(points.begin(), points.end()) : add(points.rbegin(), points.rend());
        }
        return corners;
    }

    std::vector<std::string_view> PolyLoopOf(uint32_t id) const
    {
        const auto values = ValuesOf(id, "POLY_LOOP");
        return values.size() > 1 ? Split(Inside(values[1])) : std::vector<std::string_view>();
    }

    Loop FindLoop(const Surface& surface, const std::vector<Vector>& corners, bool isForward)
    {
        Work(uint64_t{corners.size()} * (100 + surface.grid.size() + surface.samples.size()));
        Loop loop{.isForward = isForward};
        std::vector<Surface::Spot> spots;
        std::ranges::transform(corners, std::back_inserter(spots),
                               [&](const Vector& corner) { return surface.Find(corner); });
        const auto closest = [](double place, double before, double period) {
            return period > 0 ? place + std::round((before - place) / period) * period : place;
        };
        const auto known = std::ranges::find(spots, false, &Surface::Spot::isPole);
        if (known == spots.end())
        {
            return loop;
        }
        std::ranges::rotate(spots, known); // Begin with one that is known.
        Corner last = {spots[0].u, spots[0].v};
        spots.push_back(spots[0]);
        for (size_t i = 0; i < spots.size(); ++i)
        {
            const double v = closest(spots[i].v, last.v, surface.period[1]);
            if (spots[i].isPole)
            {
                // All directions meet here, so it goes along the edge to where it leaves again.
                const auto next = std::find_if(spots.begin() + static_cast<ptrdiff_t>(i), spots.end(),
                                               [](const Surface::Spot& spot) { return !spot.isPole; });
                loop.corners.push_back({last.u, v});
                last = {next != spots.end() ? closest(next->u, last.u, surface.period[0]) : last.u, v};
            }
            else
            {
                last = {closest(spots[i].u, last.u, surface.period[0]), v};
            }
            loop.corners.push_back(last);
        }
        const auto turnsOf = [](double way, double period) {
            return period > 0 ? static_cast<int>(std::lround(way / period)) : 0;
        };
        loop.turns = {turnsOf(last.u - loop.corners[0].u, surface.period[0]),
                      turnsOf(last.v - loop.corners[0].v, surface.period[1])};
        return loop;
    }

    void AddFace(uint32_t id, const Model::Color& usual, Piece& piece)
    {
        Work(1000);
        const std::string_view text = Find(id);
        const auto values = Split(Inside(text));
        if (values.size() < 4 || !NameOf(text).ends_with("FACE"sv) && !NameOf(text).ends_with("FACE_SURFACE"sv))
        {
            return;
        }
        const auto own = m_colors.find(id);
        const Model::Color color = own != m_colors.end() ? own->second : usual;
        const bool isOutside = IsTrue(values[3]);
        const Surface surface = ReadSurface(ToId(values[2]));
        if (surface.kind == Surface::Kind::Unknown)
        {
            return;
        }
        std::vector<Loop> loops;
        Vector least = {INFINITY, INFINITY, INFINITY};
        Vector most = {-INFINITY, -INFINITY, -INFINITY};
        for (const std::string_view bound : Split(Inside(values[1])))
        {
            const auto parts = Split(Inside(Find(ToId(bound))));
            if (parts.size() < 3)
            {
                continue;
            }
            const std::vector<Vector> corners = CornersOf(ToId(parts[1]));
            Loop loop = FindLoop(surface, corners, IsTrue(parts[2]) == isOutside);
            if (loop.corners.size() < 3)
            {
                continue;
            }
            loops.push_back(std::move(loop));
            for (const Vector& corner : corners)
            {
                least = {std::min(least.x, corner.x), std::min(least.y, corner.y), std::min(least.z, corner.z)};
                most = {std::max(most.x, corner.x), std::max(most.y, corner.y), std::max(most.z, corner.z)};
            }
        }
        const double size = loops.empty() ? 2 * (surface.radius + surface.other) : Length(most - least);
        Fill(surface, loops, static_cast<double>(PartsOf(size)), color, piece);
    }

    // Goes over the face from one side to the other, in strips that begin and end at the corners. In each of them, the
    // edges say where the face begins and ends. More parts than these cannot be told apart.
    void Fill(const Surface& surface, std::vector<Loop>& loops, double finest, const Model::Color& color, Piece& piece)
    {
        // A pipe is closed in the other direction.
        const bool isSwapped = std::ranges::any_of(loops, [](const Loop& loop) { return loop.turns[1] != 0; }) &&
                               std::ranges::none_of(loops, [](const Loop& loop) { return loop.turns[0] != 0; });
        std::array<double, 2> period = surface.period;
        if (isSwapped)
        {
            std::ranges::swap(period[0], period[1]);
            for (Loop& loop : loops)
            {
                std::ranges::swap(loop.turns[0], loop.turns[1]);
                std::ranges::for_each(loop.corners, [](Corner& corner) { std::ranges::swap(corner.u, corner.v); });
            }
        }
        const auto spotAt = [&](double u, double v) {
            const Vector place = isSwapped ? surface.At(v, u) : surface.At(u, v);
            const Vector normal = isSwapped ? surface.NormalAt(v, u, place) : surface.NormalAt(u, v, place);
            return Spot{ToPoint(place), ToPoint(normal)};
        };

        struct Edge
        {
            Corner from;
            Corner to;
        };
        std::vector<Edge> edges;
        double begin = INFINITY;
        double end = -INFINITY;
        const bool isAround = std::ranges::any_of(loops, [](const Loop& loop) { return loop.turns[0] != 0; });
        double middle = 0;
        for (size_t i = 0; i < loops.size(); ++i)
        {
            const auto [least, most] = std::ranges::minmax(loops[i].corners, {}, &Corner::u);
            const auto [low, high] = std::ranges::minmax(loops[i].corners, {}, &Corner::v);
            middle = i == 0 ? (least.u + most.u) / 2 : middle;
            // All of them have to be on the same turn.
            const double moveU =
                period[0] > 0 && !isAround ? std::round((middle - (least.u + most.u) / 2) / period[0]) * period[0] : 0;
            const double firstV = loops[0].corners[0].v;
            const double moveV =
                period[1] > 0 ? std::round((firstV - (low.v + high.v) / 2) / period[1]) * period[1] : 0;
            for (Corner& corner : loops[i].corners)
            {
                corner = {corner.u + moveU, corner.v + (i > 0 ? moveV : 0)};
                begin = std::min(begin, corner.u);
                end = std::max(end, corner.u);
            }
        }
        const Range whole = RangeOf(surface, isSwapped);
        if (loops.empty())
        {
            // Nothing cuts it, so it has to end by itself.
            if (surface.kind != Surface::Kind::Sphere && surface.kind != Surface::Kind::Torus)
            {
                return;
            }
            begin = 0;
            end = kTurn;
            edges.push_back({{begin, whole.low}, {end, whole.low}});
            edges.push_back({{begin, whole.high}, {end, whole.high}});
        }
        else if (isAround)
        {
            end = begin + period[0];
        }
        int around = 0;
        bool isUpwards = true;
        for (const Loop& loop : loops)
        {
            around += loop.turns[0] != 0 ? 1 : 0;
            isUpwards = loop.turns[0] != 0 ? (loop.turns[0] > 0) == loop.isForward : isUpwards;
            for (int turn = isAround ? -2 : 0; turn <= (isAround ? 2 : 0); ++turn)
            {
                const double move = turn * period[0];
                for (size_t i = 1; i < loop.corners.size(); ++i)
                {
                    const Edge edge = {{loop.corners[i - 1].u + move, loop.corners[i - 1].v},
                                       {loop.corners[i].u + move, loop.corners[i].v}};
                    if (std::max(edge.from.u, edge.to.u) >= begin && std::min(edge.from.u, edge.to.u) <= end)
                    {
                        edges.push_back(edge);
                    }
                }
            }
        }
        // If only one edge goes around, the face ends where all directions meet.
        const auto isPole = [&](double v) {
            const Vector here = isSwapped ? surface.At(v, begin) : surface.At(begin, v);
            const Vector there =
                isSwapped ? surface.At(v, begin + 0.4 * period[0]) : surface.At(begin + 0.4 * period[0], v);
            return whole.low < whole.high && Length(there - here) < 1e-5 * m_size;
        };
        std::optional<double> pole;
        if (around % 2 != 0 && surface.kind == Surface::Kind::Cone)
        {
            pole = surface.other != 0 ? std::optional(whole.low) : std::nullopt;
        }
        else if (around % 2 != 0)
        {
            const double usual = isUpwards ? whole.high : whole.low;
            const double other = isUpwards ? whole.low : whole.high;
            pole = isPole(usual) ? std::optional(usual) : isPole(other) ? std::optional(other) : std::nullopt;
        }

        std::vector<double> stops = {begin, end};
        for (const Edge& edge : edges)
        {
            stops.push_back(std::clamp(edge.from.u, begin, end));
            stops.push_back(std::clamp(edge.to.u, begin, end));
        }
        const double step = isSwapped ? whole.stepV : whole.stepU;
        const double other = isSwapped ? whole.stepU : whole.stepV;
        const double count = step > 0 ? std::min(std::ceil((end - begin) / step), finest) : 0;
        for (double i = 1; i < count; ++i)
        {
            stops.push_back(begin + (end - begin) * i / count);
        }
        std::ranges::sort(stops);
        const double least = (end - begin) / std::max(4 * finest, 100.0);
        const auto tail = std::ranges::unique(stops, [&](double a, double b) { return b - a <= least; });
        stops.erase(tail.begin(), tail.end());
        stops.back() = end;

        Work(uint64_t{stops.size()} * edges.size());
        struct Crossing
        {
            double middle = 0;
            double left = 0;
            double right = 0;
        };
        std::vector<Crossing> crossings;
        std::array<std::vector<Spot>, 2> sides;
        for (size_t i = 1; i < stops.size(); ++i)
        {
            const double left = stops[i - 1];
            const double right = stops[i];
            const double here = (left + right) / 2;
            crossings.clear();
            for (const auto& [from, to] : edges)
            {
                if ((from.u <= here) != (to.u <= here))
                {
                    const double slope = (to.v - from.v) / (to.u - from.u);
                    const auto placeAt = [&](double u) {
                        const double inside = std::clamp(u, std::min(from.u, to.u), std::max(from.u, to.u));
                        return from.v + (inside - from.u) * slope;
                    };
                    crossings.push_back({placeAt(here), placeAt(left), placeAt(right)});
                }
            }
            if (pole)
            {
                crossings.push_back({*pole, *pole, *pole});
            }
            std::ranges::sort(crossings, {}, &Crossing::middle);
            for (size_t j = 1; j < crossings.size(); j += 2)
            {
                const Crossing& low = crossings[j - 1];
                const Crossing& high = crossings[j];
                const double height = high.middle - low.middle;
                const double parts = other > 0 ? std::clamp(std::ceil(height / other), 1.0, finest) : 1;
                for (const bool isRight : {false, true})
                {
                    std::vector<Spot>& side = sides[isRight ? 1 : 0];
                    const double from = isRight ? low.right : low.left;
                    const double to = isRight ? high.right : high.left;
                    side.clear();
                    for (double part = 0; part <= parts; ++part)
                    {
                        side.push_back(spotAt(isRight ? right : left, from + (to - from) * part / parts));
                    }
                }
                for (size_t part = 1; part < sides[0].size(); ++part)
                {
                    AddTriangle(sides[0][part - 1], sides[1][part - 1], sides[1][part], color, piece);
                    AddTriangle(sides[0][part - 1], sides[1][part], sides[0][part], color, piece);
                }
            }
        }
    }

    void AddTriangle(const Spot& a, const Spot& b, const Spot& c, const Model::Color& color, Piece& piece)
    {
        if (a.place != b.place && b.place != c.place && a.place != c.place)
        {
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_triangles > kMostTriangles);
            piece.triangles.push_back({{a.place, b.place, c.place}, color});
            piece.normals.push_back({a.normal, b.normal, c.normal});
        }
    }

    // Where a surface ends by itself, and how finely it has to be drawn. 0 if it is straight.
    struct Range
    {
        double low = 0;
        double high = 0;
        double stepU = 0;
        double stepV = 0;
    };

    Range RangeOf(const Surface& surface, bool isSwapped) const noexcept
    {
        const double turn = StepOf(surface.radius);
        const auto stepOf = [](const Knots& knots) {
            const auto points = static_cast<double>(knots.values.size() - knots.degree - 1);
            return (knots.End() - knots.Begin()) / (knots.degree == 1 ? points - 1 : 3 * points);
        };
        const Curve& curve = surface.curve;
        const double alongCurve = (curve.End() - curve.Begin()) / static_cast<double>(curve.Steps());
        switch (surface.kind)
        {
        case Surface::Kind::Cylinder:
            return {0, 0, turn, 0};
        case Surface::Kind::Cone:
            return {surface.other != 0 ? -surface.radius / surface.other : 0, 0, turn, 0};
        case Surface::Kind::Sphere:
            return {-kTurn / 4, kTurn / 4, turn, turn};
        case Surface::Kind::Torus:
            return {0, kTurn, turn, StepOf(surface.other)};
        case Surface::Kind::Extrusion:
            return {0, 0, curve.kind == Curve::Kind::Line ? 0 : alongCurve, 0};
        case Surface::Kind::Revolution:
            return {curve.Begin(), curve.End(), turn, curve.kind == Curve::Kind::Line ? 0 : alongCurve};
        case Surface::Kind::Spline:
        {
            const Knots& knots = isSwapped ? surface.right : surface.up;
            return {knots.Begin(), knots.End(), stepOf(surface.right), stepOf(surface.up)};
        }
        default:
            return {};
        }
    }

    // --- Bodies -----------------------------------------------------------------------------------------------------

    const Piece& PieceOf(uint32_t id)
    {
        const auto [known, isNew] = m_pieces.try_emplace(id);
        if (isNew)
        {
            AddFaces(id, Model::kPlastic, known->second, 0);
        }
        return known->second;
    }

    void AddFaces(uint32_t id, const Model::Color& usual, Piece& piece, int depth)
    {
        Work(1000);
        const std::string_view text = Find(id);
        const std::string_view name = NameOf(text);
        const auto values = Split(Inside(text));
        const auto own = m_colors.find(id);
        const Model::Color color = own != m_colors.end() ? own->second : usual;
        constexpr int kDeepest = 6;
        if (values.size() < 2 || depth > kDeepest)
        {
            return;
        }
        if (name.ends_with("_SHELL"sv) || name == "CONNECTED_FACE_SET"sv)
        {
            for (const std::string_view face : Split(Inside(values[1])))
            {
                AddFace(ToId(face), color, piece);
            }
            // The other side of a shell
            if (const uint32_t shell = ToId(values.size() > 2 ? values[2] : values[1]))
            {
                AddFaces(shell, color, piece, depth + 1);
            }
        }
        else if (name == "MANIFOLD_SOLID_BREP"sv || name == "BREP_WITH_VOIDS"sv || name == "FACETED_BREP"sv)
        {
            AddFaces(ToId(values[1]), color, piece, depth + 1);
        }
        else if (name == "SHELL_BASED_SURFACE_MODEL"sv || name == "FACE_BASED_SURFACE_MODEL"sv)
        {
            for (const std::string_view shell : Split(Inside(values[1])))
            {
                AddFaces(ToId(shell), color, piece, depth + 1);
            }
        }
    }

    void AddPiece(const Piece& piece, const Frame& frame)
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE),
                    m_model.triangles.size() + piece.triangles.size() > kMostTriangles);
        const auto move = [&](const Model::Point& point, bool isDirection) {
            const Vector local = {point[0], point[1], point[2]};
            return ToPoint(isDirection ? frame.Turn(local) : frame.ToWorld(local));
        };
        for (size_t i = 0; i < piece.triangles.size(); ++i)
        {
            Model::Triangle triangle = piece.triangles[i];
            Model::Cover cover;
            for (size_t corner = 0; corner < 3; ++corner)
            {
                triangle.corners[corner] = move(triangle.corners[corner], false);
                cover.normals[corner] = move(piece.normals[i][corner], true);
            }
            m_model.triangles.push_back(triangle);
            m_model.covers.push_back(cover);
        }
    }

    // --- Assemblies -------------------------------------------------------------------------------------------------

    static bool IsShape(std::string_view name) noexcept
    {
        return name.ends_with("SHAPE_REPRESENTATION"sv) && !name.starts_with("CONTEXT_DEPENDENT"sv);
    }

    // Which shape belongs to which, and where it is there. The file only says so through several other things.
    void ReadAssembly()
    {
        std::map<uint32_t, uint32_t> shapeOf; // of a part
        std::vector<std::array<uint32_t, 2>> links;
        for (const Thing& thing : m_things)
        {
            const std::string_view name = NameOf(thing.text);
            if (IsShape(name))
            {
                m_shapes.push_back(thing.id);
            }
            else if (name == "SHAPE_DEFINITION_REPRESENTATION"sv)
            {
                const auto values = Split(Inside(thing.text));
                const auto shape = values.size() > 1 ? ValuesOf(ToId(values[0]), "PRODUCT_DEFINITION_SHAPE")
                                                     : std::vector<std::string_view>();
                if (shape.size() > 2)
                {
                    shapeOf[ToId(shape[2])] = ToId(values[1]);
                }
            }
            else if (name == "SHAPE_REPRESENTATION_RELATIONSHIP"sv)
            {
                const auto values = Split(Inside(thing.text));
                if (values.size() > 3)
                {
                    links.push_back({ToId(values[2]), ToId(values[3])});
                }
            }
        }
        for (const auto& [one, other] : links)
        {
            m_same[one].push_back(other);
            m_same[other].push_back(one);
        }
        std::set<uint32_t> used;
        for (const Thing& thing : m_things)
        {
            if (NameOf(thing.text) != "CONTEXT_DEPENDENT_SHAPE_REPRESENTATION"sv)
            {
                continue;
            }
            const auto values = Split(Inside(thing.text));
            const auto place = values.size() > 1 ? ValuesOf(ToId(values[1]), "PRODUCT_DEFINITION_SHAPE")
                                                 : std::vector<std::string_view>();
            const auto usage = place.size() > 2 ? ValuesOf(ToId(place[2]), "NEXT_ASSEMBLY_USAGE_OCCURRENCE")
                                                : std::vector<std::string_view>();
            const uint32_t whole = usage.size() > 4 ? shapeOf[ToId(usage[3])] : 0;
            AddRelation(ToId(values[0]), whole);
            used.insert(ToId(values[0]));
        }
        for (const Thing& thing : m_things)
        {
            if (thing.text.starts_with('(') && !used.contains(thing.id))
            {
                AddRelation(thing.id, 0);
            }
        }
    }

    void AddRelation(uint32_t id, uint32_t whole)
    {
        const auto shapes = ValuesOf(id, "REPRESENTATION_RELATIONSHIP");
        const auto change = ValuesOf(id, "REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION");
        if (shapes.size() < 4 || change.empty())
        {
            return;
        }
        const auto places = ValuesOf(ToId(change[0]), "ITEM_DEFINED_TRANSFORMATION");
        if (places.size() < 4)
        {
            return;
        }
        uint32_t part = ToId(shapes[2]);
        uint32_t parent = ToId(shapes[3]);
        Frame from = ReadFrame(ToId(places[2]));
        Frame to = ReadFrame(ToId(places[3]));
        // Some programs write it the other way round.
        if (part == whole && parent != whole)
        {
            std::swap(part, parent);
            std::swap(from, to);
        }
        m_children[parent].push_back({part, to.After(from.Inverse())});
    }

    void AddShape(uint32_t shape, const Frame& frame, int depth)
    {
        constexpr int kDeepest = 30;
        constexpr size_t kMostShapes = 200'000;
        Require(depth < kDeepest && ++m_placed < kMostShapes);
        // Several shapes may describe the same thing.
        std::set<uint32_t> group = {shape};
        std::vector<uint32_t> waiting = {shape};
        while (!waiting.empty())
        {
            const uint32_t each = waiting.back();
            waiting.pop_back();
            for (const uint32_t other : m_same[each])
            {
                if (group.insert(other).second)
                {
                    waiting.push_back(other);
                }
            }
        }
        for (const uint32_t each : group)
        {
            m_drawn.insert(each);
            const auto values = Split(Inside(Find(each)));
            for (const std::string_view item : values.size() > 1 ? Split(Inside(values[1])) : values)
            {
                AddItem(ToId(item), frame, depth);
            }
            for (const Child& child : m_children[each])
            {
                AddShape(child.shape, frame.After(child.frame), depth + 1);
            }
        }
    }

    void AddItem(uint32_t id, const Frame& frame, int depth)
    {
        const std::string_view text = Find(id);
        const std::string_view name = NameOf(text);
        if (name == "MAPPED_ITEM"sv)
        {
            const auto values = Split(Inside(text));
            const auto source =
                values.size() > 2 ? ValuesOf(ToId(values[1]), "REPRESENTATION_MAP") : std::vector<std::string_view>();
            if (source.size() > 1)
            {
                const Frame from = ReadFrame(ToId(source[0]));
                const Frame to = ReadFrame(ToId(values[2]));
                AddShape(ToId(source[1]), frame.After(to.After(from.Inverse())), depth + 1);
            }
        }
        else if (name.ends_with("BREP"sv) || name.ends_with("SURFACE_MODEL"sv) || name == "BREP_WITH_VOIDS"sv)
        {
            AddPiece(PieceOf(id), frame);
        }
    }

    // --- Colours ----------------------------------------------------------------------------------------------------

    // A style leads to a colour over many other things, of which nobody needs to know what they are.
    std::optional<Model::Color> FindColor(uint32_t id, int depth)
    {
        Work(200);
        const std::string_view text = Find(id);
        const std::string_view name = NameOf(text);
        if (name == "COLOUR_RGB"sv)
        {
            const auto values = Split(Inside(text));
            const auto toByte = [&](size_t index) {
                const double share = values.size() > index ? std::clamp(ToNumber(values[index]), 0.0, 1.0) : 0;
                return static_cast<uint8_t>(share * 255 + 0.5);
            };
            return Model::Color{toByte(1), toByte(2), toByte(3)};
        }
        if (name.ends_with("PRE_DEFINED_COLOUR"sv))
        {
            constexpr std::pair<std::string_view, Model::Color> kNames[] = {
                {"'red'", {255, 0, 0}},      {"'green'", {0, 255, 0}},     {"'blue'", {0, 0, 255}},
                {"'yellow'", {255, 255, 0}}, {"'cyan'", {0, 255, 255}},    {"'magenta'", {255, 0, 255}},
                {"'black'", {0, 0, 0}},      {"'white'", {255, 255, 255}},
            };
            const auto found =
                std::ranges::find(kNames, Trim(Inside(text)), &std::pair<std::string_view, Model::Color>::first);
            return found != std::end(kNames) ? std::optional(found->second) : std::nullopt;
        }
        // Lines have colours as well.
        constexpr int kDeepest = 10;
        const bool isLine = name.starts_with("CURVE_STYLE"sv) || name.starts_with("POINT_STYLE"sv) ||
                            name.starts_with("SURFACE_STYLE_BOUNDARY"sv) ||
                            name.starts_with("SURFACE_STYLE_PARAMETER"sv);
        for (size_t place = text.find('#'); place != text.npos && depth < kDeepest && !isLine;
             place = text.find('#', place + 1))
        {
            if (const auto color = FindColor(ToId(text.substr(place)), depth + 1))
            {
                return color;
            }
        }
        return std::nullopt;
    }

    void ReadColors()
    {
        Vector least = {INFINITY, INFINITY, INFINITY};
        Vector most = {-INFINITY, -INFINITY, -INFINITY};
        for (const Thing& thing : m_things)
        {
            const std::string_view name = NameOf(thing.text);
            if (name.ends_with("STYLED_ITEM"sv))
            {
                const auto values = Split(Inside(thing.text));
                const auto styles = values.size() > 2 ? Split(Inside(values[1])) : std::vector<std::string_view>();
                for (const std::string_view style : styles)
                {
                    if (const auto color = FindColor(ToId(style), 0))
                    {
                        m_colors.insert_or_assign(ToId(values[2]), *color);
                        break;
                    }
                }
            }
            else if (name == "VERTEX_POINT"sv)
            {
                const Vector point = ReadVertex(thing.id);
                least = {std::min(least.x, point.x), std::min(least.y, point.y), std::min(least.z, point.z)};
                most = {std::max(most.x, point.x), std::max(most.y, point.y), std::max(most.z, point.z)};
            }
        }
        m_size = most.x > least.x ? Length(most - least) : 1;
    }

    // Angles are in radians, unless one of the lists of units names the other one.
    void ReadUnits()
    {
        std::vector<uint32_t> degrees;
        for (const Thing& thing : m_things)
        {
            if (thing.text.starts_with('(') && thing.text.find("PLANE_ANGLE_UNIT"sv) != thing.text.npos &&
                !ValuesOf(thing.id, "CONVERSION_BASED_UNIT").empty())
            {
                degrees.push_back(thing.id);
            }
        }
        for (const Thing& thing : m_things)
        {
            const auto lists = degrees.empty() || !thing.text.starts_with('(')
                                   ? std::vector<std::string_view>()
                                   : ValuesOf(thing.id, "GLOBAL_UNIT_ASSIGNED_CONTEXT");
            for (const std::string_view unit : lists.empty() ? lists : Split(Inside(lists[0])))
            {
                m_hasDegrees |= std::ranges::find(degrees, ToId(unit)) != degrees.end();
            }
        }
    }

    std::vector<Thing> m_things; // with increasing numbers
    double m_size = 1;           // of everything, roughly
    bool m_hasDegrees = false;
    std::unordered_map<uint32_t, Model::Color> m_colors;
    std::unordered_map<uint32_t, std::vector<Vector>> m_edges;
    std::map<uint32_t, Piece> m_pieces;
    std::vector<uint32_t> m_shapes;
    std::map<uint32_t, std::vector<uint32_t>> m_same; // shapes of the same thing
    std::map<uint32_t, std::vector<Child>> m_children;
    std::set<uint32_t> m_drawn;
    size_t m_placed = 0;
    size_t m_triangles = 0;
    uint64_t m_work = 0;
    Model m_model;
};

} // namespace

bool IsStep(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return text.substr(0, 1024).find("ISO-10303-21"sv) != text.npos;
}

Model ReadStep(std::span<const uint8_t> file)
{
    return StepFile({reinterpret_cast<const char*>(file.data()), file.size()}).Read();
}

} // namespace lc
