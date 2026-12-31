#include "pch.h"

#include "image/model_file.h"
#include "common/tags.h"
#include "image/block_build.h"
#include "image/blockbench_file.h"
#include "image/collada_file.h"
#include "image/fbx_file.h"
#include "image/gltf_file.h"
#include "image/ifc_file.h"
#include "image/iges_file.h"
#include "image/model_builder.h"
#include "image/simple_models.h"
#include "image/step_file.h"
#include "image/usd_file.h"
#include "image/vrml_file.h"
#include "image/zip_file.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Point = Model::Point;
using Color = Model::Color;

constexpr int64_t kLargestFile = int64_t{256} << 20;
constexpr size_t kMostTriangles = 8'000'000;

constexpr Color kPlastic = Model::kPlastic;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

// Also finds out whether these are numbers.
bool IsPlausible(const Point& point) noexcept
{
    constexpr float kFarAway = 1e12f;
    return std::ranges::all_of(point, [](float value) { return std::abs(value) < kFarAway; });
}

void Add(Model& model, const Corners& corners, const Color& color)
{
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), model.triangles.size() >= kMostTriangles);
    if (std::ranges::all_of(corners, IsPlausible))
    {
        model.triangles.push_back({corners, color});
    }
}

// If there are too many of them, only some are taken.
void AddCloud(Model& model, const std::vector<Point>& points, const std::vector<Color>& colors)
{
    model.isCloud = true;
    for (size_t i = 0; i < points.size(); i += 1 + points.size() / kMostTriangles)
    {
        Add(model, {points[i], points[i], points[i]}, colors[i]);
    }
}

uint8_t ToByte(double share) noexcept
{
    // Also if it is no number
    return static_cast<uint8_t>((share > 0 ? std::min(share, 1.0) : 0.0) * 255 + 0.5);
}

// A strut between two points, with six sides
void AddBeam(std::vector<Model::Triangle>& triangles, const Point& from, const Point& to, float fromRadius,
             float toRadius, const Color& color)
{
    const Point along = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const float length = std::hypot(along[0], along[1], along[2]);
    if (!(length > 0))
    {
        return;
    }
    // Two directions across. The first one also is across the axis that the strut follows least.
    const size_t least = static_cast<size_t>(
        std::ranges::min_element(along, {}, [](float part) { return std::abs(part); }) - along.begin());
    const size_t second = (least + 1) % 3;
    const size_t third = (least + 2) % 3;
    const float across = std::hypot(along[second], along[third]);
    Point one{};
    one[second] = -along[third] / across;
    one[third] = along[second] / across;
    const Point other = {
        (along[1] * one[2] - along[2] * one[1]) / length,
        (along[2] * one[0] - along[0] * one[2]) / length,
        (along[0] * one[1] - along[1] * one[0]) / length,
    };
    const auto around = [&](const Point& middle, float radius, int side) {
        constexpr float kStep = std::numbers::pi_v<float> / 3;
        const float right = radius * std::cos(kStep * static_cast<float>(side));
        const float up = radius * std::sin(kStep * static_cast<float>(side));
        Point point = middle;
        for (size_t i = 0; i < 3; ++i)
        {
            point[i] += right * one[i] + up * other[i];
        }
        return point;
    };
    for (int side = 0; side < 6; ++side)
    {
        const Point a = around(from, fromRadius, side);
        const Point b = around(from, fromRadius, side + 1);
        const Point c = around(to, toRadius, side);
        const Point d = around(to, toRadius, side + 1);
        triangles.push_back({{a, b, c}, color});
        triangles.push_back({{b, d, c}, color});
    }
}

