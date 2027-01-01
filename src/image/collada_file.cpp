#include "pch.h"

#include "common/xml.h"
#include "image/collada_file.h"
#include "image/model_builder.h"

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
using Color = Model::Color;
using Point = Model::Point;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

template <typename Number>
std::vector<Number> NumbersIn(std::string_view text)
{
    std::vector<Number> numbers;
    const char* place = text.data();
    const char* const end = place + text.size();
    while (place < end)
    {
        Number number{};
        const auto [next, error] = std::from_chars(place, end, number);
        if (error == std::errc())
        {
            numbers.push_back(number);
        }
        place = error == std::errc() ? next : std::find(place, end, ' ');
        while (place < end && (*place == ' ' || *place == '\t' || *place == '\r' || *place == '\n' || *place == '+'))
        {
            ++place;
        }
    }
    return numbers;
}

size_t CountIn(std::string_view text, size_t usual) noexcept
{
    size_t count = usual;
    std::from_chars(text.data(), text.data() + text.size(), count);
    return count;
}

uint8_t ToByte(float share) noexcept
{
    return static_cast<uint8_t>((share > 0 ? std::min(share, 1.0f) : 0.0f) * 255 + 0.5f);
}

class ColladaFile
{
public:
    explicit ColladaFile(std::string_view text) : m_root(Xml::Parse(text)) { Remember(m_root); }

    Model Read()
    {
        const Xml& instance = m_root.Find("scene").Find("instance_visual_scene");
        const Xml& scene = FindThing(instance["url"]);
        const Xml& scenes = m_root.Find("library_visual_scenes");
        for (const Xml& node : (scene.IsNothing() ? scenes.Find("visual_scene") : scene).Items())
        {
            Visit(node, {}, 0);
        }
        if (m_builder.Count() == 0)
        {
            // Nobody has put them into the scene.
            for (const Xml& geometry : m_root.Find("library_geometries").Items())
            {
                Draw(geometry, {}, {});
            }
        }
        const std::string_view up = m_root.Find("asset").Find("up_axis").Text();
        return std::move(m_builder).Finish(up == "Z_UP" ? Model::Up::Third : Model::Up::Second);
    }

private:
    // The numbers of the points, normals or colours, some of which belong together
    struct Source
    {
        std::vector<float> numbers;
        size_t stride = 3;
        size_t first = 0;

        Point At(size_t index) const noexcept
        {
            const size_t place = first + index * stride;
            return index < numbers.size() && stride >= 3 && place + 3 <= numbers.size()
                       ? Point{numbers[place], numbers[place + 1], numbers[place + 2]}
                       : Point{NAN, NAN, NAN};
        }
    };
    // Triangles with the same material
    struct Part
    {
        std::string_view material;
        std::vector<Corners> triangles;
        std::vector<Corners> normals;
        std::vector<Color> colors; // or none
    };
    struct Look
    {
        Color color = Model::kPlastic;
        float opacity = 1;
    };

    void Remember(const Xml& element)
    {
        const std::string_view id = element["id"];
        if (!id.empty())
        {
            m_things.try_emplace(id, &element);
        }
        std::ranges::for_each(element.Items(), [&](const Xml& each) { Remember(each); });
    }

    // Addresses begin with a sign.
    const Xml& FindThing(std::string_view address) const noexcept
    {
        static const Xml nothing;
        address.remove_prefix(address.starts_with('#') ? 1 : 0);
        const auto found = m_things.find(address);
        return found != m_things.end() ? *found->second : nothing;
    }

    // --- The scene -------------------------------------------------------------------------------------------------

    static Placement ReadPlacement(const Xml& element)
    {
        const std::vector<float> n = NumbersIn<float>(element.Text());
        const std::string_view kind = element.Name();
        Placement placement;
        auto& to = placement.to;
        if (kind == "matrix" && n.size() == 16)
        {
            for (size_t axis = 0; axis < 4; ++axis)
            {
                to[axis] = {n[axis], n[4 + axis], n[8 + axis]};
            }
        }
        else if (kind == "translate" && n.size() == 3)
        {
            to[3] = {n[0], n[1], n[2]};
        }
        else if (kind == "scale" && n.size() == 3)
        {
            to[0][0] = n[0];
            to[1][1] = n[1];
            to[2][2] = n[2];
        }
        else if (kind == "rotate" && n.size() == 4)
        {
            const Point axis = WithLengthOne({n[0], n[1], n[2]});
            const float angle = n[3] * std::numbers::pi_v<float> / 180;
            for (size_t i = 0; i < 3 && Dot(axis, axis) > 0; ++i)
            {
                Point unit{};
                unit[i] = 1;
                const Point side = Cross(axis, unit);
                for (size_t j = 0; j < 3; ++j)
                {
                    to[i][j] = unit[j] * std::cos(angle) + side[j] * std::sin(angle) +
                               axis[j] * axis[i] * (1 - std::cos(angle));
                }
            }
        }
        return placement;
    }

