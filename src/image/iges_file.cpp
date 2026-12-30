#include "pch.h"

#include "image/iges_file.h"
#include "image/model_builder.h"
#include "image/step_file.h"
#include "image/step_geometry.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <set>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using step::Vector;

constexpr int kDeepest = 24;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

// Turns, and then moves
struct Matrix
{
    Vector x = {1, 0, 0};
    Vector y = {0, 1, 0};
    Vector z = {0, 0, 1};
    Vector origin;

    Vector Turn(const Vector& way) const noexcept { return x * way.x + y * way.y + z * way.z; }
    Vector operator()(const Vector& place) const noexcept { return origin + Turn(place); }
    // First the other one, and then this one
    Matrix After(const Matrix& other) const noexcept
    {
        return {Turn(other.x), Turn(other.y), Turn(other.z), (*this)(other.origin)};
    }
};

using Points = std::vector<Vector>;

// Points on a surface, in rows
struct Grid
{
    Points points;
    size_t columns = 0;
};

class IgesFile
{
public:
    explicit IgesFile(std::string_view text)
    {
        ReadLines(text);
        // Everything that is a part of something else is drawn with that.
        std::ranges::for_each(m_things, [&](const auto& thing) { FindParts(thing.first, thing.second.kind); });
    }

    Model Read()
    {
        m_text = "ISO-10303-21;\nDATA;\n";
        for (const auto& [number, thing] : m_things)
        {
            if (!m_parts.contains(number))
            {
                Add(number, {}, std::nullopt, 0);
            }
        }
        Model model;
        if (m_faces.size() > 1)
        {
            // How large everything is
            m_text +=
                std::format("#1=CARTESIAN_POINT('',({:.9g},{:.9g},{:.9g}));\n#2=CARTESIAN_POINT('',({:.9g},{:.9g},"
                            "{:.9g}));\n#3=VERTEX_POINT('',#1);\n#4=VERTEX_POINT('',#2);\n",
                            m_least.x, m_least.y, m_least.z, m_most.x, m_most.y, m_most.z);
            m_text += "#5=OPEN_SHELL('',(" + m_faces.substr(1) + "));\nENDSEC;\n";
            model = ReadStep({reinterpret_cast<const uint8_t*>(m_text.data()), m_text.size()});
        }
        if (m_grids.Count() > 0)
        {
            Model grids = std::move(m_grids).Finish(Model::Up::Third);
            if (model.triangles.empty())
            {
                return grids;
            }
            for (size_t i = 0; i < grids.triangles.size(); ++i)
            {
                grids.covers[i].material = 0;
                model.triangles.push_back(grids.triangles[i]);
                model.covers.push_back(grids.covers[i]);
            }
        }
        Require(!model.triangles.empty());
        return model;
    }

private:
    struct Thing
    {
        int kind = 0;
        int form = 0;
        int color = 0;
        size_t matrix = 0;
        bool isHidden = false;
        size_t first = 0; // of its lines with numbers
        size_t count = 0;
    };
    using Values = std::vector<std::string_view>;

    // --- Reading ---------------------------------------------------------------------------------------------------

    static std::string_view Trim(std::string_view text) noexcept
    {
        const size_t begin = std::min(text.find_first_not_of(' '), text.size());
        text.remove_prefix(begin);
        return text.substr(0, text.find_last_not_of(' ') + 1);
    }

    // Numbers can have the exponent of Fortran.
    static double ToNumber(std::string_view text) noexcept
    {
        text = Trim(text);
        text.remove_prefix(text.starts_with('+') ? 1 : 0);
        double number = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
        const auto place = static_cast<size_t>(end - text.data());
        if (place + 1 < text.size() && (text[place] == 'D' || text[place] == 'd'))
        {
            std::string_view digits = text.substr(place + 1);
            digits.remove_prefix(digits.starts_with('+') ? 1 : 0);
            int exponent = 0;
            std::from_chars(digits.data(), digits.data() + digits.size(), exponent);
            number *= std::pow(10.0, std::clamp(exponent, -300, 300));
        }
        return error == std::errc() && std::isfinite(number) ? number : 0;
    }
    static int ToInteger(std::string_view text) noexcept
    {
        return static_cast<int>(std::clamp(ToNumber(text), -2e9, 2e9));
    }

    // Every line has 80 letters. The one behind the 72nd says what is in it. Two of them describe a thing, and others
    // have its numbers.
    void ReadLines(std::string_view text)
    {
        constexpr size_t kKind = 72;
        constexpr size_t kField = 8;
        std::vector<std::string_view> directory;
        std::string global;
        while (!text.empty())
        {
            const size_t end = std::min(text.find('\n'), text.size());
            const std::string_view line = text.substr(0, end);
            text.remove_prefix(std::min(end + 1, text.size()));
            if (line.size() <= kKind)
            {
                continue;
            }
            switch (line[kKind])
            {
            case 'G':
                global += line.substr(0, kKind);
                break;
            case 'D':
                directory.push_back(line);
                break;
            case 'P':
                m_lines.push_back(line.substr(0, 64));
                break;
            default:
                break;
            }
        }
        // Both signs between numbers can be others.
        const auto readSign = [&](char& sign) {
            if (global.starts_with("1H") && global.size() > 3)
            {
                sign = global[2];
                global.erase(0, 3);
            }
            global.erase(0, std::min<size_t>(global.size(), 1));
        };
        readSign(m_comma);
        readSign(m_end);
        for (size_t i = 0; i + 1 < directory.size(); i += 2)
        {
            const auto field = [&](size_t line, size_t index) {
                return directory[i + line].substr(kField * index, kField);
            };
            const std::string_view status = field(0, 8);
            m_things[i + 1] = {
                .kind = ToInteger(field(0, 0)),
                .form = ToInteger(field(1, 4)),
                .color = ToInteger(field(1, 2)),
                .matrix = static_cast<size_t>(std::max(ToInteger(field(0, 6)), 0)),
                .isHidden = status[1] == '1',
                .first = static_cast<size_t>(std::max(ToInteger(field(0, 1)), 1)) - 1,
                .count = static_cast<size_t>(std::max(ToInteger(field(1, 3)), 0)),
            };
        }
    }