Color Mix(const Color& a, const Color& b, const Color& c) noexcept
{
    Color mixed{};
    for (size_t i = 0; i < mixed.size(); ++i)
    {
        mixed[i] = static_cast<uint8_t>((a[i] + b[i] + c[i] + 1) / 3);
    }
    return mixed;
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// 0 if it is no number.
template <typename Number>
Number ToNumber(std::string_view text) noexcept
{
    Number number{};
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
}

bool IsSpace(char character) noexcept
{
    return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}

class Words
{
public:
    explicit Words(std::string_view text) noexcept : m_rest(text) {}

    size_t Left() const noexcept { return m_rest.size(); }

    // Empty at the end.
    std::string_view Next() noexcept
    {
        const auto begin = std::ranges::find_if_not(m_rest, IsSpace);
        const auto end = std::find_if(begin, m_rest.end(), IsSpace);
        const std::string_view word(begin, end);
        m_rest = {end, m_rest.end()};
        return word;
    }

    std::optional<Point> NextPoint() noexcept
    {
        Point point{};
        for (float& number : point)
        {
            std::string_view word = Next();
            word.remove_prefix(word.starts_with('+') ? 1 : 0);
            if (std::from_chars(word.data(), word.data() + word.size(), number).ec != std::errc())
            {
                return std::nullopt;
            }
        }
        return point;
    }

private:
    std::string_view m_rest;
};

std::string_view TakeLine(std::string_view& text) noexcept
{
    const size_t end = std::min(text.find('\n'), text.size());
    std::string_view line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    while (!line.empty() && IsSpace(line.back()))
    {
        line.remove_suffix(1);
    }
    return line;
}

// The same, but a backslash at its end says that it goes on.
std::string_view TakeLongLine(std::string_view& text) noexcept
{
    const char* const begin = text.data();
    std::string_view line = TakeLine(text);
    while (line.ends_with('\\') && !text.empty())
    {
        const std::string_view more = TakeLine(text);
        line = {begin, more.empty() ? line.size() - 1 : static_cast<size_t>(more.data() + more.size() - begin)};
    }
    return line;
}

// --- STL ------------------------------------------------------------------------------------------------------------

constexpr size_t kStlRemark = 80;
constexpr size_t kStlHeader = 84;
constexpr size_t kStlTriangle = 50;

template <typename Number>
Number ReadAt(const uint8_t* data) noexcept
{
    Number number{};
    memcpy(&number, data, sizeof(number));
    return number;
}

// Nothing in it says what it is, but the size of the file has to fit.
bool IsBinaryStl(std::span<const uint8_t> beginning, int64_t size) noexcept
{
    if (beginning.size() < kStlHeader)
    {
        return false;
    }
    const int64_t count = ReadAt<uint32_t>(&beginning[kStlRemark]);
    return count > 0 && size == static_cast<int64_t>(kStlHeader) + static_cast<int64_t>(kStlTriangle) * count;
}

Model ReadBinaryStl(std::span<const uint8_t> file)
{
    // Some programs write a colour into the remark, and others into what is left of the triangles.
    constexpr std::string_view kColor = "COLOR="sv;
    const size_t color = ToText(file.first(kStlRemark - 4)).find(kColor);
    const bool hasColors = color != std::string_view::npos;
    const uint8_t* const usual = &file[hasColors ? color + kColor.size() : 0];

    Model model;
    for (size_t place = kStlHeader; place + kStlTriangle <= file.size(); place += kStlTriangle)
    {
        // The direction comes first, but many programs leave it out.
        const auto corners = ReadAt<Corners>(&file[place + sizeof(Point)]);
        const uint32_t bits = ReadAt<uint16_t>(&file[place + kStlTriangle - 2]);
        const auto toByte = [&](int shift) { return static_cast<uint8_t>((bits >> shift & 31) * 255 / 31); };
        const bool isUsual = (bits & 0x8000) != 0;
        Add(model, corners,
            !hasColors ? kPlastic
            : isUsual  ? Color{usual[0], usual[1], usual[2]}
                       : Color{toByte(0), toByte(5), toByte(10)});
    }
    return model;
}

Model ReadTextStl(std::string_view text)
{
    Model model;
    Corners corners{};
    size_t count = 0;
    Words words(text);
    for (std::string_view word = words.Next(); !word.empty(); word = words.Next())
    {
        if (word != "vertex"sv && word != "VERTEX"sv)
        {
            continue;
        }
        const auto point = words.NextPoint();
        Require(point.has_value());
        corners[count++] = *point;
        if (count == corners.size())
        {
            Add(model, corners, kPlastic);
            count = 0;
        }
    }
    return model;
}

// --- OBJ ------------------------------------------------------------------------------------------------------------

// There is no signature either. But every line begins with one of a few words, and one of the first has to be a point.
bool IsObj(std::string_view beginning, bool isWhole) noexcept
{
    constexpr std::string_view kWords[] = {"v", "vt", "vn", "vp",     "f",      "l",     "p",   "o",
                                           "g", "s",  "mg", "mtllib", "usemtl", "bevel", "lod", "c_interp"};
    bool hasPoint = false;
    while (!beginning.empty() && (isWhole || beginning.find('\n') != beginning.npos))
    {
        Words words(TakeLongLine(beginning));
        const std::string_view first = words.Next();
        if (first.empty() || first.starts_with('#'))
        {
            continue;
        }
        if (std::ranges::find(kWords, first) == std::end(kWords) || (first == "v"sv && !words.NextPoint()))
        {
            return false;
        }
        hasPoint |= first == "v"sv;
    }
    return hasPoint;
}

Model ReadObj(std::string_view text)
{
    Model model{.up = Model::Up::MaybeSecond};
    std::vector<Point> points;
    std::vector<Color> colors;
    std::vector<size_t> face;
    std::vector<Point> corners;
    FaceSplitter splitter;
    while (!text.empty())
    {
        Words words(TakeLongLine(text));
        const std::string_view first = words.Next();
        if (first == "v"sv)
        {
            const auto point = words.NextPoint();
            Require(point.has_value());
            points.push_back(*point);
            // Some programs write a colour behind it.
            const auto color = words.NextPoint();
            const float most = color && std::ranges::any_of(*color, [](float value) { return value > 1; }) ? 255.0f : 1;
            colors.push_back(
                color ? Color{ToByte((*color)[0] / most), ToByte((*color)[1] / most), ToByte((*color)[2] / most)}
                      : kPlastic);
        }
        else if (first == "f"sv)
        {
            face.clear();
            corners.clear();
            for (std::string_view word = words.Next(); !word.empty(); word = words.Next())
            {
                if (word == "\\"sv)
                {
                    continue; // The line goes on.
                }
                // What comes after a slash are other things of this corner. A negative number counts from the end.
                const auto number = ToNumber<int64_t>(word);
                const int64_t index = number < 0 ? static_cast<int64_t>(points.size()) + number : number - 1;
                Require(index >= 0 && index < static_cast<int64_t>(points.size()));
                face.push_back(static_cast<size_t>(index));
                corners.push_back(points[face.back()]);
            }
            for (const auto& [a, b, c] : splitter.Split(corners))
            {
                Add(model, {corners[a], corners[b], corners[c]},
                    Mix(colors[face[a]], colors[face[b]], colors[face[c]]));
            }
        }
    }
    if (model.triangles.empty())
    {
        AddCloud(model, points, colors);
    }
    return model;
}

// --- PLY ------------------------------------------------------------------------------------------------------------

// This format says itself what is in it: how many things of which kind, and which numbers each of them has.
class PlyFile
{
public:
    explicit PlyFile(std::string_view file) : m_rest(file)
    {
        Require(TakeLine(m_rest) == "ply"sv);
        for (std::string_view word; word != "end_header"sv;)
        {
            Require(!m_rest.empty());
            Words words(TakeLine(m_rest));
            word = words.Next();
            if (word == "format"sv)
            {
                const std::string_view format = words.Next();
                m_isText = format == "ascii"sv;
                m_isBigEndian = format == "binary_big_endian"sv;
                Require(m_isText || m_isBigEndian || format == "binary_little_endian"sv);
            }
            else if (word == "element"sv)
            {
                const std::string_view name = words.Next();
                m_elements.push_back({name, ToNumber<uint64_t>(words.Next()), {}});
            }
            else if (word == "property"sv)
            {
                Require(!m_elements.empty());
                Property property;
                std::string_view type = words.Next();
                if (type == "list"sv)
                {
                    property.isList = true;
                    property.countType = TypeOf(words.Next());
                    type = words.Next();
                }
                property.type = TypeOf(type);
                property.name = Know(words.Next());
                m_elements.back().properties.push_back(property);
            }
        }
    }

    Model Read()
    {
        bool isColored = false; // by its points
        for (const Element& element : m_elements)
        {
            const bool isPoint = element.name == "vertex"sv;
            const bool isFace = element.name == "face"sv;
            const bool isStrip = element.name == "tristrips"sv;
            Require(!element.properties.empty() || element.count == 0);
            for (uint64_t i = 0; i < element.count; ++i)
            {
                Require(!m_rest.empty());
                const size_t before = m_model.triangles.size();
                const Thing thing = ReadThing(element);
                if (isPoint)
                {
                    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_points.size() >= 3 * kMostTriangles);
                    m_points.push_back(thing.place);
                    m_colors.push_back(thing.color);
                    isColored |= m_colors.front() != thing.color;
                }
                if (isFace || isStrip)
                {
                    isFace ? AddFace() : AddStrips();
                    const auto added = std::span(m_model.triangles).subspan(before);
                    std::ranges::for_each(added, [&](Model::Triangle& triangle) {
                        triangle.color = thing.hasColor && !isColored ? thing.color : triangle.color;
                    });
                }
            }
        }
        if (m_model.triangles.empty())
        {
            AddCloud(m_model, m_points, m_colors);
        }
        return std::move(m_model);
    }

private:
    enum class Type : uint8_t
    {
        Int8,
        Uint8,
        Int16,
        Uint16,
        Int32,
        Uint32,
        Float,
        Double,
    };
    enum class Meaning : uint8_t
    {
        Other,
        Place,
        Color,
        SplatColor,
        SplatOpacity,
        Corners,
    };
    struct Name
    {
        std::string_view text;
        Meaning meaning = Meaning::Other;
        size_t channel = 0; // or axis
    };
    struct Property
    {
        Type type = Type::Float;
        Type countType = Type::Uint8;
        bool isList = false;
        Name name;
    };
    struct Element
    {
        std::string_view name;
        uint64_t count = 0;
        std::vector<Property> properties;
    };
    struct Thing
    {
        Point place{};
        Color color = kPlastic;
        bool hasColor = false;
    };

    static Type TypeOf(std::string_view name)
    {
        constexpr std::pair<std::string_view, Type> kNames[] = {
            {"char", Type::Int8},   {"int8", Type::Int8},     {"uchar", Type::Uint8},   {"uint8", Type::Uint8},
            {"short", Type::Int16}, {"int16", Type::Int16},   {"ushort", Type::Uint16}, {"uint16", Type::Uint16},
            {"int", Type::Int32},   {"int32", Type::Int32},   {"uint", Type::Uint32},   {"uint32", Type::Uint32},
            {"float", Type::Float}, {"float32", Type::Float}, {"double", Type::Double}, {"float64", Type::Double},
        };
        const auto found = std::ranges::find(kNames, name, &std::pair<std::string_view, Type>::first);
        Require(found != std::end(kNames));
        return found->second;
    }

    static Name Know(std::string_view text) noexcept
    {
        constexpr Name kNames[] = {
            {"x", Meaning::Place, 0},
            {"y", Meaning::Place, 1},
            {"z", Meaning::Place, 2},
            {"red", Meaning::Color, 0},
            {"green", Meaning::Color, 1},
            {"blue", Meaning::Color, 2},
            {"r", Meaning::Color, 0},
            {"g", Meaning::Color, 1},
            {"b", Meaning::Color, 2},
            {"diffuse_red", Meaning::Color, 0},
            {"diffuse_green", Meaning::Color, 1},
            {"diffuse_blue", Meaning::Color, 2},
            {"vertex_indices", Meaning::Corners},
            {"vertex_index", Meaning::Corners},
            // Newer scans do not consist of points, but of small clouds.
            {"f_dc_0", Meaning::SplatColor, 0},
            {"f_dc_1", Meaning::SplatColor, 1},
            {"f_dc_2", Meaning::SplatColor, 2},
            {"opacity", Meaning::SplatOpacity},
        };
        const auto found = std::ranges::find(kNames, text, &Name::text);
        return found != std::end(kNames) ? *found : Name{};
    }

    Thing ReadThing(const Element& element)
    {
        Thing thing;
        m_corners.clear();
        // In a text, everything has a line of its own. Some programs write more into it than they say.
        std::string_view line;
        while (m_isText && line.empty() && !m_rest.empty())
        {
            line = TakeLine(m_rest);
        }
        m_line = Words(line);
        bool isVisible = true;
        for (const Property& property : element.properties)
        {
            if (property.isList)
            {
                const double count = ReadNumber(property.countType);
                Require(count >= 0 && count <= static_cast<double>(m_isText ? m_line.Left() : m_rest.size()));
                for (size_t i = 0; i < static_cast<size_t>(count); ++i)
                {
                    const double number = ReadNumber(property.type);
                    if (property.name.meaning == Meaning::Corners)
                    {
                        m_corners.push_back(number);
                    }
                }
                continue;
            }
            const double value = ReadNumber(property.type);
            const bool isReal = property.type == Type::Float || property.type == Type::Double;
            const size_t channel = property.name.channel;
            switch (property.name.meaning)
            {
            case Meaning::Place:
                thing.place[channel] = static_cast<float>(value);
                break;
            case Meaning::Color:
                thing.color[channel] = ToByte(isReal ? value : value / 255);
                thing.hasColor = true;
                break;
            case Meaning::SplatColor:
                thing.color[channel] = ToByte(0.5 + 0.28209479 * value); // the first of the spherical harmonics
                thing.hasColor = true;
                break;
            case Meaning::SplatOpacity:
                isVisible = value > 0; // which is half of it
                break;
            default:
                break;
            }
        }
        if (!isVisible)
        {
            thing.place.fill(NAN); // so that the others keep their numbers
        }
        thing.hasColor = thing.hasColor && m_line.Next().empty(); // or it is something else
        return thing;
    }

    void AddTriangle(double first, double second, double third)
    {
        const auto count = static_cast<double>(m_points.size());
        Require(first >= 0 && first < count && second >= 0 && second < count && third >= 0 && third < count);
        const auto a = static_cast<size_t>(first);
        const auto b = static_cast<size_t>(second);
        const auto c = static_cast<size_t>(third);
        Add(m_model, {m_points[a], m_points[b], m_points[c]}, Mix(m_colors[a], m_colors[b], m_colors[c]));
    }

    void AddFace()
    {
        m_around.clear();
        for (const double corner : m_corners)
        {
            Require(corner >= 0 && corner < static_cast<double>(m_points.size()));
            m_around.push_back(m_points[static_cast<size_t>(corner)]);
        }
        for (const auto& [a, b, c] : m_splitter.Split(m_around))
        {
            AddTriangle(m_corners[a], m_corners[b], m_corners[c]);
        }
    }

    // Every corner makes a triangle with the two before it. -1 begins again.
    void AddStrips()
    {
        for (size_t i = 2; i < m_corners.size(); ++i)
        {
            if (m_corners[i - 2] >= 0 && m_corners[i - 1] >= 0 && m_corners[i] >= 0)
            {
                AddTriangle(m_corners[i - 2], m_corners[i - 1], m_corners[i]);
            }
        }
    }

    double ReadNumber(Type type)
    {
        if (m_isText)
        {
            const std::string_view word = m_line.Next();
            Require(!word.empty());
            return ToNumber<double>(word);
        }
        switch (type)
        {
        case Type::Int8:
            return Take<int8_t>();
        case Type::Uint8:
            return Take<uint8_t>();
        case Type::Int16:
            return Take<int16_t>();
        case Type::Uint16:
            return Take<uint16_t>();
        case Type::Int32:
            return Take<int32_t>();
        case Type::Uint32:
            return Take<uint32_t>();
        case Type::Float:
            return Take<float>();
        default:
            return Take<double>();
        }
    }

    template <typename Number>
    Number Take()
    {
        Require(m_rest.size() >= sizeof(Number));
        std::array<char, sizeof(Number)> bytes{};
        std::ranges::copy(m_rest.substr(0, sizeof(Number)), bytes.begin());
        if (m_isBigEndian)
        {
            std::ranges::reverse(bytes);
        }
        m_rest.remove_prefix(sizeof(Number));
        return std::bit_cast<Number>(bytes);
    }

    std::string_view m_rest;
    Words m_line{{}};
    bool m_isText = false;
    bool m_isBigEndian = false;
    std::vector<Element> m_elements;
    std::vector<Point> m_points;
    std::vector<Color> m_colors;   // of the points
    std::vector<double> m_corners; // of the last face
    std::vector<Point> m_around;   // where they are
    FaceSplitter m_splitter;
    Model m_model{.up = Model::Up::MaybeThird};
};

