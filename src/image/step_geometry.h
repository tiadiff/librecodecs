#pragma once

// The curves and surfaces of which STEP files consist. A number says where on a curve something is, and two of them do
// so on a surface.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace lc::step
{

constexpr double kTurn = 2 * std::numbers::pi;

// How many parts something gets. If nobody can say it, because the numbers of a damaged file are infinite, it gets the
// least.
inline size_t CountOf(double parts, size_t least, size_t most) noexcept
{
    return parts > static_cast<double>(least) ? static_cast<size_t>(std::min(parts, static_cast<double>(most))) : least;
}

struct Vector
{
    double x = 0;
    double y = 0;
    double z = 0;

    Vector operator+(const Vector& other) const noexcept { return {x + other.x, y + other.y, z + other.z}; }
    Vector operator-(const Vector& other) const noexcept { return {x - other.x, y - other.y, z - other.z}; }
    Vector operator*(double factor) const noexcept { return {x * factor, y * factor, z * factor}; }
};

inline double Dot(const Vector& a, const Vector& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vector Cross(const Vector& a, const Vector& b) noexcept
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline double Length(const Vector& vector) noexcept
{
    return std::sqrt(Dot(vector, vector));
}

inline Vector Normalize(const Vector& vector) noexcept
{
    const double length = Length(vector);
    return length > 0 ? vector * (1 / length) : vector;
}

// A place, and the directions of its three axes. It also says how something is moved and turned.
struct Frame
{
    Vector origin;
    Vector x = {1, 0, 0};
    Vector y = {0, 1, 0};
    Vector z = {0, 0, 1};

    Vector ToWorld(const Vector& local) const noexcept { return origin + Turn(local); }
    Vector Turn(const Vector& local) const noexcept { return x * local.x + y * local.y + z * local.z; }
    Vector ToLocal(const Vector& world) const noexcept
    {
        const Vector way = world - origin;
        return {Dot(way, x), Dot(way, y), Dot(way, z)};
    }
    // First the other one, and then this one
    Frame After(const Frame& other) const noexcept
    {
        return {ToWorld(other.origin), Turn(other.x), Turn(other.y), Turn(other.z)};
    }
    Frame Inverse() const noexcept
    {
        Frame inverse{{}, {x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}};
        inverse.origin = inverse.Turn(origin) * -1;
        return inverse;
    }
};

struct Weighted
{
    Vector place; // multiplied by the weight
    double weight = 1;
};

// The numbers in one direction of a spline
struct Knots
{
    size_t degree = 0;
    std::vector<double> values;

    double Begin() const noexcept { return values[degree]; }
    double End() const noexcept { return values[values.size() - degree - 1]; }

    static constexpr size_t kMostDegree = 24;
    using Shares = std::array<double, kMostDegree + 1>;

    // How much each of the points around this place counts. Returns the first of them.
    size_t SharesAt(double place, Shares& shares) const noexcept
    {
        const size_t last = values.size() - degree - 2;
        const auto next = std::upper_bound(values.begin() + degree, values.begin() + last + 1, place);
        const size_t span = std::clamp<size_t>(static_cast<size_t>(next - values.begin()) - 1, degree, last);
        std::array<double, kMostDegree + 1> left{};
        std::array<double, kMostDegree + 1> right{};
        shares[0] = 1;
        for (size_t i = 1; i <= degree; ++i)
        {
            left[i] = place - values[span + 1 - i];
            right[i] = values[span + i] - place;
            double saved = 0;
            for (size_t j = 0; j < i; ++j)
            {
                const double width = right[j + 1] + left[i - j];
                const double share = width != 0 ? shares[j] / width : 0;
                shares[j] = saved + right[j + 1] * share;
                saved = left[i - j] * share;
            }
            shares[i] = saved;
        }
        return span - degree;
    }
};

struct Curve
{
    enum class Kind : uint8_t
    {
        Unknown,
        Line,
        Ellipse,
        Hyperbola,
        Parabola,
        Points,
        Spline,
    };
    Kind kind = Kind::Unknown;
    Frame frame; // of a line, its first axis has the length of the vector
    double width = 0;
    double height = 0;
    std::vector<Vector> points;
    Knots knots;
    std::vector<Weighted> controls;

    double Begin() const noexcept { return kind == Kind::Spline ? knots.Begin() : 0; }
    double End() const noexcept
    {
        return kind == Kind::Spline   ? knots.End()
               : kind == Kind::Points ? static_cast<double>(points.size() - 1)
                                      : kTurn;
    }

    Vector At(double place) const noexcept
    {
        switch (kind)
        {
        case Kind::Line:
            return frame.origin + frame.x * place;
        case Kind::Ellipse:
            return frame.ToWorld({width * std::cos(place), height * std::sin(place), 0});
        case Kind::Hyperbola:
            return frame.ToWorld({width * std::cosh(place), height * std::sinh(place), 0});
        case Kind::Parabola:
            return frame.ToWorld({width * place * place, 2 * width * place, 0});
        case Kind::Points:
        {
            const double inside = std::clamp(place, 0.0, End());
            const size_t index = std::min(static_cast<size_t>(inside), points.size() - 2);
            return points[index] + (points[index + 1] - points[index]) * (inside - static_cast<double>(index));
        }
        case Kind::Spline:
        {
            Knots::Shares shares{};
            const size_t first = knots.SharesAt(std::clamp(place, Begin(), End()), shares);
            Weighted sum{{}, 0};
            for (size_t i = 0; i <= knots.degree; ++i)
            {
                sum.place = sum.place + controls[first + i].place * shares[i];
                sum.weight += controls[first + i].weight * shares[i];
            }
            return sum.weight != 0 ? sum.place * (1 / sum.weight) : sum.place;
        }
        default:
            return {};
        }
    }

    // How finely it has to be looked at
    size_t Steps() const noexcept
    {
        return kind == Kind::Line     ? 1
               : kind == Kind::Points ? points.size() - 1
               : kind == Kind::Spline
                   ? std::clamp<size_t>(knots.degree > 1 ? 3 * controls.size() : controls.size() - 1, 1, 300)
                   : 48;
    }

    // Whether it comes back to where it began
    bool IsClosed() const noexcept
    {
        const Vector first = At(Begin());
        const double away = Length(At((Begin() + End()) / 2) - first);
        return kind == Kind::Ellipse || (kind != Kind::Line && Length(At(End()) - first) < 1e-6 * away);
    }
};

struct Surface
{
    enum class Kind : uint8_t
    {
        Unknown,
        Plane,
        Cylinder,
        Cone,
        Sphere,
        Torus,
        Extrusion,
        Revolution,
        Spline,
    };
    Kind kind = Kind::Unknown;
    Frame frame;
    double radius = 0;
    double other = 0;            // the smaller radius, or how much wider a cone becomes
    Curve curve;                 // that is moved or turned
    std::vector<Vector> samples; // of the curve
    Knots right;
    Knots up;
    std::vector<Weighted> controls; // in rows upwards
    std::vector<Vector> grid;       // places on a spline
    size_t columns = 0;             // of the grid
    size_t rows = 0;
    std::array<double, 2> period{}; // 0 if it does not come back to where it began

    struct Spot
    {
        double u = 0;
        double v = 0;
        bool isPole = false; // u could be anything.
    };

    Vector At(double u, double v) const noexcept
    {
        switch (kind)
        {
        case Kind::Plane:
            return frame.ToWorld({u, v, 0});
        case Kind::Cylinder:
            return frame.ToWorld({radius * std::cos(u), radius * std::sin(u), v});
        case Kind::Cone:
            return frame.ToWorld({(radius + v * other) * std::cos(u), (radius + v * other) * std::sin(u), v});
        case Kind::Sphere:
            return frame.ToWorld(
                {radius * std::cos(v) * std::cos(u), radius * std::cos(v) * std::sin(u), radius * std::sin(v)});
        case Kind::Torus:
        {
            const double ring = radius + other * std::cos(v);
            return frame.ToWorld({ring * std::cos(u), ring * std::sin(u), other * std::sin(v)});
        }
        case Kind::Extrusion:
            return curve.At(u) + frame.z * v;
        case Kind::Revolution:
        {
            const Vector local = frame.ToLocal(curve.At(v));
            const double cos = std::cos(u);
            const double sin = std::sin(u);
            return frame.ToWorld({local.x * cos - local.y * sin, local.x * sin + local.y * cos, local.z});
        }
        case Kind::Spline:
        {
            Knots::Shares across{};
            Knots::Shares along{};
            const auto inside = [](double place, double length, const Knots& knots) {
                const double begin = knots.Begin();
                const double moved = length > 0 ? place - std::floor((place - begin) / length) * length : place;
                return std::clamp(moved, begin, knots.End());
            };
            const size_t firstU = right.SharesAt(inside(u, period[0], right), across);
            const size_t firstV = up.SharesAt(inside(v, period[1], up), along);
            const size_t count = up.values.size() - up.degree - 1;
            Weighted sum{{}, 0};
            for (size_t i = 0; i <= right.degree; ++i)
            {
                for (size_t j = 0; j <= up.degree; ++j)
                {
                    const Weighted& control = controls[(firstU + i) * count + firstV + j];
                    const double share = across[i] * along[j];
                    sum.place = sum.place + control.place * share;
                    sum.weight += control.weight * share;
                }
            }
            return sum.weight != 0 ? sum.place * (1 / sum.weight) : sum.place;
        }
        default:
            return {};
        }
    }

    // Where a point is that lies on the surface
    Spot Find(const Vector& point) const noexcept
    {
        const Vector local = frame.ToLocal(point);
        const double angle = std::atan2(local.y, local.x);
        const double distance = std::hypot(local.x, local.y);
        switch (kind)
        {
        case Kind::Plane:
            return {local.x, local.y};
        case Kind::Cylinder:
            return {angle, local.z};
        case Kind::Cone:
            return {angle, local.z, distance < 1e-6 * std::max(radius, 1e-3)};
        case Kind::Sphere:
            return {angle, std::atan2(local.z, distance), distance < 1e-6 * radius};
        case Kind::Torus:
            return {angle, std::atan2(local.z, distance - radius)};
        case Kind::Extrusion:
        {
            const double place = FindOnCurve([&](const Vector& sample) {
                const Vector way = point - sample;
                return Length(way - frame.z * Dot(way, frame.z));
            });
            return {place, Dot(point - curve.At(place), frame.z)};
        }
        case Kind::Revolution:
        {
            const double place = FindOnCurve([&](const Vector& sample) {
                const Vector there = frame.ToLocal(sample);
                return std::hypot(std::hypot(there.x, there.y) - distance, there.z - local.z);
            });
            const Vector there = frame.ToLocal(curve.At(place));
            return {angle - std::atan2(there.y, there.x), place, distance < 1e-6 * std::max(Length(local), 1e-3)};
        }
        case Kind::Spline:
            return FindOnSpline(point);
        default:
            return {};
        }
    }

    // Nothing if it is flat. The point is the one at this place.
    Vector NormalAt(double u, double v, const Vector& point) const noexcept
    {
        switch (kind)
        {
        case Kind::Cylinder:
            return frame.Turn({std::cos(u), std::sin(u), 0});
        case Kind::Cone:
            return Normalize(frame.Turn({std::cos(u), std::sin(u), -other}));
        case Kind::Sphere:
            return frame.Turn({std::cos(v) * std::cos(u), std::cos(v) * std::sin(u), std::sin(v)});
        case Kind::Torus:
            return frame.Turn({std::cos(v) * std::cos(u), std::cos(v) * std::sin(u), std::sin(v)});
        case Kind::Plane:
        case Kind::Unknown:
            return {};
        default:
        {
            constexpr double kSmall = 1e-4;
            const double stepU = kSmall * (kind == Kind::Spline      ? right.End() - right.Begin()
                                           : kind == Kind::Extrusion ? curve.End() - curve.Begin()
                                                                     : 1);
            const double stepV = kSmall * (kind == Kind::Spline       ? up.End() - up.Begin()
                                           : kind == Kind::Revolution ? curve.End() - curve.Begin()
                                                                      : 1);
            // At its end, there is only something on one side.
            const double nextU = kind == Kind::Spline && u + stepU > right.End() && period[0] == 0 ? -stepU : stepU;
            const double nextV = kind == Kind::Spline && v + stepV > up.End() && period[1] == 0 ? -stepV : stepV;
            const double side = nextU * nextV > 0 ? 1 : -1;
            return Normalize(Cross(At(u + nextU, v) - point, At(u, v + nextV) - point)) * side;
        }
        }
    }

private:
    template <typename Distance>
    double FindOnCurve(const Distance& distance) const noexcept
    {
        size_t best = 0;
        double least = INFINITY;
        for (size_t i = 0; i < samples.size(); ++i)
        {
            const double each = distance(samples[i]);
            best = each < least ? i : best;
            least = std::min(each, least);
        }
        // Then closer and closer around it
        double step = (curve.End() - curve.Begin()) / static_cast<double>(std::max<size_t>(samples.size() - 1, 1));
        double place = curve.Begin() + static_cast<double>(best) * step;
        for (int i = 0; i < 24; ++i)
        {
            step *= 0.6;
            for (const double each : {place - step, place + step})
            {
                const double inside = std::clamp(each, curve.Begin(), curve.End());
                const double there = distance(curve.At(inside));
                place = there < least ? inside : place;
                least = std::min(there, least);
            }
        }
        return place;
    }

    Spot FindOnSpline(const Vector& point) const noexcept
    {
        size_t best = 0;
        double least = INFINITY;
        for (size_t i = 0; i < grid.size(); ++i)
        {
            const Vector way = grid[i] - point;
            const double each = Dot(way, way);
            best = each < least ? i : best;
            least = std::min(each, least);
        }
        const double width = right.End() - right.Begin();
        const double height = up.End() - up.Begin();
        double u = right.Begin() + width * static_cast<double>(best / rows) / static_cast<double>(columns - 1);
        double v = up.Begin() + height * static_cast<double>(best % rows) / static_cast<double>(rows - 1);
        for (int i = 0; i < 12; ++i)
        {
            // As if it were flat there
            const double stepU = 1e-5 * width;
            const double stepV = 1e-5 * height;
            const Vector here = At(u, v);
            const Vector across = (At(u + stepU, v) - At(u - stepU, v)) * (0.5 / stepU);
            const Vector along = (At(u, v + stepV) - At(u, v - stepV)) * (0.5 / stepV);
            const Vector way = point - here;
            const double a = Dot(across, across);
            const double b = Dot(across, along);
            const double c = Dot(along, along);
            const double area = a * c - b * b;
            if (!(area > 1e-12 * a * c))
            {
                break;
            }
            const double moveU = (c * Dot(way, across) - b * Dot(way, along)) / area;
            const double moveV = (a * Dot(way, along) - b * Dot(way, across)) / area;
            u += moveU;
            v += moveV;
            u = period[0] > 0 ? u : std::clamp(u, right.Begin(), right.End());
            v = period[1] > 0 ? v : std::clamp(v, up.Begin(), up.End());
            if (std::abs(moveU) < 1e-7 * width && std::abs(moveV) < 1e-7 * height)
            {
                break;
            }
        }
        return {u, v};
    }
};

} // namespace lc::step