    const Thing* Find(size_t number) const noexcept
    {
        const auto found = m_things.find(number);
        return found != m_things.end() ? &found->second : nullptr;
    }

    // The numbers of a thing, without its kind, which comes first. Texts have their length in front of them.
    const Values& ValuesOf(size_t number)
    {
        const auto [known, isNew] = m_values.try_emplace(number);
        const Thing* const thing = Find(number);
        if (!isNew || !thing)
        {
            return known->second.second;
        }
        auto& [text, values] = known->second;
        for (size_t i = thing->first; i < std::min(m_lines.size(), thing->first + thing->count); ++i)
        {
            text += m_lines[i];
        }
        for (size_t begin = 0; begin < text.size();)
        {
            size_t end = begin;
            while (end < text.size() && text[end] != m_comma && text[end] != m_end)
            {
                size_t length = 0;
                const auto [next, error] = std::from_chars(text.data() + end, text.data() + text.size(), length);
                const auto place = static_cast<size_t>(next - text.data());
                const bool isText = error == std::errc() && place < text.size() && text[place] == 'H';
                end = isText ? std::min(place + 1 + std::min(length, text.size()), text.size()) : end + 1;
            }
            values.push_back(std::string_view(text).substr(begin, end - begin));
            if (end >= text.size() || text[end] == m_end)
            {
                break;
            }
            begin = end + 1;
        }
        values.erase(values.begin(), values.begin() + (values.empty() ? 0 : 1));
        return values;
    }
    double NumberOf(const Values& values, size_t index) const noexcept
    {
        return index < values.size() ? ToNumber(values[index]) : 0;
    }
    size_t CountOf(const Values& values, size_t index) const noexcept
    {
        const double number = NumberOf(values, index);
        return number > 0 && number < 1e9 ? static_cast<size_t>(number) : 0;
    }
    Vector VectorOf(const Values& values, size_t index) const noexcept
    {
        return {NumberOf(values, index), NumberOf(values, index + 1), NumberOf(values, index + 2)};
    }

    // Which things are drawn with this one, and not on their own
    void FindParts(size_t number, int kind)
    {
        const auto add = [&](size_t first, size_t count, size_t step = 1) {
            const Values& values = ValuesOf(number);
            for (size_t i = first; count > 0 && i < values.size(); i += step, --count)
            {
                m_parts.insert(CountOf(values, i));
            }
        };
        switch (kind)
        {
        case 120:
        case 122:
        case 144:
        case 408:
        case 510:
            add(0, 1);
            break;
        case 142:
        case 143:
            add(1, 1);
            break;
        case 141:
            add(2, 1);
            break;
        case 186:
            add(0, 1);
            add(3, CountOf(ValuesOf(number), 2), 2);
            break;
        case 308:
            m_parts.insert(number); // until somebody uses it
            add(3, CountOf(ValuesOf(number), 2));
            break;
        case 514:
            add(1, CountOf(ValuesOf(number), 0), 2);
            break;
        default:
            break;
        }
    }

    // --- Places ----------------------------------------------------------------------------------------------------

    Matrix MatrixOf(size_t number, int depth = 0)
    {
        const Thing* const thing = Find(number);
        if (!thing || thing->kind != 124 || depth > kDeepest)
        {
            return {};
        }
        const Values& values = ValuesOf(number);
        const auto column = [&](size_t index) {
            return Vector{NumberOf(values, index), NumberOf(values, index + 4), NumberOf(values, index + 8)};
        };
        const Matrix own = {column(0), column(1), column(2), column(3)};
        return MatrixOf(thing->matrix, depth + 1).After(own);
    }

    // --- Curves ----------------------------------------------------------------------------------------------------

    static size_t PartsOf(double turn) noexcept
    {
        return static_cast<size_t>(std::clamp(std::ceil(std::abs(turn) / 0.13), 1.0, 64.0));
    }