// --- 3MF ------------------------------------------------------------------------------------------------------------

// The parts of a large one are in other files, and are not found first.
const ZipFile::Entry* FindModel(const ZipFile& archive) noexcept
{
    const auto& entries = archive.Entries();
    const auto found =
        std::ranges::find_if(entries, [](const ZipFile::Entry& entry) { return entry.name.ends_with(".model"sv); });
    const ZipFile::Entry* const usual = archive.Find("3D/3dmodel.model");
    return usual ? usual : found != entries.end() ? &*found : nullptr;
}

// A text in an archive describes objects, which may consist of others, and says where each of them stands.
class ModelArchive
{
public:
    explicit ModelArchive(const ZipFile& archive) noexcept : m_archive(archive) {}

    Model Read()
    {
        const ZipFile::Entry* const entry = FindModel(m_archive);
        Require(entry != nullptr);
        const std::string path = entry->name;
        const File& file = Open(path);
        for (const Part& item : file.items)
        {
            Place(item, {}, 0);
        }
        for (const auto& [id, object] : file.objects)
        {
            if (file.items.empty())
            {
                Place({path, id, {}}, {}, 0);
            }
        }
        return std::move(m_model);
    }

private:
    struct Part
    {
        std::string path;
        std::string id;
        Placement placement;
    };
    struct Object
    {
        std::vector<Model::Triangle> triangles;
        std::vector<Part> parts;
    };
    struct File
    {
        std::map<std::string, Object> objects;
        std::vector<Part> items;
    };

