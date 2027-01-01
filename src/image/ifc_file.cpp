#include "pch.h"

#include "image/ifc_file.h"
#include "image/ifc_shapes.h"
#include "image/model_builder.h"

#include <algorithm>
#include <bit>
#include <map>
#include <unordered_map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using ifc::Entity;
using ifc::Look;
using ifc::Shape;
using step::Block;
using step::Facet;
using step::Frame;
using step::Vector;

// What something looks like if nobody has said so
constexpr std::pair<std::string_view, Look> kUsualLooks[] = {
    {"IFCWALL", {{226, 221, 209}}},        {"IFCWINDOW", {{150, 195, 220}, 0.45f}}, {"IFCDOOR", {{164, 118, 76}}},
    {"IFCROOF", {{178, 96, 74}}},          {"IFCSLAB", {{196, 194, 188}}},          {"IFCCOVERING", {{222, 214, 198}}},
    {"IFCCURTAINWALL", {{170, 196, 212}}}, {"IFCPLATE", {{170, 188, 200}}},         {"IFCSTAIR", {{206, 200, 190}}},
    {"IFCRAMP", {{206, 200, 190}}},        {"IFCRAILING", {{116, 122, 130}}},       {"IFCCOLUMN", {{158, 164, 172}}},
    {"IFCBEAM", {{158, 164, 172}}},        {"IFCMEMBER", {{158, 164, 172}}},        {"IFCFOOTING", {{170, 166, 160}}},
    {"IFCPILE", {{170, 166, 160}}},        {"IFCFURNI", {{190, 150, 108}}},         {"IFCREINFORCING", {{168, 92, 62}}},
    {"IFCTENDON", {{168, 92, 62}}},        {"IFCSITE", {{150, 172, 118}}},          {"IFCGEOGRAPHIC", {{124, 160, 96}}},
    {"IFCSPACE", {{170, 200, 226}, 0.5f}},
};

class Building
{
public:
    explicit Building(std::string_view text) : m_file(text), m_shapes(m_file) {}

    Model Read()
    {
        ReadRelations();
        std::array<std::vector<uint32_t>, 3> products;
        for (const step::Thing& thing : m_file.Things())
        {
            // Most of them are points and faces, which begin with a list or another thing.
            const std::string_view values = step::Trim(thing.text.substr(thing.text.find('(') + 1));
            if (values.starts_with('(') || values.starts_with('#'))
            {
                continue;
            }
            // IFCWALL('id',#1,'name',$,$,#2,#3,'tag'), for example. What is common to all of them is at the beginning.
            const Entity product = ifc::File::Read(thing.text);
            if (m_file.NameOf(product.Id(6)).starts_with("IFCPRODUCT"sv))
            {
                products[static_cast<size_t>(OrderOf(product.name))].push_back(thing.id);
            }
        }
        AddProducts(products[0]);
        LeaveOutWhatIsFarAway();
        if (!m_parts.empty())
        {
            Box around;
            std::ranges::for_each(m_parts, [&](const Part& part) { around.Add(part.box); });
            m_around = around;
        }
        AddProducts(products[1]);
        if (m_parts.empty())
        {
            AddTypes();
        }
        if (m_parts.empty())
        {
            AddProducts(products[2]);
        }
        ModelBuilder builder;
        builder.Expect(m_triangles);
        for (const Part& part : m_parts)
        {
            std::ranges::for_each(part.surfaces, [&](const Surface& surface) { AddSurface(builder, surface); });
        }
        return std::move(builder).Finish(Model::Up::Third);
    }

private:
    struct Box
    {
        Vector least = {INFINITY, INFINITY, INFINITY};
        Vector most = {-INFINITY, -INFINITY, -INFINITY};

