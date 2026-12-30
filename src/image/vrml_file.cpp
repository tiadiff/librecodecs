#include "pch.h"

#include "common/xml.h"
#include "image/model_builder.h"
#include "image/vrml_file.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <memory>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Color = Model::Color;
using Point = Model::Point;

constexpr int kDeepest = 120;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

bool IsSpace(char letter) noexcept
{
    return letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n' || letter == ',';
}

// A thing in the scene. The same one can be at several places.
struct Node
{
    std::string_view kind;
    std::map<std::string_view, std::string_view> fields; // as they are written
    std::vector<std::shared_ptr<const Node>> nodes;      // in it

    std::string_view operator[](std::string_view name) const
    {
        const auto found = fields.find(name);
        return found != fields.end() ? found->second : std::string_view();
    }
    bool IsTrue(std::string_view name, bool usual) const
    {
        const std::string_view text = (*this)[name];
        return text.empty() ? usual : text == "TRUE" || text == "true";
    }
    template <typename Number = float>
    std::vector<Number> Numbers(std::string_view name) const
    {
        std::vector<Number> numbers;
        const std::string_view text = (*this)[name];
        const char* place = text.data();
        const char* const end = place + text.size();
        while (place < end)
        {
            Number number{};
            const auto [next, error] = std::from_chars(place, end, number);
            if (error == std::errc())
            {
                numbers.push_back(number);
                place = next;
            }
            else if (*place == '#')
            {
                place = std::find(place, end, '\n');
            }
            else
            {
                ++place; // a space, or something that is no number
            }
        }
        return numbers;
    }
    std::vector<Point> Points(std::string_view name) const
    {
        const std::vector<float> numbers = Numbers(name);
        std::vector<Point> points(numbers.size() / 3);
        for (size_t i = 0; i < points.size(); ++i)
        {
            points[i] = {numbers[3 * i], numbers[3 * i + 1], numbers[3 * i + 2]};
        }
        return points;
    }
    Point PointOr(std::string_view name, const Point& usual) const
    {
        const std::vector<Point> points = Points(name);
        return points.empty() ? usual : points[0];
    }
    float NumberOr(std::string_view name, float usual) const
    {
        const std::vector<float> numbers = Numbers(name);
        return numbers.empty() ? usual : numbers[0];
    }
    // The first one in it that is of this kind
    const Node* Find(std::string_view name) const noexcept
    {
        const auto found = std::ranges::find_if(nodes, [&](const auto& node) { return node->kind == name; });
        return found != nodes.end() ? found->get() : nullptr;
    }
};

using Pointer = std::shared_ptr<const Node>;

// --- Reading -------------------------------------------------------------------------------------------------------

class Parser
{
public:
    explicit Parser(std::string_view text) noexcept : m_text(text) {}

    Node Read()
    {
        Node scene{.kind = "Scene"};
        while (!Peek().empty())
        {
            if (!ReadStatement(scene, 0))
            {
                Take();
            }
        }
        return scene;
    }

private:
    // A word, a text in quotes, or a bracket. Empty at the end.
    std::string_view Peek()
    {
        while (m_place < m_text.size() && (IsSpace(m_text[m_place]) || m_text[m_place] == '#'))
        {
            m_place = m_text[m_place] == '#' ? std::min(m_text.find('\n', m_place), m_text.size()) : m_place + 1;
        }
        if (m_place >= m_text.size())
        {
            return {};
        }
        size_t end = m_place + 1;
        const char first = m_text[m_place];
        if (first == '"')
        {
            while (end < m_text.size() && m_text[end] != '"')
            {
                end += m_text[end] == '\\' ? 2 : 1;
            }
            ++end;
        }
        else if (!IsBracket(first))
        {
            while (end < m_text.size() && !IsSpace(m_text[end]) && !IsBracket(m_text[end]) && m_text[end] != '"' &&
                   m_text[end] != '#')
            {
                ++end;
            }
        }
        return m_text.substr(m_place, std::min(end, m_text.size()) - m_place);
    }
    std::string_view Take()
    {
        const std::string_view word = Peek();
        m_place += word.size();
        return word;
    }
    static bool IsBracket(char letter) noexcept
    {
        return letter == '{' || letter == '}' || letter == '[' || letter == ']';
    }
    static bool IsName(std::string_view word) noexcept
    {
        return !word.empty() &&
               ((word[0] >= 'a' && word[0] <= 'z') || (word[0] >= 'A' && word[0] <= 'Z') || word[0] == '_');
    }