    static Part ReadPart(std::string_view tag, const std::string& path)
    {
        Part part{path, std::string(AttributeOf(tag, "objectid")), {}};
        if (std::string_view other = AttributeOf(tag, "p:path"); !other.empty())
        {
            other.remove_prefix(other.starts_with('/') ? 1 : 0);
            part.path = other;
        }
        if (Words words(AttributeOf(tag, "transform")); words.Left() > 0)
        {
            for (Point& row : part.placement.to)
            {
                const auto numbers = words.NextPoint();
                Require(numbers.has_value());
                row = *numbers;
            }
        }
        return part;
    }

    static Color ReadColor(std::string_view text) noexcept
    {
        uint32_t number = 0;
        const bool isColor = text.starts_with('#') && text.size() >= 7 &&
                             std::from_chars(text.data() + 1, text.data() + 7, number, 16).ptr == text.data() + 7;
        return isColor ? Color{static_cast<uint8_t>(number >> 16), static_cast<uint8_t>(number >> 8),
                               static_cast<uint8_t>(number)}
                       : kPlastic;
    }

    const File& Open(const std::string& path)
    {
        const auto [known, isNew] = m_files.try_emplace(path);
        File& file = known->second;
        const ZipFile::Entry* const entry = isNew ? m_archive.Find(path) : nullptr;
        if (!entry)
        {
            return file;
        }
        m_size += std::clamp<int64_t>(entry->size, 0, kLargestFile);
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_size >= kLargestFile);
        const std::vector<uint8_t> data = m_archive.Extract(*entry);
        std::string_view text = ToText(data);