        void Add(const Vector& point) noexcept
        {
            least = {std::min(least.x, point.x), std::min(least.y, point.y), std::min(least.z, point.z)};
            most = {std::max(most.x, point.x), std::max(most.y, point.y), std::max(most.z, point.z)};
        }
        void Add(const Box& other) noexcept
        {
            Add(other.least);
            Add(other.most);
        }
        Vector Middle() const noexcept { return (least + most) * 0.5; }
        double Size() const noexcept { return Length(most - least); }
        double GapTo(const Box& other) const noexcept
        {
            const auto gap = [&](double Vector::* axis) {
                return std::max({least.*axis - other.most.*axis, other.least.*axis - most.*axis, 0.0});
            };
            return Length(Vector{gap(&Vector::x), gap(&Vector::y), gap(&Vector::z)});
        }
    };
    // All of one product
    struct Part
    {
        std::vector<Surface> surfaces;
        Box box;
    };
    struct HashOfPoint
    {
        size_t operator()(const Model::Point& point) const noexcept
        {
            uint64_t hash = 0;
            for (const float place : point)
            {
                hash = (hash ^ std::bit_cast<uint32_t>(place + 0.0f)) * 0x9E3779B97F4A7C15; // -0 is the same as 0.
            }
            return static_cast<size_t>(hash ^ hash >> 32);
        }
    };
    // The shapes of something in a representation
    struct Shared
    {
        size_t uses = 0; // that are left
        std::optional<std::vector<Shape>> shapes;
    };
    enum class Order : uint8_t
    {
        Usual,
        Ground,
        IfNothingElse,
    };

    static Order OrderOf(std::string_view name) noexcept
    {
        static constexpr std::string_view kOthers[] = {
            "IFCOPENING", "IFCVOIDING", "IFCSPACE",      "IFCANNOTATION", "IFCGRID",
            "IFCVIRTUAL", "IFCSPATIAL", "IFCSTRUCTURAL", "IFCEXTERNAL",   "IFCPORT",
        };
        const auto begins = [&](std::string_view beginning) { return name.starts_with(beginning); };
        return begins("IFCSITE"sv) || begins("IFCGEOGRAPHIC"sv) ? Order::Ground
               : std::ranges::any_of(kOthers, begins)           ? Order::IfNothingElse
                                                                : Order::Usual;
    }

    // --- What belongs together --------------------------------------------------------------------------------------

    void ReadRelations()
    {
        for (const step::Thing& thing : m_file.Things())
        {
            const std::string_view name = step::NameOf(thing.text);
            const bool isMaterial = name == "IFCRELASSOCIATESMATERIAL"sv;
            if (name == "IFCRELVOIDSELEMENT"sv)
            {
                const Entity relation = ifc::File::Read(thing.text);
                m_openings[relation.Id(4)].push_back(relation.Id(5));
            }
            else if (isMaterial || name == "IFCRELDEFINESBYTYPE"sv)
            {
                const Entity relation = ifc::File::Read(thing.text);
                for (const uint32_t product : relation.Ids(4))
                {
                    (isMaterial ? m_materials : m_types).insert_or_assign(product, relation.Id(5));
                }
            }
            else if (name == "IFCMATERIALDEFINITIONREPRESENTATION"sv)
            {
                const Entity definition = ifc::File::Read(thing.text);
                for (const uint32_t representation : definition.Ids(2))
                {
                    AddMaterial(definition.Id(3), m_file.Find(representation));
                }
            }
        }
    }

    void AddMaterial(uint32_t material, const Entity& representation)
    {
        for (const uint32_t item : representation.Ids(3))
        {
            for (const uint32_t style : m_file.Find(item).Ids(1))
            {
                if (const auto look = m_shapes.FindLook(style))
                {
                    m_materialLooks.try_emplace(material, *look);
                }
            }
        }
    }

    // It can have layers, each with a material.
    std::optional<Look> FindMaterialLook(uint32_t id, int depth) const
    {
        if (const auto known = m_materialLooks.find(id); known != m_materialLooks.end())
        {
            return known->second;
        }
        const std::string_view text = step::FindThing(m_file.Things(), id);
        constexpr int kFurthest = 3;
        if (depth == kFurthest || !text.starts_with("IFCMATERIAL"sv))
        {
            return std::nullopt;
        }
        for (size_t place = text.find('#'); place != text.npos; place = text.find('#', place + 1))
        {
            if (const auto look = FindMaterialLook(step::ToId(text.substr(place)), depth + 1))
            {
                return look;
            }
        }
        return std::nullopt;
    }