    void Visit(const Xml& node, const Placement& parent, int depth)
    {
        constexpr int kDeepest = 100;
        constexpr int kMostVisits = 200'000;
        Require(depth < kDeepest && ++m_visits < kMostVisits);
        if (node.Name() != "node")
        {
            return;
        }
        // The last one comes first.
        Placement own;
        for (const Xml& element : node.Items())
        {
            own = ReadPlacement(element).Then(own);
        }
        const Placement whole = own.Then(parent);
        for (const Xml& element : node.Items())
        {
            const std::string_view kind = element.Name();
            const Xml& thing = FindThing(element["url"]);
            if (kind == "node")
            {
                Visit(element, whole, depth + 1);
            }
            else if (kind == "instance_node")
            {
                Visit(thing, whole, depth + 1);
            }
            else if (kind == "instance_geometry")
            {
                Draw(thing, whole, ReadLooks(element));
            }
            else if (kind == "instance_controller")
            {
                // It moves the parts of a body.
                const Xml& skin = thing.Find("skin");
                const std::vector<float> n = NumbersIn<float>(skin.Find("bind_shape_matrix").Text());
                Placement bind;
                for (size_t axis = 0; axis < 4 && n.size() == 16; ++axis)
                {
                    bind.to[axis] = {n[axis], n[4 + axis], n[8 + axis]};
                }
                const std::string_view source = skin.IsNothing() ? thing.Find("morph")["source"] : skin["source"];
                Draw(FindThing(source), bind.Then(whole), ReadLooks(element));
            }
        }
    }

    // --- Materials -------------------------------------------------------------------------------------------------

    // The names that a shape has for materials say nothing about them. That is only known where it is used.
    std::map<std::string_view, Look> ReadLooks(const Xml& instance)
    {
        std::map<std::string_view, Look> looks;
        for (const Xml& material : instance.Find("bind_material").Find("technique_common").Items())
        {
            looks[material["symbol"]] = ReadLook(FindThing(material["target"]));
        }
        return looks;
    }

    Look ReadLook(const Xml& material) const
    {
        Look look;
        const Xml& effect = FindThing(material.Find("instance_effect")["url"]);
        for (const Xml& shader : effect.Find("profile_COMMON").Find("technique").Items())
        {
            const Xml& diffuse = shader.Find(shader.Name() == "constant" ? "emission" : "diffuse");
            const std::vector<float> color = NumbersIn<float>(diffuse.Find("color").Text());
            if (color.size() >= 3)
            {
                look.color = {ToByte(color[0]), ToByte(color[1]), ToByte(color[2])};
            }
            // Programs do not agree whether 0 or 1 means that nothing can be seen. It never does.
            const Xml& transparent = shader.Find("transparent");
            const std::vector<float> share = NumbersIn<float>(shader.Find("transparency").Find("float").Text());
            const std::vector<float> through = NumbersIn<float>(transparent.Find("color").Text());
            const std::string_view opaque = transparent["opaque"];
            if (opaque.empty() || opaque == "A_ONE")
            {
                const float opacity = (share.empty() ? 1 : share[0]) * (through.size() >= 4 ? through[3] : 1);
                look.opacity = opacity > 0.02f && opacity < 1 ? opacity : 1;
            }
        }
        return look;
    }

    // --- Shapes ----------------------------------------------------------------------------------------------------

    Source ReadSource(const Xml& element) const
    {
        const Xml& accessor = element.Find("technique_common").Find("accessor");
        const Xml& array = FindThing(accessor["source"]);
        return {
            .numbers = NumbersIn<float>((array.IsNothing() ? element.Find("float_array") : array).Text()),
            .stride = std::clamp<size_t>(CountIn(accessor["stride"], 3), 1, 1024),
            .first = CountIn(accessor["offset"], 0),
        };
    }