        std::map<std::string_view, std::vector<Color>> colors; // of materials that belong together
        const auto colorOf = [&](std::string_view group, std::string_view index, const Color& usual) {
            const auto found = colors.find(group);
            const auto place = ToNumber<uint32_t>(index);
            return found != colors.end() && !index.empty() && place < found->second.size() ? found->second[place]
                                                                                           : usual;
        };
        std::vector<Color>* materials = nullptr;
        std::vector<Point> points;
        Object* object = nullptr;
        std::string_view group;
        Color color{};
        float radius = 0;
        for (std::string_view tag = NextTag(text); !tag.empty(); tag = NextTag(text))
        {
            const std::string_view name = NameOf(tag);
            if (name == "vertex"sv)
            {
                points.push_back({ToNumber<float>(AttributeOf(tag, "x")), ToNumber<float>(AttributeOf(tag, "y")),
                                  ToNumber<float>(AttributeOf(tag, "z"))});
            }
            else if (name == "triangle"sv && object)
            {
                Corners corners{};
                for (size_t i = 0; i < corners.size(); ++i)
                {
                    constexpr std::string_view kNames[] = {"v1", "v2", "v3"};
                    const auto index = ToNumber<uint32_t>(AttributeOf(tag, kNames[i]));
                    Require(index < points.size());
                    corners[i] = points[index];
                }
                const std::string_view own = AttributeOf(tag, "pid");
                const std::string_view chosen = own.empty() ? group : own;
                const Color first = colorOf(chosen, AttributeOf(tag, "p1"), color);
                const Color second = colorOf(chosen, AttributeOf(tag, "p2"), first);
                const Color third = colorOf(chosen, AttributeOf(tag, "p3"), first);
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_triangles > kMostTriangles);
                object->triangles.push_back({corners, Mix(first, second, third)});
            }
            else if (name == "beamlattice"sv)
            {
                radius = ToNumber<float>(AttributeOf(tag, "radius"));
            }
            else if (name == "beam"sv && object)
            {
                const auto from = ToNumber<uint32_t>(AttributeOf(tag, "v1"));
                const auto to = ToNumber<uint32_t>(AttributeOf(tag, "v2"));
                Require(from < points.size() && to < points.size());
                const std::string_view first = AttributeOf(tag, "r1");
                const std::string_view second = AttributeOf(tag, "r2");
                const float fromRadius = first.empty() ? radius : ToNumber<float>(first);
                const float toRadius = second.empty() ? fromRadius : ToNumber<float>(second);
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), (m_triangles += 12) > kMostTriangles);
                AddBeam(object->triangles, points[from], points[to], fromRadius, toRadius, color);
            }
            else if (name == "object"sv)
            {
                object = &file.objects[std::string(AttributeOf(tag, "id"))];
                points.clear();
                group = AttributeOf(tag, "pid");
                color = colorOf(group, AttributeOf(tag, "pindex"), kPlastic);
            }
            else if (name == "component"sv && object)
            {
                object->parts.push_back(ReadPart(tag, path));
            }
            else if (name == "item"sv)
            {
                file.items.push_back(ReadPart(tag, path));
            }
            else if (name == "basematerials"sv || name == "colorgroup"sv)
            {
                materials = &colors[AttributeOf(tag, "id")];
            }
            else if ((name == "base"sv || name == "color"sv) && materials)
            {
                materials->push_back(ReadColor(AttributeOf(tag, name == "base"sv ? "displaycolor"sv : "color"sv)));
            }
        }
        return file;
    }

    void Place(const Part& part, const Placement& placement, int depth)
    {
        constexpr int kDeepest = 16;
        constexpr int kMostParts = 100'000;
        Require(depth < kDeepest && ++m_parts < kMostParts);
        const File& file = Open(part.path);
        const auto found = file.objects.find(part.id);
        if (found == file.objects.end())
        {
            return;
        }
        const Placement whole = part.placement.Then(placement);
        for (const Model::Triangle& triangle : found->second.triangles)
        {
            const auto& [a, b, c] = triangle.corners;
            Add(m_model, {whole.Move(a), whole.Move(b), whole.Move(c)}, triangle.color);
        }
        for (const Part& each : found->second.parts)
        {
            Place(each, whole, depth + 1);
        }
    }

    const ZipFile& m_archive;
    std::map<std::string, File> m_files;
    int64_t m_size = 0; // of all of them
    size_t m_triangles = 0;
    int m_parts = 0;
    Model m_model;
};