    // From its beginning to its end
    Points ReadCurve(size_t number, const Matrix& outer, int depth)
    {
        const Thing* const thing = Find(number);
        Points points;
        if (!thing || depth > kDeepest)
        {
            return points;
        }
        const Matrix matrix = outer.After(MatrixOf(thing->matrix));
        const Values values = ValuesOf(number);
        switch (thing->kind)
        {
        case 100:
        {
            const double height = NumberOf(values, 0);
            const double x = NumberOf(values, 1);
            const double y = NumberOf(values, 2);
            const double startX = NumberOf(values, 3) - x;
            const double startY = NumberOf(values, 4) - y;
            const double radius = std::hypot(startX, startY);
            const double begin = std::atan2(startY, startX);
            double turn = std::atan2(NumberOf(values, 6) - y, NumberOf(values, 5) - x) - begin;
            turn += turn < 1e-9 ? step::kTurn : 0;
            const size_t parts = PartsOf(turn);
            for (size_t i = 0; i <= parts; ++i)
            {
                const double angle = begin + turn * static_cast<double>(i) / static_cast<double>(parts);
                points.push_back(matrix({x + radius * std::cos(angle), y + radius * std::sin(angle), height}));
            }
            break;
        }
        case 102:
            for (size_t i = 1; i <= CountOf(values, 0) && i < values.size(); ++i)
            {
                const Points part = ReadCurve(CountOf(values, i), matrix, depth + 1);
                points.insert(points.end(), part.begin(), part.end());
            }
            break;
        case 104:
        {
            // Only those in the middle, which all programs write
            const double wide = NumberOf(values, 0);
            const double high = NumberOf(values, 2);
            const double constant = NumberOf(values, 5);
            if (wide * constant < 0 && high * constant < 0)
            {
                const double a = std::sqrt(-constant / wide);
                const double b = std::sqrt(-constant / high);
                const double begin = std::atan2(NumberOf(values, 8) / b, NumberOf(values, 7) / a);
                double turn = std::atan2(NumberOf(values, 10) / b, NumberOf(values, 9) / a) - begin;
                turn += turn < 1e-9 ? step::kTurn : 0;
                for (size_t i = 0; i <= PartsOf(turn); ++i)
                {
                    const double angle = begin + turn * static_cast<double>(i) / static_cast<double>(PartsOf(turn));
                    points.push_back(matrix({a * std::cos(angle), b * std::sin(angle), NumberOf(values, 6)}));
                }
            }
            break;
        }
        case 106:
        {
            const size_t kind = CountOf(values, 0);
            const size_t count = CountOf(values, 1);
            const size_t stride = kind == 1 ? 2 : kind == 2 ? 3 : 6;
            const size_t first = kind == 1 ? 3 : 2;
            for (size_t i = 0; i < count && first + stride * (i + 1) <= values.size(); ++i)
            {
                Vector point = VectorOf(values, first + stride * i);
                point.z = kind == 1 ? NumberOf(values, 2) : point.z;
                points.push_back(matrix(point));
            }
            break;
        }
        case 110:
            points = {matrix(VectorOf(values, 0)), matrix(VectorOf(values, 3))};
            break;
        case 112:
        {
            const size_t segments = CountOf(values, 3);
            const size_t coefficients = 4 + segments + 1;
            for (size_t i = 0; i < segments && coefficients + 12 * (i + 1) <= values.size(); ++i)
            {
                const double length = NumberOf(values, 5 + i) - NumberOf(values, 4 + i);
                for (int part = i == 0 ? 0 : 1; part <= 6; ++part)
                {
                    const double t = length * part / 6;
                    const auto at = [&](size_t axis) {
                        const size_t place = coefficients + 12 * i + 4 * axis;
                        return NumberOf(values, place) +
                               t * (NumberOf(values, place + 1) +
                                    t * (NumberOf(values, place + 2) + t * NumberOf(values, place + 3)));
                    };
                    points.push_back(matrix({at(0), at(1), at(2)}));
                }
            }
            break;
        }
        case 126:
        {
            const size_t last = CountOf(values, 0);
            const size_t degree = CountOf(values, 1);
            const size_t knots = last + degree + 2;
            const size_t weights = 6 + knots;
            const size_t places = weights + last + 1;
            step::Curve curve{.kind = step::Curve::Kind::Spline};
            if (last < degree || degree == 0 || degree > step::Knots::kMostDegree ||
                places + 3 * (last + 1) > values.size())
            {
                break;
            }
            curve.knots.degree = degree;
            for (size_t i = 0; i < knots; ++i)
            {
                curve.knots.values.push_back(NumberOf(values, 6 + i));
            }
            if (!std::ranges::is_sorted(curve.knots.values) || !(curve.knots.End() > curve.knots.Begin()))
            {
                break;
            }
            for (size_t i = 0; i <= last; ++i)
            {
                const double weight = NumberOf(values, weights + i);
                curve.controls.push_back({matrix(VectorOf(values, places + 3 * i)) * weight, weight});
            }
            const size_t range = places + 3 * (last + 1);
            const double begin = range + 1 < values.size() ? NumberOf(values, range) : curve.Begin();
            const double end = range + 1 < values.size() ? NumberOf(values, range + 1) : curve.End();
            const size_t steps = curve.Steps();
            for (size_t i = 0; i <= steps; ++i)
            {
                points.push_back(curve.At(begin + (end - begin) * static_cast<double>(i) / static_cast<double>(steps)));
            }
            break;
        }
        default:
            break;
        }
        return points;
    }

    // --- Writing in the other language -------------------------------------------------------------------------------