    // Everything between two brackets, whatever it is
    void SkipBlock()
    {
        int depth = 0;
        do
        {
            const std::string_view word = Take();
            depth += word == "{" || word == "[" ? 1 : word == "}" || word == "]" ? -1 : 0;
            if (word.empty())
            {
                return;
            }
        } while (depth > 0);
    }

    // False if it is none.
    bool ReadStatement(Node& parent, int depth)
    {
        const std::string_view word = Peek();
        if (word == "DEF" || word == "USE")
        {
            if (Pointer node = ReadNode(depth))
            {
                parent.nodes.push_back(std::move(node));
            }
            return true;
        }
        if (word == "ROUTE")
        {
            for (int i = 0; i < 4; ++i)
            {
                Take();
            }
            return true;
        }
        if (word == "PROTO" || word == "EXTERNPROTO")
        {
            Take();
            Take();
            SkipBlock();
            if (Peek().starts_with('"'))
            {
                Take();
            }
            else
            {
                SkipBlock();
            }
            return true;
        }
        if (word == "PROFILE" || word == "COMPONENT" || word == "META" || word == "UNIT" || word == "IMPORT")
        {
            m_place = std::min(m_text.find('\n', m_place), m_text.size());
            return true;
        }
        if (!IsName(word))
        {
            return false;
        }
        const size_t before = m_place;
        Take();
        const bool isNode = Peek() == "{";
        m_place = before;
        if (isNode)
        {
            parent.nodes.push_back(ReadNode(depth));
        }
        return isNode;
    }

    Pointer ReadNode(int depth)
    {
        Require(depth < kDeepest);
        std::string_view name;
        std::string_view kind = Take();
        if (kind == "USE")
        {
            const auto found = m_names.find(Take());
            return found != m_names.end() ? found->second : nullptr;
        }
        if (kind == "DEF")
        {
            name = Take();
            kind = Take();
        }
        auto node = std::make_shared<Node>(Node{.kind = kind});
        Require(Take() == "{");
        while (Peek() != "}" && !Peek().empty())
        {
            if (!ReadStatement(*node, depth + 1))
            {
                ReadField(*node, depth + 1);
            }
        }
        Take();
        if (!name.empty())
        {
            m_names[name] = node;
        }
        return node;
    }

    void ReadField(Node& node, int depth)
    {
        const std::string_view name = Take();
        if (!IsName(name))
        {
            return;
        }
        const std::string_view word = Peek();
        if (word == "[")
        {
            Take();
            const size_t begin = m_place;
            if (IsName(Peek()) && Peek() != "TRUE" && Peek() != "FALSE")
            {
                while (Peek() != "]" && !Peek().empty())
                {
                    if (!ReadStatement(node, depth))
                    {
                        Take();
                    }
                }
            }
            else
            {
                while (Peek() != "]" && !Peek().empty())
                {
                    Take();
                }
                node.fields[name] = m_text.substr(begin, m_place - begin);
            }
            Take();
        }
        else if (word == "TRUE" || word == "FALSE" || word == "NULL")
        {
            node.fields[name] = Take();
        }
        else if (IsName(word))
        {
            // A node, or a word as in scripts
            if (!ReadStatement(node, depth))
            {
                Take();
            }
        }
        else
        {
            const size_t begin = m_place;
            size_t end = m_place;
            while (!Peek().empty() && !IsName(Peek()) && !IsBracket(Peek()[0]))
            {
                Take();
                end = m_place;
            }
            node.fields[name] = m_text.substr(begin, end - begin);
        }
    }

    const std::string_view m_text;
    size_t m_place = 0;
    std::map<std::string_view, Pointer> m_names;
};

// The other way to write the same
Pointer ToNode(const Xml& element, std::map<std::string_view, Pointer>& names, int depth)
{
    Require(depth < kDeepest);
    const std::string_view used = element["USE"];
    if (!used.empty())
    {
        const auto found = names.find(used);
        return found != names.end() ? found->second : nullptr;
    }
    auto node = std::make_shared<Node>(Node{.kind = element.Name()});
    for (const Xml::Attribute& attribute : element.Attributes())
    {
        node->fields[attribute.name] = attribute.value;
    }
    for (const Xml& item : element.Items())
    {
        if (Pointer each = ToNode(item, names, depth + 1))
        {
            node->nodes.push_back(std::move(each));
        }
    }
    const std::string_view name = element["DEF"];
    if (!name.empty())
    {
        names[name] = node;
    }
    return node;
}