    const std::vector<Part>& ReadParts(const Xml& geometry)
    {
        const auto [found, isNew] = m_parts.try_emplace(&geometry);
        const Xml& mesh = geometry.Find("mesh");
        for (const Xml& primitive : mesh.Items())
        {
            const std::string_view kind = primitive.Name();
            const bool isStrip = kind == "tristrips";
            if (!isNew ||
                (kind != "triangles" && kind != "polylist" && kind != "polygons" && kind != "trifans" && !isStrip))
            {
                continue;
            }
            Source points;
            Source normals;
            Source colors;
            std::array<size_t, 3> places{};
            size_t stride = 1;
            const auto readInput = [&](const Xml& input, size_t offset) {
                const std::string_view meaning = input["semantic"];
                const size_t which = meaning == "POSITION" ? 0 : meaning == "NORMAL" ? 1 : meaning == "COLOR" ? 2 : 3;
                if (which < 3)
                {
                    (which == 0 ? points : which == 1 ? normals : colors) = ReadSource(FindThing(input["source"]));
                    places[which] = offset;
                }
            };
            for (const Xml& input : primitive.Items())
            {
                if (input.Name() != "input")
                {
                    continue;
                }
                const size_t offset = std::min<size_t>(CountIn(input["offset"], 0), 64);
                stride = std::max(stride, offset + 1);
                readInput(input, offset);
                if (input["semantic"] == "VERTEX")
                {
                    for (const Xml& each : mesh.Find("vertices").Items())
                    {
                        readInput(each, offset);
                    }
                }
            }

            Part part{.material = primitive["material"]};
            const auto add = [&](const std::vector<size_t>& numbers, size_t first, size_t second, size_t third) {
                Corners triangle{};
                Corners directions{};
                std::array<float, 3> color{};
                size_t i = 0;
                for (const size_t corner : {first, second, third})
                {
                    const size_t begin = corner * stride;
                    if (begin + stride > numbers.size())
                    {
                        return;
                    }
                    triangle[i] = points.At(numbers[begin + places[0]]);
                    const Point normal = normals.numbers.empty() ? Point() : normals.At(numbers[begin + places[1]]);
                    directions[i] = std::isfinite(normal[0]) ? normal : Point();
                    const Point channels = colors.numbers.empty() ? Point() : colors.At(numbers[begin + places[2]]);
                    for (size_t channel = 0; channel < 3; ++channel)
                    {
                        color[channel] += channels[channel] / 3;
                    }
                    ++i;
                }
                part.triangles.push_back(triangle);
                part.normals.push_back(directions);
                if (!colors.numbers.empty())
                {
                    part.colors.push_back({ToByte(color[0]), ToByte(color[1]), ToByte(color[2])});
                }
            };
            std::vector<Point> around;
            FaceSplitter splitter;
            const auto addFace = [&](const std::vector<size_t>& numbers, size_t begin, size_t end) {
                around.clear();
                for (size_t corner = begin; corner < end; ++corner)
                {
                    around.push_back(points.At(numbers[corner * stride + places[0]]));
                }
                for (const auto& [a, b, c] : splitter.Split(around))
                {
                    add(numbers, begin + a, begin + b, begin + c);
                }
            };
            const std::vector<size_t> counts = NumbersIn<size_t>(primitive.Find("vcount").Text());
            for (const Xml& element : primitive.Items())
            {
                const Xml& list = element.Name() == "ph" ? element.Find("p") : element;
                if (list.Name() != "p")
                {
                    continue;
                }
                const std::vector<size_t> numbers = NumbersIn<size_t>(list.Text());
                const size_t corners = numbers.size() / stride;
                if (kind == "triangles")
                {
                    for (size_t i = 0; i + 3 <= corners; i += 3)
                    {
                        add(numbers, i, i + 1, i + 2);
                    }
                }
                else if (kind == "polylist")
                {
                    size_t begin = 0;
                    for (const size_t count : counts)
                    {
                        addFace(numbers, begin, std::min(begin + std::min(count, corners), corners));
                        begin += std::min(count, corners);
                    }
                }
                else if (kind == "polygons")
                {
                    addFace(numbers, 0, corners);
                }
                else
                {
                    for (size_t i = 2; i < corners; ++i)
                    {
                        add(numbers, isStrip ? i - 2 : 0, i - 1, i);
                    }
                }
            }
            found->second.push_back(std::move(part));
        }
        return found->second;
    }

    void Draw(const Xml& geometry, const Placement& placement, const std::map<std::string_view, Look>& looks)
    {
        const auto& [x, y, z, middle] = placement.to;
        const Placement directions{{Cross(y, z), Cross(z, x), Cross(x, y), {}}};
        for (const Part& part : ReadParts(geometry))
        {
            const auto found = looks.find(part.material);
            // Without a name, it is the only one.
            const Look look = found != looks.end() ? found->second : looks.size() == 1 ? looks.begin()->second : Look();
            for (size_t i = 0; i < part.triangles.size(); ++i)
            {
                Corners corners{};
                Corners normals{};
                for (size_t corner = 0; corner < 3; ++corner)
                {
                    corners[corner] = placement.Move(part.triangles[i][corner]);
                    normals[corner] = WithLengthOne(directions.Move(part.normals[i][corner]));
                }
                m_builder.Add(corners, i < part.colors.size() ? part.colors[i] : look.color, look.opacity, normals);
            }
        }
    }

    const Xml m_root;
    std::map<std::string_view, const Xml*> m_things; // with a name
    std::map<const Xml*, std::vector<Part>> m_parts;
    ModelBuilder m_builder;
    int m_visits = 0;
};

} // namespace

bool IsCollada(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text = ToText(beginning);
    return text.find("<COLLADA"sv) != text.npos && text.find_first_not_of("\xef\xbb\xbf \t\r\n"sv) == text.find('<');
}

Model ReadCollada(std::span<const uint8_t> file)
{
    return ColladaFile(ToText(file)).Read();
}

} // namespace lc