    std::string Write(std::string_view text)
    {
        const std::string name = std::format("#{}", ++m_number);
        m_text.append(name).append("=").append(text).append(";\n");
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_text.size() > size_t{1} << 30);
        return name;
    }
    std::string WritePoint(const Vector& point)
    {
        return Write(std::format("CARTESIAN_POINT('',({:.9g},{:.9g},{:.9g}))", point.x, point.y, point.z));
    }
    std::string WriteWay(const Vector& way)
    {
        return Write(std::format("DIRECTION('',({:.9g},{:.9g},{:.9g}))", way.x, way.y, way.z));
    }
    std::string WriteFrame(const Vector& origin, const Vector& axis, const Vector& right)
    {
        const std::string place = WritePoint(origin);
        const std::string up = WriteWay(axis);
        const std::string side = WriteWay(right);
        return Write("AXIS2_PLACEMENT_3D(''," + place + "," + up + "," + side + ")");
    }
    std::string WriteLine(const Points& points)
    {
        std::string list;
        for (const Vector& point : points)
        {
            list += "," + WritePoint(point);
        }
        return Write("POLYLINE('',(" + list.substr(std::min<size_t>(list.size(), 1)) + "))");
    }

    static Vector AnythingAcross(const Vector& axis) noexcept
    {
        const Vector other = std::abs(axis.x) < 0.9 * step::Length(axis) ? Vector{1, 0, 0} : Vector{0, 1, 0};
        return step::Normalize(step::Cross(axis, other));
    }

    // --- Surfaces ----------------------------------------------------------------------------------------------------

    // A place and a direction are things of their own.
    Vector PlaceOf(size_t number, const Matrix& outer)
    {
        const Thing* const thing = Find(number);
        return outer.After(thing ? MatrixOf(thing->matrix) : Matrix())(VectorOf(ValuesOf(number), 0));
    }
    Vector WayOf(size_t number, const Matrix& outer, const Vector& usual)
    {
        const Thing* const thing = Find(number);
        const Vector way = thing ? outer.After(MatrixOf(thing->matrix)).Turn(VectorOf(ValuesOf(number), 0)) : usual;
        return step::Length(way) > 0 ? way : usual;
    }

    struct Spline
    {
        std::array<std::vector<double>, 2> knots;
        std::array<size_t, 2> degrees{};
        std::array<size_t, 2> counts{};
        std::vector<double> weights; // The first direction is the fastest.
        Points points;
    };

    std::optional<Spline> ReadSpline(size_t number, const Matrix& matrix)
    {
        const Values& values = ValuesOf(number);
        Spline spline;
        spline.counts = {CountOf(values, 0) + 1, CountOf(values, 1) + 1};
        spline.degrees = {CountOf(values, 2), CountOf(values, 3)};
        size_t place = 9;
        const size_t all = spline.counts[0] * spline.counts[1];
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t count = spline.counts[i] + spline.degrees[i] + 1;
            if (spline.degrees[i] == 0 || spline.degrees[i] > step::Knots::kMostDegree ||
                spline.counts[i] <= spline.degrees[i] || place + count > values.size())
            {
                return std::nullopt;
            }
            for (size_t knot = 0; knot < count; ++knot)
            {
                spline.knots[i].push_back(NumberOf(values, place++));
            }
            if (!std::ranges::is_sorted(spline.knots[i]))
            {
                return std::nullopt;
            }
        }
        if (all > values.size() || place + 4 * all > values.size())
        {
            return std::nullopt;
        }
        for (size_t i = 0; i < all; ++i)
        {
            spline.weights.push_back(NumberOf(values, place + i));
            spline.points.push_back(matrix(VectorOf(values, place + all + 3 * i)));
        }
        return spline;
    }

    // Empty if nobody knows it.
    std::string WriteSurface(size_t number, const Matrix& outer)
    {
        const Thing* const thing = Find(number);
        if (!thing)
        {
            return {};
        }
        const Matrix matrix = outer.After(MatrixOf(thing->matrix));
        const Values values = ValuesOf(number);
        switch (thing->kind)
        {
        case 108:
        {
            const Vector normal = VectorOf(values, 0);
            const double square = step::Dot(normal, normal);
            if (!(square > 0))
            {
                return {};
            }
            const Vector axis = matrix.Turn(normal);
            const Vector place = matrix(normal * (NumberOf(values, 3) / square));
            return Write("PLANE(''," + WriteFrame(place, axis, AnythingAcross(axis)) + ")");
        }
        case 190:
        {
            const Vector axis = WayOf(CountOf(values, 1), matrix, matrix.z);
            return Write("PLANE(''," + WriteFrame(PlaceOf(CountOf(values, 0), matrix), axis, AnythingAcross(axis)) +
                         ")");
        }
        case 192:
        case 194:
        case 198:
        {
            const Vector axis = WayOf(CountOf(values, 1), matrix, matrix.z);
            const std::string frame = WriteFrame(PlaceOf(CountOf(values, 0), matrix), axis, AnythingAcross(axis));
            const double radius = NumberOf(values, 2);
            const double other = NumberOf(values, 3);
            return Write(
                thing->kind == 192 ? std::format("CYLINDRICAL_SURFACE('',{},{:.9g})", frame, radius)
                : thing->kind == 194
                    ? std::format("CONICAL_SURFACE('',{},{:.9g},{:.9g})", frame, radius, other / 360 * step::kTurn)
                    : std::format("TOROIDAL_SURFACE('',{},{:.9g},{:.9g})", frame, radius, other));
        }
        case 196:
        {
            const Vector axis = WayOf(CountOf(values, 2), matrix, matrix.z);
            const std::string frame = WriteFrame(PlaceOf(CountOf(values, 0), matrix), axis, AnythingAcross(axis));
            return Write(std::format("SPHERICAL_SURFACE('',{},{:.9g})", frame, NumberOf(values, 1)));
        }
        case 120:
        {
            const Points axis = ReadCurve(CountOf(values, 0), matrix, 0);
            const Points curve = ReadCurve(CountOf(values, 1), matrix, 0);
            if (axis.size() < 2 || curve.size() < 2)
            {
                return {};
            }
            const std::string line = WriteLine(curve);
            const std::string place = WritePoint(axis.front());
            const std::string way = WriteWay(axis.back() - axis.front());
            const std::string turn = Write("AXIS1_PLACEMENT(''," + place + "," + way + ")");
            return Write("SURFACE_OF_REVOLUTION(''," + line + "," + turn + ")");
        }
        case 122:
        {
            const Points curve = ReadCurve(CountOf(values, 0), matrix, 0);
            if (curve.size() < 2)
            {
                return {};
            }
            const Vector way = matrix(VectorOf(values, 1)) - curve.front();
            const std::string line = WriteLine(curve);
            const std::string direction = WriteWay(way);
            const std::string vector = Write(std::format("VECTOR('',{},{:.9g})", direction, step::Length(way)));
            return Write("SURFACE_OF_LINEAR_EXTRUSION(''," + line + "," + vector + ")");
        }
        case 128:
            if (const std::optional<Spline> spline = ReadSpline(number, matrix))
            {
                return WriteSpline(*spline);
            }
            return {};
        case 114:
        case 118:
            return WriteGrid(ReadGrid(number, outer));
        default:
            return {};
        }
    }

    std::string WriteSpline(const Spline& spline)
    {
        std::string points;
        std::string weights;
        for (size_t column = 0; column < spline.counts[0]; ++column)
        {
            std::string pointRow;
            std::string weightRow;
            for (size_t row = 0; row < spline.counts[1]; ++row)
            {
                const size_t index = row * spline.counts[0] + column;
                pointRow += "," + WritePoint(spline.points[index]);
                weightRow += std::format(",{:.9g}", spline.weights[index]);
            }
            points += ",(" + pointRow.substr(1) + ")";
            weights += ",(" + weightRow.substr(1) + ")";
        }
        // Every one is there on its own.
        std::array<std::string, 2> counts;
        std::array<std::string, 2> knots;
        for (size_t i = 0; i < 2; ++i)
        {
            for (const double knot : spline.knots[i])
            {
                counts[i] += ",1";
                knots[i] += std::format(",{:.17g}", knot);
            }
        }
        return Write(std::format("(BOUNDED_SURFACE() B_SPLINE_SURFACE({},{},({}),.UNSPECIFIED.,.F.,.F.,.F.) "
                                 "B_SPLINE_SURFACE_WITH_KNOTS(({}),({}),({}),({}),.UNSPECIFIED.) "
                                 "GEOMETRIC_REPRESENTATION_ITEM() RATIONAL_B_SPLINE_SURFACE(({})) "
                                 "REPRESENTATION_ITEM('') SURFACE())",
                                 spline.degrees[0], spline.degrees[1], points.substr(1), counts[0].substr(1),
                                 counts[1].substr(1), knots[0].substr(1), knots[1].substr(1), weights.substr(1)));
    }

    // Flat pieces between the points
    std::string WriteGrid(const Grid& grid)
    {
        if (grid.columns < 2 || grid.points.size() < 2 * grid.columns)
        {
            return {};
        }
        Spline spline{
            .degrees = {1, 1}, .counts = {grid.columns, grid.points.size() / grid.columns}, .points = grid.points};
        spline.weights.assign(grid.points.size(), 1);
        for (size_t i = 0; i < 2; ++i)
        {
            for (size_t knot = 0; knot < spline.counts[i] + 2; ++knot)
            {
                spline.knots[i].push_back(static_cast<double>(std::clamp<size_t>(knot, 1, spline.counts[i])));
            }
        }
        return WriteSpline(spline);
    }

    // The same number of points on both curves
    static Points Spread(const Points& points, size_t count)
    {
        std::vector<double> lengths = {0};
        for (size_t i = 1; i < points.size(); ++i)
        {
            lengths.push_back(lengths.back() + step::Length(points[i] - points[i - 1]));
        }
        Points spread;
        for (size_t i = 0; i < count; ++i)
        {
            const double wanted = lengths.back() * static_cast<double>(i) / static_cast<double>(count - 1);
            const auto next = std::ranges::upper_bound(lengths, wanted);
            const size_t index = std::clamp<size_t>(static_cast<size_t>(next - lengths.begin()), 1, points.size() - 1);
            const double width = lengths[index] - lengths[index - 1];
            const double share = width > 0 ? std::clamp((wanted - lengths[index - 1]) / width, 0.0, 1.0) : 0;
            spread.push_back(points[index - 1] + (points[index] - points[index - 1]) * share);
        }
        return spread;
    }

    // Points on a surface that has no edges of its own
    Grid ReadGrid(size_t number, const Matrix& outer)
    {
        const Thing* const thing = Find(number);
        Grid grid;
        if (!thing)
        {
            return grid;
        }
        const Matrix matrix = outer.After(MatrixOf(thing->matrix));
        const Values values = ValuesOf(number);
        constexpr size_t kParts = 40;
        if (thing->kind == 118)
        {
            const Points first = ReadCurve(CountOf(values, 0), matrix, 0);
            const Points second = ReadCurve(CountOf(values, 1), matrix, 0);
            if (first.size() >= 2 && second.size() >= 2)
            {
                grid.columns = kParts;
                grid.points = Spread(first, kParts);
                Points other = Spread(second, kParts);
                if (CountOf(values, 2) == 1)
                {
                    std::ranges::reverse(other);
                }
                grid.points.insert(grid.points.end(), other.begin(), other.end());
            }
        }
        else if (thing->kind == 120)
        {
            const Points axis = ReadCurve(CountOf(values, 0), matrix, 0);
            const Points curve = ReadCurve(CountOf(values, 1), matrix, 0);
            const double begin = NumberOf(values, 2);
            const double turn = NumberOf(values, 3) - begin;
            for (size_t i = 0; i <= PartsOf(turn) && axis.size() >= 2 && curve.size() >= 2; ++i)
            {
                const double angle = begin + turn * static_cast<double>(i) / static_cast<double>(PartsOf(turn));
                const Vector way = step::Normalize(axis.back() - axis.front());
                grid.columns = curve.size();
                for (const Vector& point : curve)
                {
                    const Vector from = point - axis.front();
                    grid.points.push_back(axis.front() + from * std::cos(angle) +
                                          step::Cross(way, from) * std::sin(angle) +
                                          way * (step::Dot(way, from) * (1 - std::cos(angle))));
                }
            }
        }
        else if (thing->kind == 122)
        {
            grid.points = ReadCurve(CountOf(values, 0), matrix, 0);
            grid.columns = grid.points.size();
            for (size_t i = 0; i < grid.columns; ++i)
            {
                grid.points.push_back(grid.points[i] + matrix(VectorOf(values, 1)) - grid.points[0]);
            }
        }
        else if (thing->kind == 114)
        {
            // Every patch has 16 numbers for each of the three axes.
            const size_t across = CountOf(values, 2);
            const size_t along = CountOf(values, 3);
            const size_t patches = 4 + across + 1 + along + 1;
            constexpr size_t kPatch = 48;
            constexpr size_t kSteps = 6;
            if (across == 0 || along == 0 || across > 1000 || along > 1000 ||
                patches + kPatch * across * (along + 1) > values.size() + kPatch * across)
            {
                return grid;
            }
            grid.columns = across * kSteps + 1;
            for (size_t row = 0; row <= along * kSteps; ++row)
            {
                for (size_t column = 0; column < grid.columns; ++column)
                {
                    const size_t i = std::min(column / kSteps, across - 1);
                    const size_t j = std::min(row / kSteps, along - 1);
                    const auto at = [&](size_t first, size_t index, size_t place) {
                        const double width = NumberOf(values, first + index + 1) - NumberOf(values, first + index);
                        return width * static_cast<double>(place - index * kSteps) / kSteps;
                    };
                    const double s = at(4, i, column);
                    const double t = at(4 + across + 1, j, row);
                    std::array<double, 3> point{};
                    for (size_t axis = 0; axis < 3; ++axis)
                    {
                        const size_t begin = patches + kPatch * (i * (along + 1) + j) + 16 * axis;
                        for (size_t power = 4; power > 0; --power)
                        {
                            const size_t place = begin + 4 * (power - 1);
                            const double inner =
                                NumberOf(values, place) +
                                s * (NumberOf(values, place + 1) +
                                     s * (NumberOf(values, place + 2) + s * NumberOf(values, place + 3)));
                            point[axis] = point[axis] * t + inner;
                        }
                    }
                    grid.points.push_back(matrix({point[0], point[1], point[2]}));
                }
            }
        }
        else if (thing->kind == 128)
        {
            if (const std::optional<Spline> spline = ReadSpline(number, matrix))
            {
                grid = Look(*spline);
            }
        }
        return grid;
    }

    static step::Surface ToSurface(const Spline& spline)
    {
        step::Surface surface{.kind = step::Surface::Kind::Spline};
        surface.right = {spline.degrees[0], spline.knots[0]};
        surface.up = {spline.degrees[1], spline.knots[1]};
        for (size_t column = 0; column < spline.counts[0]; ++column)
        {
            for (size_t row = 0; row < spline.counts[1]; ++row)
            {
                const size_t index = row * spline.counts[0] + column;
                surface.controls.push_back({spline.points[index] * spline.weights[index], spline.weights[index]});
            }
        }
        return surface;
    }

    static Grid Look(const Spline& spline)
    {
        const step::Surface surface = ToSurface(spline);
        const auto stepsOf = [&](size_t i) {
            return std::clamp<size_t>(spline.degrees[i] == 1 ? spline.counts[i] - 1 : 4 * spline.counts[i], 1, 160);
        };
        const size_t across = stepsOf(0);
        const size_t along = stepsOf(1);
        Grid grid{.columns = across + 1};
        const auto between = [](const step::Knots& knots, size_t i, size_t steps) {
            return knots.Begin() + (knots.End() - knots.Begin()) * static_cast<double>(i) / static_cast<double>(steps);
        };
        for (size_t row = 0; row <= along; ++row)
        {
            for (size_t column = 0; column <= across; ++column)
            {
                grid.points.push_back(
                    surface.At(between(surface.right, column, across), between(surface.up, row, along)));
            }
        }
        return grid;
    }

    void AddGrid(const Grid& grid, const Model::Color& color)
    {
        if (grid.columns < 2 || grid.points.size() < 2 * grid.columns)
        {
            return;
        }
        Surface surface{.faceColors = {color}, .crease = 0.7f};
        for (const Vector& point : grid.points)
        {
            surface.points.push_back(
                {static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z)});
        }
        const auto columns = static_cast<uint32_t>(grid.columns);
        for (uint32_t i = columns; i < grid.points.size(); ++i)
        {
            if (i % columns != 0)
            {
                surface.corners.insert(surface.corners.end(), {i, i - 1, i - columns - 1, i - columns, Surface::kEnd});
            }
        }
        AddSurface(m_grids, surface);
    }

    // --- Faces -------------------------------------------------------------------------------------------------------

    std::optional<Model::Color> ColorOf(const Thing& thing)
    {
        constexpr std::array<Model::Color, 9> kColors = {{{},
                                                          {40, 40, 40},
                                                          {220, 40, 40},
                                                          {40, 190, 60},
                                                          {50, 80, 220},
                                                          {230, 210, 40},
                                                          {200, 50, 200},
                                                          {40, 200, 210},
                                                          {235, 235, 235}}};
        if (thing.color > 0 && thing.color < static_cast<int>(kColors.size()))
        {
            return kColors[thing.color];
        }
        const Thing* const color = thing.color < 0 ? Find(static_cast<size_t>(-int64_t{thing.color})) : nullptr;
        if (!color || color->kind != 314)
        {
            return std::nullopt;
        }
        const Values& values = ValuesOf(static_cast<size_t>(-int64_t{thing.color}));
        const auto channel = [&](size_t i) {
            return static_cast<uint8_t>(std::clamp(NumberOf(values, i), 0.0, 100.0) * 2.55 + 0.5);
        };
        // Black is what programs write if nobody has chosen a colour, and nothing could be seen of the shape.
        const Model::Color shown = {channel(0), channel(1), channel(2)};
        return shown == Model::Color() ? std::nullopt : std::optional(shown);
    }

    void AddFace(size_t surface, const std::vector<Points>& loops, const Matrix& outer, const Model::Color& color)
    {
        const std::string name = WriteSurface(surface, outer);
        if (name.empty())
        {
            return;
        }
        std::string bounds;
        for (const Points& loop : loops)
        {
            std::string points;
            const Vector* last = nullptr;
            for (const Vector& point : loop)
            {
                // Where two lines meet, both have the same point.
                if (last && step::Length(point - *last) == 0)
                {
                    continue;
                }
                last = &point;
                points += "," + WritePoint(point);
                m_least = {std::min(m_least.x, point.x), std::min(m_least.y, point.y), std::min(m_least.z, point.z)};
                m_most = {std::max(m_most.x, point.x), std::max(m_most.y, point.y), std::max(m_most.z, point.z)};
            }
            if (loop.size() >= 3)
            {
                const std::string line = Write("POLY_LOOP('',(" + points.substr(1) + "))");
                bounds += "," + Write("FACE_BOUND(''," + line + ",.T.)");
            }
        }
        if (bounds.empty())
        {
            return;
        }
        const std::string face = Write("ADVANCED_FACE('',(" + bounds.substr(1) + ")," + name + ",.T.)");
        const std::string look = Write(
            std::format("COLOUR_RGB('',{:.4f},{:.4f},{:.4f})", color[0] / 255.0, color[1] / 255.0, color[2] / 255.0));
        Write("STYLED_ITEM('',(" + look + ")," + face + ")");
        m_faces += "," + face;
    }

    // A curve on a surface. It is there twice: in space, and with the numbers of the surface.
    Points ReadBoundary(size_t number, const Matrix& outer)
    {
        const Thing* const thing = Find(number);
        const Values values = ValuesOf(number);
        if (!thing || thing->kind != 142)
        {
            return thing ? ReadCurve(number, outer, 0) : Points();
        }
        const Matrix matrix = outer.After(MatrixOf(thing->matrix));
        Points points = ReadCurve(CountOf(values, 3), matrix, 0);
        const size_t surface = CountOf(values, 1);
        const Thing* const under = Find(surface);
        if (points.empty() && under && under->kind == 128)
        {
            if (const std::optional<Spline> spline = ReadSpline(surface, matrix.After(MatrixOf(under->matrix))))
            {
                const step::Surface shape = ToSurface(*spline);
                points = ReadCurve(CountOf(values, 2), {}, 0);
                std::ranges::transform(points, points.begin(),
                                       [&](const Vector& point) { return shape.At(point.x, point.y); });
            }
        }
        return points;
    }

    // The edges of a face of a body, one after the other
    Points ReadLoop(size_t number, const Matrix& matrix)
    {
        const Values values = ValuesOf(number);
        Points points;
        size_t place = 1;
        for (size_t left = CountOf(values, 0); left > 0 && place + 5 <= values.size(); --left)
        {
            const bool isEdge = CountOf(values, place) == 0;
            const size_t list = CountOf(values, place + 1);
            const size_t index = CountOf(values, place + 2);
            const bool isForward = CountOf(values, place + 3) != 0;
            place += 5 + 2 * CountOf(values, place + 4);
            if (!isEdge || index == 0)
            {
                continue;
            }
            const Values edges = ValuesOf(list);
            const size_t edge = 1 + 5 * (index - 1);
            if (edge + 5 > edges.size())
            {
                continue;
            }
            Points part = ReadCurve(CountOf(edges, edge), matrix, 0);
            const auto cornerAt = [&](size_t which) {
                const size_t corner = CountOf(edges, edge + which + 1);
                return matrix(VectorOf(ValuesOf(CountOf(edges, edge + which)), 3 * corner - (corner > 0 ? 2 : 0)));
            };
            const Vector begin = cornerAt(1);
            if (!part.empty() && step::Length(part.back() - begin) < step::Length(part.front() - begin))
            {
                std::ranges::reverse(part);
            }
            if (!isForward)
            {
                std::ranges::reverse(part);
            }
            points.insert(points.end(), part.begin(), part.end());
        }
        return points;
    }

    void Add(size_t number, const Matrix& outer, std::optional<Model::Color> usual, int depth)
    {
        const Thing* const thing = Find(number);
        constexpr int kMostVisits = 300'000;
        if (!thing || thing->isHidden || depth > kDeepest)
        {
            return;
        }
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_visits > kMostVisits);
        const std::optional<Model::Color> own = ColorOf(*thing);
        const std::optional<Model::Color> look = own ? own : usual;
        const Model::Color color = look.value_or(Model::kPlastic);
        const Matrix matrix = outer.After(MatrixOf(thing->matrix));
        const Values values = ValuesOf(number);
        std::vector<Points> loops;
        switch (thing->kind)
        {
        case 143: // a surface and its edges
            for (size_t i = 3; i < 3 + CountOf(values, 2) && i < values.size(); ++i)
            {
                // Every edge has a list of curves.
                const Values parts = ValuesOf(CountOf(values, i));
                Points loop;
                size_t place = 4;
                for (size_t left = CountOf(parts, 3); left > 0 && place + 3 <= parts.size(); --left)
                {
                    Points part = ReadCurve(CountOf(parts, place), matrix, 0);
                    if (CountOf(parts, place + 1) == 2)
                    {
                        std::ranges::reverse(part);
                    }
                    loop.insert(loop.end(), part.begin(), part.end());
                    place += 3 + CountOf(parts, place + 2);
                }
                loops.push_back(std::move(loop));
            }
            AddFace(CountOf(values, 1), loops, matrix, color);
            break;
        case 144:
            if (CountOf(values, 1) == 0 && CountOf(values, 2) == 0)
            {
                AddGrid(ReadGrid(CountOf(values, 0), matrix), color); // nothing is cut off
                break;
            }
            for (size_t i = 3; i < 4 + CountOf(values, 2) && i < values.size(); ++i)
            {
                loops.push_back(ReadBoundary(CountOf(values, i), matrix));
            }
            AddFace(CountOf(values, 0), loops, matrix, color);
            break;
        case 186: // a body
            Add(CountOf(values, 0), matrix, look, depth + 1);
            break;
        case 514: // its faces
            for (size_t i = 1; i < 1 + 2 * CountOf(values, 0) && i < values.size(); i += 2)
            {
                Add(CountOf(values, i), matrix, look, depth + 1);
            }
            break;
        case 510:
            for (size_t i = 3; i < 3 + CountOf(values, 1) && i < values.size(); ++i)
            {
                loops.push_back(ReadLoop(CountOf(values, i), matrix));
            }
            AddFace(CountOf(values, 0), loops, matrix, color);
            break;
        case 114:
        case 118:
        case 120:
        case 122:
        case 128:
            AddGrid(ReadGrid(number, outer), color);
            break;
        case 308: // a part that is used several times
            for (size_t i = 3; i < 3 + CountOf(values, 2) && i < values.size(); ++i)
            {
                Add(CountOf(values, i), matrix, look, depth + 1);
            }
            break;
        case 408:
        {
            const double size = values.size() > 4 && NumberOf(values, 4) > 0 ? NumberOf(values, 4) : 1;
            const Matrix place = {{size, 0, 0}, {0, size, 0}, {0, 0, size}, VectorOf(values, 1)};
            Add(CountOf(values, 0), matrix.After(place), look, depth + 1);
            break;
        }
        default:
            break;
        }
    }

    std::map<size_t, Thing> m_things; // by the numbers of their lines
    std::map<size_t, std::pair<std::string, Values>> m_values;
    std::vector<std::string_view> m_lines;
    std::set<size_t> m_parts;
    char m_comma = ',';
    char m_end = ';';
    std::string m_text; // in the other language
    std::string m_faces;
    size_t m_number = 10;
    Vector m_least = {INFINITY, INFINITY, INFINITY};
    Vector m_most = {-INFINITY, -INFINITY, -INFINITY};
    ModelBuilder m_grids;
    int m_visits = 0;
};

} // namespace

bool IsIges(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    const size_t end = text.find('\n');
    const std::string_view line = text.substr(0, end);
    return end != text.npos && line.size() >= 80 && line.size() <= 82 && line[72] == 'S' && line[79] == '1';
}

Model ReadIges(std::span<const uint8_t> file)
{
    return IgesFile({reinterpret_cast<const char*>(file.data()), file.size()}).Read();
}

} // namespace lc