    Look FindUsualLook(uint32_t id, const Entity& product) const
    {
        const auto type = m_types.find(id);
        for (const uint32_t each : {id, type != m_types.end() ? type->second : 0})
        {
            const auto material = m_materials.find(each);
            const auto look = material != m_materials.end() ? FindMaterialLook(material->second, 0) : std::nullopt;
            if (look)
            {
                return *look;
            }
        }
        const std::string_view name = product[8] == ".ROOF."sv ? "IFCROOF"sv : product.name;
        const auto* const known =
            std::ranges::find_if(kUsualLooks, [&](const auto& usual) { return name.starts_with(usual.first); });
        return known != std::end(kUsualLooks) ? known->second : Look{Model::kPlastic};
    }

    // --- Places -----------------------------------------------------------------------------------------------------

    const Frame& PlaceOf(uint32_t id, int depth = 0)
    {
        const auto [known, isNew] = m_places.try_emplace(id);
        constexpr int kFurthest = 200;
        if (isNew && depth < kFurthest)
        {
            // IFCLOCALPLACEMENT(#1,#2). Along a road, the last value says the same without the road.
            const Entity place = m_file.Find(id);
            const uint32_t own = place.name == "IFCLINEARPLACEMENT"sv ? place.Id(2) : place.Id(1);
            const bool isUsual = m_file.NameOf(own).starts_with("IFCAXIS2PLACEMENT"sv);
            const Frame frame = isUsual ? m_file.ReadFrame(own) : Frame();
            known->second = place.Id(0) != 0 ? PlaceOf(place.Id(0), depth + 1).After(frame) : frame;
        }
        return known->second;
    }

    // --- Products ---------------------------------------------------------------------------------------------------

    // There can also be simpler drawings of the same thing, such as its axis or the box around it.
    std::vector<uint32_t> FindItems(const Entity& product) const
    {
        std::vector<uint32_t> items;
        const Entity shape = m_file.Find(product.Id(6)); // IFCPRODUCTDEFINITIONSHAPE($,$,(#1,#2))
        for (const bool isBody : {true, false})
        {
            for (const uint32_t id : shape.Ids(2))
            {
                // IFCSHAPEREPRESENTATION(#1,'Body','SweptSolid',(#2))
                const Entity representation = m_file.Find(id);
                const std::string_view name = representation[1];
                if ((name == "'Body'"sv) == isBody && name != "'Reference'"sv && name != "'Clearance'"sv)
                {
                    const std::vector<uint32_t> own = representation.Ids(3);
                    items.insert(items.end(), own.begin(), own.end());
                }
            }
            if (!items.empty())
            {
                break;
            }
        }
        return items;
    }

    void AddProducts(std::span<const uint32_t> products)
    {
        std::vector<std::vector<uint32_t>> items;
        for (const uint32_t id : products)
        {
            items.push_back(FindItems(m_file.Find(id)));
            std::ranges::for_each(items.back(), [&](uint32_t item) { ++m_shared[item].uses; });
        }
        constexpr size_t kEnough = 5'000'000; // The rest would not make the picture better.
        for (size_t i = 0; i < products.size() && m_triangles < kEnough; ++i)
        {
            AddProduct(products[i], items[i]);
        }
    }

    // Hundreds of beams can have the very same one, which is only read once and kept until the last of them has it.
    std::vector<Shape> ReadShared(uint32_t item)
    {
        Shared& shared = m_shared[item];
        if (!shared.shapes)
        {
            shared.shapes = m_shapes.Read(item);
        }
        if (--shared.uses == 0)
        {
            return std::move(m_shared.extract(item).mapped().shapes).value();
        }
        for (const Shape& shape : *shared.shapes)
        {
            m_file.Work(10 * uint64_t{shape.solid.facets.size()});
        }
        return *shared.shapes;
    }

    void AddProduct(uint32_t id, std::span<const uint32_t> items)
    {
        const Entity product = m_file.Find(id);
        std::vector<Shape> shapes;
        for (const uint32_t item : items)
        {
            std::ranges::move(ReadShared(item), std::back_inserter(shapes));
        }
        if (shapes.empty())
        {
            return;
        }
        const Frame place = PlaceOf(product.Id(5));
        std::ranges::for_each(shapes, [&](Shape& shape) { Move(shape.solid, place); });
        const auto openings = m_openings.find(id);
        for (const uint32_t opening : openings != m_openings.end() ? openings->second : std::vector<uint32_t>())
        {
            CutOpening(opening, shapes);
        }
        if (m_around && OrderOf(product.name) == Order::Ground)
        {
            CutGround(shapes);
        }
        AddPart(shapes, FindUsualLook(id, product));
    }