// Some programs only pack a file in another format, to make it smaller.
const ZipFile::Entry* FindPackedModel(const ZipFile& archive) noexcept
{
    const auto found = std::ranges::find_if(archive.Entries(), [](const ZipFile::Entry& entry) {
        return entry.name.ends_with(".amf") || entry.name.ends_with(".dae") || entry.name.ends_with(".ifc");
    });
    return found != archive.Entries().end() ? &*found : nullptr;
}

// --- All of them ----------------------------------------------------------------------------------------------------

std::vector<uint8_t> ReadBeginning(AVIOContext* file, int64_t length)
{
    std::vector<uint8_t> data(static_cast<size_t>(std::max<int64_t>(length, 0)));
    avio_seek(file, 0, SEEK_SET);
    const int read = data.empty() ? 0 : avio_read(file, data.data(), static_cast<int>(data.size()));
    data.resize(static_cast<size_t>(std::max(read, 0)));
    return data;
}

} // namespace

Point Placement::Move(const Point& point) const noexcept
{
    Point moved = to[3];
    for (size_t axis = 0; axis < 3; ++axis)
    {
        for (size_t i = 0; i < 3; ++i)
        {
            moved[i] += point[axis] * to[axis][i];
        }
    }
    return moved;
}

Placement Placement::Then(const Placement& next) const noexcept
{
    Placement directions = next; // which are turned, but do not move
    directions.to[3] = {};
    return {{directions.Move(to[0]), directions.Move(to[1]), directions.Move(to[2]), next.Move(to[3])}};
}