// --- Drawing -------------------------------------------------------------------------------------------------------

Placement Rotate(const std::vector<float>& rotation, bool isBack = false) noexcept
{
    Placement placement;
    if (rotation.size() < 4)
    {
        return placement;
    }
    const Point axis = WithLengthOne({rotation[0], rotation[1], rotation[2]});
    const float angle = isBack ? -rotation[3] : rotation[3];
    for (size_t i = 0; i < 3 && Dot(axis, axis) > 0; ++i)
    {
        Point unit{};
        unit[i] = 1;
        const Point side = Cross(axis, unit);
        for (size_t j = 0; j < 3; ++j)
        {
            placement.to[i][j] =
                unit[j] * std::cos(angle) + side[j] * std::sin(angle) + axis[j] * axis[i] * (1 - std::cos(angle));
        }
    }
    return placement;
}

Placement Shift(const Point& way, float sign = 1) noexcept
{
    Placement placement;
    placement.to[3] = {sign * way[0], sign * way[1], sign * way[2]};
    return placement;
}

Color ToColor(const Point& shares) noexcept
{
    Color color{};
    std::ranges::transform(shares, color.begin(), [](float share) {
        return static_cast<uint8_t>((share > 0 ? std::min(share, 1.0f) : 0.0f) * 255 + 0.5f);
    });
    return color;
}

class Painter
{
public:
    void Visit(const Node& node, const Placement& parent, int depth)
    {
        constexpr int kMostVisits = 500'000;
        Require(depth < kDeepest && ++m_visits < kMostVisits);
        if (node.kind == "Shape")
        {
            Draw(node, parent);
            return;
        }
        Placement whole = parent;
        if (node.kind == "Transform")
        {
            const Point center = node.PointOr("center", {});
            const std::vector<float> tilt = node.Numbers("scaleOrientation");
            const Point size = node.PointOr("scale", {1, 1, 1});
            Placement scale;
            for (size_t axis = 0; axis < 3; ++axis)
            {
                scale.to[axis][axis] = size[axis];
            }
            whole = Shift(center, -1)
                        .Then(Rotate(tilt, true))
                        .Then(scale)
                        .Then(Rotate(tilt))
                        .Then(Rotate(node.Numbers("rotation")))
                        .Then(Shift(center))
                        .Then(Shift(node.PointOr("translation", {})))
                        .Then(parent);
        }
        if (node.kind == "Switch" || node.kind == "LOD")
        {
            // One of several. The first one is for somebody who is close.
            const float which = node.kind == "LOD" ? 0 : node.NumberOr("whichChoice", -1);
            if (which >= 0 && which < static_cast<float>(node.nodes.size()))
            {
                Visit(*node.nodes[static_cast<size_t>(which)], whole, depth + 1);
            }
            return;
        }
        for (const Pointer& each : node.nodes)
        {
            Visit(*each, whole, depth + 1);
        }
    }

    Model Finish() && { return std::move(m_builder).Finish(Model::Up::MaybeSecond); }

private:
    void Draw(const Node& shape, const Placement& placement)
    {
        Surface look{.faceColors = {{204, 204, 204}}};
        if (const Node* appearance = shape.Find("Appearance"))
        {
            for (const Pointer& material : appearance->nodes)
            {
                const bool isNew = material->kind == "PhysicalMaterial";
                if (isNew || material->kind == "Material" || material->kind == "UnlitMaterial")
                {
                    look.faceColors = {
                        ToColor(material->PointOr(isNew ? "baseColor" : "diffuseColor", {0.8f, 0.8f, 0.8f}))};
                    look.opacity = 1 - material->NumberOr("transparency", 0);
                }
            }
        }
        for (const Pointer& node : shape.nodes)
        {
            if (std::optional<Surface> surface = ReadSurface(*node))
            {
                surface->opacity = look.opacity;
                if (surface->faceColors.empty())
                {
                    surface->faceColors = look.faceColors;
                }
                AddSurface(m_builder, *surface, placement);
            }
        }
    }