    // Around a building, there can be a whole valley. It is only seen close to the building.
    void CutGround(std::vector<Shape>& shapes) const
    {
        const Vector size = m_around->most - m_around->least;
        const double more = 0.4 * std::max(size.x, size.y);
        const Vector least = m_around->least + *m_middle - Vector{more, more, 0};
        const Vector most = m_around->most + *m_middle + Vector{more, more, 0};
        const std::array<step::Plane, 4> sides = {{
            {{1, 0, 0}, least.x},
            {{0, 1, 0}, least.y},
            {{-1, 0, 0}, -most.x},
            {{0, -1, 0}, -most.y},
        }};
        for (Shape& shape : shapes)
        {
            // Faces cannot be told apart any more once they are cut.
            for (size_t i = 0; i < sides.size() && shape.colors.empty(); ++i)
            {
                Cut(shape.solid, Block{.planes = {sides[i]}});
            }
        }
    }

    void AddPart(std::span<const Shape> shapes, const Look& usual)
    {
        Part part;
        for (const Shape& shape : shapes)
        {
            AddShape(shape, shape.look.value_or(usual), part);
        }
        if (!part.surfaces.empty())
        {
            m_parts.push_back(std::move(part));
        }
    }

    // A library has no products, but describes them. They stand next to each other.
    void AddTypes()
    {
        for (const step::Thing& thing : m_file.Things())
        {
            // IFCWALLTYPE('id',#1,'name',$,$,$,(#2,#3),'tag')
            const std::string_view name = step::NameOf(thing.text);
            if (!name.ends_with("TYPE"sv) && !name.ends_with("STYLE"sv))
            {
                continue;
            }
            const Entity type = ifc::File::Read(thing.text);
            std::vector<Shape> shapes;
            for (const uint32_t id : type.Ids(6))
            {
                const Entity map = m_file.Find(id); // IFCREPRESENTATIONMAP(#1,#2)
                const std::vector<uint32_t> items =
                    map.name == "IFCREPRESENTATIONMAP"sv ? m_file.Find(map.Id(1)).Ids(3) : std::vector<uint32_t>();
                for (const uint32_t item : items)
                {
                    std::ranges::move(m_shapes.Read(item), std::back_inserter(shapes));
                }
            }
            AddPart(shapes, FindUsualLook(thing.id, type));
        }
        double most = 0;
        for (const Part& part : m_parts)
        {
            const Vector size = part.box.most - part.box.least;
            most = std::max({most, size.x, size.y});
        }
        const auto columns = static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(m_parts.size()))));
        for (size_t i = 0; i < m_parts.size(); ++i)
        {
            const Vector place = {static_cast<double>(i % columns) * 1.2 * most,
                                  static_cast<double>(i / columns) * 1.2 * most, 0};
            const Vector way = place - m_parts[i].box.least;
            for (Surface& surface : m_parts[i].surfaces)
            {
                for (Model::Point& point : surface.points)
                {
                    point = {point[0] + static_cast<float>(way.x), point[1] + static_cast<float>(way.y),
                             point[2] + static_cast<float>(way.z)};
                }
            }
        }
    }

    // Next to marks for surveyors, or to something that somebody has forgotten, the building itself would be small.
    void LeaveOutWhatIsFarAway()
    {
        double all = 0;
        std::ranges::for_each(m_parts, [&](const Part& part) { all += part.box.Size(); });
        // Begin in the middle, with as much on one side as on the other.
        const auto middleAlong = [&](double Vector::* axis) {
            std::vector<std::pair<double, double>> places;
            for (const Part& part : m_parts)
            {
                places.push_back({part.box.Middle().*axis, part.box.Size()});
            }
            std::ranges::sort(places);
            double sum = 0;
            const auto found =
                std::ranges::find_if(places, [&](const auto& place) { return 2 * (sum += place.second) >= all; });
            return found != places.end() ? found->first : 0;
        };
        if (m_parts.size() < 2)
        {
            return;
        }
        const Vector middle = {middleAlong(&Vector::x), middleAlong(&Vector::y), middleAlong(&Vector::z)};
        Box around = std::ranges::min_element(m_parts, {}, [&](const Part& part) {
                         return Length(part.box.Middle() - middle);
                     })->box;
        std::vector<bool> isClose(m_parts.size());
        double close = 0;
        constexpr int kMostRounds = 100;
        bool isNew = true;
        for (int round = 0; round < kMostRounds && isNew; ++round)
        {
            isNew = false;
            for (size_t i = 0; i < m_parts.size(); ++i)
            {
                // The marks are small.
                const Box& box = m_parts[i].box;
                const bool isMark = box.Size() < 0.15 * around.Size();
                const double most = isMark ? 0.5 * around.Size() : 1.2 * std::max(box.Size(), around.Size());
                if (!isClose[i] && box.GapTo(around) <= most)
                {
                    around.Add(box);
                    close += box.Size();
                    isClose[i] = true;
                    isNew = true;
                }
            }
        }
        if (close > 0.5 * all)
        {
            size_t index = 0;
            std::erase_if(m_parts, [&](const Part&) { return !isClose[index++]; });
        }
    }

    void CutOpening(uint32_t id, std::vector<Shape>& shapes)
    {
        const Entity opening = m_file.Find(id);
        const Frame place = PlaceOf(opening.Id(5));
        for (const uint32_t item : FindItems(opening))
        {
            for (Block& tool : m_shapes.ReadTool(item))
            {
                Move(tool, place);
                for (Shape& shape : shapes)
                {
                    if (shape.colors.empty())
                    {
                        m_file.Cut(shape.solid, tool);
                    }
                }
            }
        }
    }

    void AddShape(const Shape& shape, const Look& look, Part& part)
    {
        constexpr float kRound = 0.5f; // Larger angles between two faces are edges.
        Surface surface{.crease = kRound, .opacity = look.opacity};
        std::unordered_map<Model::Point, uint32_t, HashOfPoint> known;
        known.reserve(shape.solid.facets.size());
        for (size_t i = 0; i < shape.solid.facets.size(); ++i)
        {
            const Facet& facet = shape.solid.facets[i];
            for (const Vector& corner : facet)
            {
                // Places in the whole country need more digits than there are.
                m_middle = m_middle.value_or(corner);
                const Vector way = corner - *m_middle;
                const Model::Point point = {static_cast<float>(way.x), static_cast<float>(way.y),
                                            static_cast<float>(way.z)};
                const auto [found, isNew] = known.try_emplace(point, static_cast<uint32_t>(surface.points.size()));
                if (isNew)
                {
                    surface.points.push_back(point);
                }
                surface.corners.push_back(found->second);
                part.box.Add(way);
            }
            surface.corners.push_back(Surface::kEnd);
            surface.faceColors.push_back(i < shape.colors.size() ? shape.colors[i] : look.color);
            m_triangles += facet.size() - std::min<size_t>(facet.size(), 2);
        }
        if (!surface.points.empty())
        {
            part.surfaces.push_back(std::move(surface));
        }
    }

    ifc::File m_file;
    ifc::ShapeReader m_shapes;
    std::unordered_map<uint32_t, std::vector<uint32_t>> m_openings; // in a wall, for example
    std::unordered_map<uint32_t, Shared> m_shared;                  // by all products that are not drawn yet
    std::unordered_map<uint32_t, uint32_t> m_materials;
    std::unordered_map<uint32_t, uint32_t> m_types;
    std::unordered_map<uint32_t, Look> m_materialLooks;
    std::map<uint32_t, Frame> m_places;
    std::optional<Vector> m_middle;
    std::vector<Part> m_parts;
    std::optional<Box> m_around; // all but the ground
    size_t m_triangles = 0;
};

} // namespace

bool IsIfc(std::span<const uint8_t> beginning) noexcept
{
    // FILE_SCHEMA(('IFC4'));
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    const size_t place = text.find("FILE_SCHEMA"sv);
    return place != text.npos && text.substr(place, 40).find("'IFC"sv) != text.npos;
}

Model ReadIfc(std::span<const uint8_t> file)
{
    return Building({reinterpret_cast<const char*>(file.data()), file.size()}).Read();
}

} // namespace lc