std::optional<Model> ReadModel(InputStream& input)
{
    constexpr int64_t kEnough = 64 * 1024;
    AVIOContext* const file = input.Context();
    const int64_t size = avio_size(file);
    const std::vector<uint8_t> beginning = ReadBeginning(file, std::min(size, kEnough));
    const std::string_view text = ToText(beginning);
    const bool isBinaryStl = IsBinaryStl(beginning, size);
    const bool isTextStl = !isBinaryStl && text.starts_with("solid"sv) && text.find("facet"sv) != text.npos;
    const bool isPly = text.starts_with("ply\n"sv) || text.starts_with("ply\r"sv);
    const bool isGltf = IsGltf(beginning);
    const bool isFbx = IsFbx(beginning);
    const bool isIfc = IsIfc(beginning);
    const bool isStep = isIfc || IsStep(beginning);
    const bool isIges = IsIges(beginning);
    const bool isCollada = IsCollada(beginning);
    const bool isVrml = IsVrml(beginning);
    const bool isUsd = IsUsd(beginning);
    const bool isSimple = IsSimpleModel(beginning);
    const bool isBuild = IsBlockBuild(beginning);
    const bool isBlockbench = IsBlockbench(text);
    const bool isKnown = isBinaryStl || isTextStl || isPly || isGltf || isFbx || isStep || isIges || isCollada ||
                         isVrml || isUsd || isSimple || isBuild || isBlockbench;
    if (!isKnown && !IsObj(text, size <= kEnough))
    {
        return std::nullopt;
    }
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), size > kLargestFile);
    const std::vector<uint8_t> all = ReadBeginning(file, size);
    return isBinaryStl    ? ReadBinaryStl(all)
           : isTextStl    ? ReadTextStl(ToText(all))
           : isGltf       ? ReadGltf(all)
           : isFbx        ? ReadFbx(all)
           : isIfc        ? ReadIfc(all)
           : isStep       ? ReadStep(all)
           : isIges       ? ReadIges(all)
           : isCollada    ? ReadCollada(all)
           : isVrml       ? ReadVrml(all)
           : isUsd        ? ReadUsd(all)
           : isSimple     ? ReadSimpleModel(all)
           : isBuild      ? ReadBlockBuild(all)
           : isPly        ? PlyFile(ToText(all)).Read()
           : isBlockbench ? ReadBlockbench(ToText(all))
                          : ReadObj(ToText(all));
}

bool HasModel(const ZipFile& archive) noexcept
{
    return FindModel(archive) || FindPackedModel(archive) || HasUsd(archive);
}

Model ReadModel(const ZipFile& archive)
{
    if (const ZipFile::Entry* entry = FindPackedModel(archive))
    {
        const std::vector<uint8_t> file = archive.Extract(*entry);
        return IsIfc(file) ? ReadIfc(file) : IsCollada(file) ? ReadCollada(file) : ReadSimpleModel(file);
    }
    return HasUsd(archive) ? ReadUsd(archive) : ModelArchive(archive).Read();
}

} // namespace lc