    static std::optional<Surface> ReadSurface(const Node& node)
    {
        const std::string_view kind = node.kind;
        if (kind == "Box")
        {
            return MakeBox(node.PointOr("size", {2, 2, 2}));
        }
        if (kind == "Sphere")
        {
            return MakeSphere(node.NumberOr("radius", 1));
        }
        if (kind == "Cylinder")
        {
            const float radius = node.NumberOr("radius", 1);
            return MakeCone(radius, radius, node.NumberOr("height", 2));
        }
        if (kind == "Cone")
        {
            return MakeCone(node.NumberOr("bottomRadius", 1), 0, node.NumberOr("height", 2));
        }
        if (kind == "ElevationGrid")
        {
            return ReadGrid(node);
        }
        if (kind == "Extrusion")
        {
            return ReadExtrusion(node);
        }
        return ReadFaces(node);
    }

    // Lists of corners. Older versions have one kind of them, and newer ones have ten.
    static std::optional<Surface> ReadFaces(const Node& node)
    {
        const Node* const places = node.Find("Coordinate") ? node.Find("Coordinate") : node.Find("CoordinateDouble");
        const std::string_view kind = node.kind;
        const bool isTriangles = kind == "TriangleSet" || kind == "IndexedTriangleSet";
        const bool isQuads = kind == "QuadSet" || kind == "IndexedQuadSet";
        const bool isStrip = kind == "TriangleStripSet" || kind == "IndexedTriangleStripSet";
        const bool isFan = kind == "TriangleFanSet" || kind == "IndexedTriangleFanSet";
        const bool isFaces = kind == "IndexedFaceSet";
        if (!places || !(isTriangles || isQuads || isStrip || isFan || isFaces))
        {
            return std::nullopt;
        }
        Surface surface{.points = places->Points("point")};
        std::vector<int> list = node.Numbers<int>(isFaces ? "coordIndex" : "index");
        if (!kind.starts_with("Indexed"))
        {
            // One after the other
            std::vector<int> counts = node.Numbers<int>(isFan ? "fanCount" : "stripCount");
            for (int i = 0; i < static_cast<int>(surface.points.size()); ++i)
            {
                list.push_back(i);
                if (!counts.empty() && --counts.front() == 0)
                {
                    counts.erase(counts.begin());
                    list.push_back(-1);
                }
            }
        }

        // Where every corner is in the list, because the colours have the same order
        std::vector<size_t> origins;
        const auto add = [&](std::initializer_list<size_t> corners) {
            for (const size_t corner : corners)
            {
                surface.corners.push_back(list[corner] < 0 ? Surface::kEnd - 1 : static_cast<uint32_t>(list[corner]));
                origins.push_back(corner);
            }
            surface.corners.push_back(Surface::kEnd);
            origins.push_back(0);
        };
        if (isTriangles || isQuads)
        {
            const size_t count = isQuads ? 4 : 3;
            for (size_t i = 0; i + count <= list.size(); i += count)
            {
                isQuads ? add({i, i + 1, i + 2, i + 3}) : add({i, i + 1, i + 2});
            }
        }
        else if (isFaces)
        {
            for (size_t i = 0; i < list.size(); ++i)
            {
                surface.corners.push_back(list[i] < 0 ? Surface::kEnd : static_cast<uint32_t>(list[i]));
                origins.push_back(i);
            }
        }
        else
        {
            for (size_t i = 0, begin = 0; i < list.size(); ++i)
            {
                begin = list[i] < 0 ? i + 1 : begin;
                if (i >= begin + 2)
                {
                    add({isFan ? begin : i - 2, i - 1, i});
                }
            }
        }
        const bool hasNormals = node.Find("Normal") != nullptr;
        constexpr float kUsualCrease = 0.6f;
        surface.crease = std::max(node.NumberOr("creaseAngle", 0), hasNormals ? kUsualCrease : 0);
        ReadColors(node, list, origins, surface);
        return surface;
    }

    static void ReadColors(const Node& node, const std::vector<int>& list, const std::vector<size_t>& origins,
                           Surface& surface)
    {
        const Node* const three = node.Find("Color");
        const Node* const four = node.Find("ColorRGBA");
        const std::vector<float> numbers = three  ? three->Numbers("color")
                                           : four ? four->Numbers("color")
                                                  : std::vector<float>();
        const size_t stride = three ? 3 : 4;
        std::vector<Color> colors(numbers.size() / stride);
        for (size_t i = 0; i < colors.size(); ++i)
        {
            colors[i] = ToColor({numbers[stride * i], numbers[stride * i + 1], numbers[stride * i + 2]});
        }
        if (colors.empty())
        {
            return;
        }
        const std::vector<int> own = node.Numbers<int>("colorIndex");
        const auto colorAt = [&](const std::vector<int>& numbersOfColors, size_t place) {
            const int number = place < numbersOfColors.size() ? numbersOfColors[place] : 0;
            return colors[std::min(static_cast<size_t>(std::max(number, 0)), colors.size() - 1)];
        };
        if (node.IsTrue("colorPerVertex", true))
        {
            std::ranges::transform(origins, std::back_inserter(surface.cornerColors),
                                   [&](size_t origin) { return colorAt(own.empty() ? list : own, origin); });
            return;
        }
        const auto faces = static_cast<size_t>(std::ranges::count(surface.corners, Surface::kEnd)) + 1;
        for (size_t face = 0; face < faces; ++face)
        {
            surface.faceColors.push_back(own.empty() ? colors[std::min(face, colors.size() - 1)] : colorAt(own, face));
        }
    }

    // --- Shapes that have a name -----------------------------------------------------------------------------------

    static constexpr uint32_t kAround = 32;

    static Surface MakeBox(const Point& size)
    {
        Surface box;
        for (int i = 0; i < 8; ++i)
        {
            box.points.push_back(
                {(i & 1 ? 0.5f : -0.5f) * size[0], (i & 2 ? 0.5f : -0.5f) * size[1], (i & 4 ? 0.5f : -0.5f) * size[2]});
        }
        constexpr uint32_t kEnd = Surface::kEnd;
        box.corners = {0, 1, 3, 2, kEnd, 4, 5, 7, 6, kEnd, 0, 1, 5, 4, kEnd,
                       2, 3, 7, 6, kEnd, 0, 2, 6, 4, kEnd, 1, 3, 7, 5, kEnd};
        return box;
    }

    // Rows of points around the second axis, with a face between four of them
    static Surface MakeRound(const std::vector<std::array<float, 2>>& rows)
    {
        Surface round{.crease = 1};
        for (const auto& [radius, height] : rows)
        {
            for (uint32_t i = 0; i < kAround; ++i)
            {
                const float angle = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / kAround;
                round.points.push_back({radius * std::sin(angle), height, radius * std::cos(angle)});
            }
        }
        for (uint32_t row = 1; row < rows.size(); ++row)
        {
            for (uint32_t i = 0; i < kAround; ++i)
            {
                const uint32_t next = (i + 1) % kAround;
                const uint32_t below = (row - 1) * kAround;
                const uint32_t above = row * kAround;
                round.corners.insert(round.corners.end(),
                                     {below + i, below + next, above + next, above + i, Surface::kEnd});
            }
        }
        return round;
    }

    static Surface MakeSphere(float radius)
    {
        constexpr int kRows = 16;
        std::vector<std::array<float, 2>> rows;
        for (int i = 0; i <= kRows; ++i)
        {
            const float angle = std::numbers::pi_v<float> * static_cast<float>(i) / kRows;
            rows.push_back({radius * std::sin(angle), -radius * std::cos(angle)});
        }
        return MakeRound(rows);
    }

    static Surface MakeCone(float bottom, float top, float height)
    {
        return MakeRound({{0, -height / 2},
                          {bottom, -height / 2},
                          {bottom, -height / 2},
                          {top, height / 2},
                          {top, height / 2},
                          {0, height / 2}});
    }

    static std::optional<Surface> ReadGrid(const Node& node)
    {
        constexpr float kLargest = 8192;
        const float columns = node.NumberOr("xDimension", 0);
        const float rows = node.NumberOr("zDimension", 0);
        const std::vector<float> heights = node.Numbers("height");
        if (!(columns >= 2 && rows >= 2 && columns <= kLargest && rows <= kLargest) || heights.size() < columns * rows)
        {
            return std::nullopt;
        }
        Surface grid{.crease = std::max(node.NumberOr("creaseAngle", 0), 0.6f)};
        const auto wide = static_cast<uint32_t>(columns);
        const auto deep = static_cast<uint32_t>(rows);
        const float right = node.NumberOr("xSpacing", 1);
        const float front = node.NumberOr("zSpacing", 1);
        std::vector<int> list;
        std::vector<size_t> origins;
        for (uint32_t row = 0; row < deep; ++row)
        {
            for (uint32_t column = 0; column < wide; ++column)
            {
                const uint32_t point = row * wide + column;
                grid.points.push_back(
                    {right * static_cast<float>(column), heights[point], front * static_cast<float>(row)});
                list.push_back(static_cast<int>(point));
                if (row > 0 && column > 0)
                {
                    for (const uint32_t corner : {point, point - 1, point - wide - 1, point - wide})
                    {
                        grid.corners.push_back(corner);
                        origins.push_back(corner);
                    }
                    grid.corners.push_back(Surface::kEnd);
                    origins.push_back(0);
                }
            }
        }
        ReadColors(node, list, origins, grid);
        return grid;
    }

    // A shape on the ground that goes along a line
    static std::optional<Surface> ReadExtrusion(const Node& node)
    {
        std::vector<float> section = node.Numbers("crossSection");
        std::vector<Point> spine = node.Points("spine");
        std::vector<float> scales = node.Numbers("scale");
        const std::vector<float> turns = node.Numbers("orientation");
        section = section.empty() ? std::vector<float>{1, 1, 1, -1, -1, -1, -1, 1, 1, 1} : section;
        spine = spine.empty() ? std::vector<Point>{{0, 0, 0}, {0, 1, 0}} : spine;
        scales = scales.size() < 2 ? std::vector<float>{1, 1} : scales;
        const size_t count = section.size() / 2;
        if (count < 2 || spine.size() < 2 || count * spine.size() > 4'000'000)
        {
            return std::nullopt;
        }
        Surface surface{.crease = node.NumberOr("creaseAngle", 0)};
        const bool isClosed = spine.front() == spine.back();
        Point last{0, 0, 1};
        for (size_t i = 0; i < spine.size(); ++i)
        {
            const size_t before = i > 0 ? i - 1 : isClosed ? spine.size() - 2 : 0;
            const size_t after = i + 1 < spine.size() ? i + 1 : isClosed ? 1 : i;
            const Point up = WithLengthOne(Subtract(spine[after], spine[before]));
            Point back = WithLengthOne(Cross(Subtract(spine[after], spine[i]), Subtract(spine[before], spine[i])));
            back = Dot(back, back) > 0 ? back : last;
            back = Dot(back, last) < 0 ? Point{-back[0], -back[1], -back[2]} : back;
            last = back;
            const Point right = WithLengthOne(Cross(up, back));
            const size_t scale = std::min(i, scales.size() / 2 - 1);
            const size_t turn = std::min(i, std::max<size_t>(turns.size() / 4, 1) - 1);
            const Placement own = turns.size() >= 4 ? Rotate({turns.begin() + static_cast<ptrdiff_t>(4 * turn),
                                                              turns.begin() + static_cast<ptrdiff_t>(4 * turn + 4)})
                                                    : Placement();
            const Placement place = own.Then({{right, up, back, spine[i]}});
            for (size_t corner = 0; corner < count; ++corner)
            {
                surface.points.push_back(place.Move(
                    {scales[2 * scale] * section[2 * corner], 0, scales[2 * scale + 1] * section[2 * corner + 1]}));
            }
        }
        const auto width = static_cast<uint32_t>(count);
        for (uint32_t row = 1; row < spine.size(); ++row)
        {
            for (uint32_t i = 1; i < width; ++i)
            {
                const uint32_t point = row * width + i;
                surface.corners.insert(surface.corners.end(),
                                       {point, point - 1, point - width - 1, point - width, Surface::kEnd});
            }
        }
        for (const uint32_t begin : {0u, static_cast<uint32_t>((spine.size() - 1) * count)})
        {
            for (uint32_t i = 0; i < width && node.IsTrue(begin == 0 ? "beginCap" : "endCap", true); ++i)
            {
                surface.corners.push_back(begin + i);
            }
            surface.corners.push_back(Surface::kEnd);
        }
        return surface;
    }

    ModelBuilder m_builder;
    int m_visits = 0;
};

bool IsXml(std::string_view text) noexcept
{
    return text.find("<X3D"sv) != text.npos && text.find_first_not_of("\xef\xbb\xbf \t\r\n"sv) == text.find('<');
}

} // namespace

bool IsVrml(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text = ToText(beginning);
    return text.starts_with("#VRML V2"sv) || text.starts_with("#X3D V"sv) || IsXml(text);
}

Model ReadVrml(std::span<const uint8_t> file)
{
    const std::string_view text = ToText(file);
    Painter painter;
    if (IsXml(text.substr(0, 4096)))
    {
        const Xml root = Xml::Parse(text);
        std::map<std::string_view, Pointer> names;
        const Pointer scene = ToNode(root.Find("Scene"), names, 0);
        Require(scene != nullptr);
        painter.Visit(*scene, {}, 0);
    }
    else
    {
        painter.Visit(Parser(text).Read(), {}, 0);
    }
    return std::move(painter).Finish();
}

} // namespace lc
