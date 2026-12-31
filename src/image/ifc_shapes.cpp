#include "pch.h"

#include "image/ifc_shapes.h"
#include "image/step_file.h"

#include <algorithm>
#include <set>

namespace lc::ifc
{

using namespace std::string_view_literals;
using step::Area;
using step::Block;
using step::Facet;
using step::Frame;
using step::Plane;
using step::Solid;
using step::Vector;

namespace
{

constexpr int kDeepest = 60; // Every part that is cut off is one step.

uint8_t ToByte(double share) noexcept
{
    return static_cast<uint8_t>(std::clamp(share, 0.0, 1.0) * 255 + 0.5);
}

Solid ExtrudeAll(const Profile& profile, const Vector& way)
{
    Solid solid;
    for (const Area& area : profile.areas)
    {
        Append(solid, Extrude(area, way));
    }
    for (const Facet& line : profile.lines)
    {
        Append(solid, Extrude(std::span(line), way));
    }
    return solid;
}

void AddArea(const Area& area, Solid& solid)
{
    std::ranges::move(SplitArea(area), std::back_inserter(solid.facets));
}

} // namespace

ShapeReader::ShapeReader(File& file) : m_file(file)
{
    ReadLooks();
    ReadColorsOfFaces();
}

// --- Colours --------------------------------------------------------------------------------------------------------

std::optional<Look> ShapeReader::FindLook(uint32_t style, int depth) const
{
    const Entity entity = m_file.Find(style);
    if (entity.name.starts_with("IFCSURFACESTYLESHADING"sv) || entity.name == "IFCSURFACESTYLERENDERING"sv)
    {
        const Entity color = m_file.Find(entity.Id(0)); // IFCCOLOURRGB('name',1.,1.,1.)
        const float opacity = 1 - static_cast<float>(std::clamp(entity.Number(1), 0.0, 1.0));
        return Look{{ToByte(color.Number(1)), ToByte(color.Number(2)), ToByte(color.Number(3))}, opacity};
    }
    // Others only lead there. Those of lines and texts are something else.
    const bool isSurface = entity.name == "IFCSURFACESTYLE"sv;
    constexpr int kFurthest = 6;
    if (depth < kFurthest && (isSurface || entity.name == "IFCPRESENTATIONSTYLEASSIGNMENT"sv))
    {
        for (const uint32_t next : entity.Ids(isSurface ? 2 : 0))
        {
            if (const auto look = FindLook(next, depth + 1))
            {
                return look;
            }
        }
    }
    return std::nullopt;
}

void ShapeReader::ReadLooks()
{
    for (const step::Thing& thing : m_file.Things())
    {
        if (step::NameOf(thing.text) != "IFCSTYLEDITEM"sv)
        {
            continue;
        }
        const Entity styled = File::Read(thing.text);
        for (const uint32_t style : styled.Ids(1))
        {
            const auto look = styled.Id(0) != 0 ? FindLook(style) : std::nullopt;
            if (look)
            {
                m_looks.insert_or_assign(styled.Id(0), *look);
                break;
            }
        }
    }
}

void ShapeReader::ReadColorsOfFaces()
{
    for (const step::Thing& thing : m_file.Things())
    {
        if (step::NameOf(thing.text) != "IFCINDEXEDCOLOURMAP"sv)
        {
            continue;
        }
        const Entity map = File::Read(thing.text);
        std::vector<Model::Color> known;
        for (const Vector& color : ReadPointList(m_file, map.Id(2)))
        {
            known.push_back({ToByte(color.x), ToByte(color.y), ToByte(color.z)});
        }
        std::vector<Model::Color>& colors = m_colors[map.Id(0)];
        for (const std::string_view each : step::Split(step::Inside(map[3])))
        {
            const auto index = static_cast<size_t>(std::max(step::ToNumber(each), 1.0)) - 1;
            colors.push_back(index < known.size() ? known[index] : Model::kPlastic);
        }
    }
}

// --- Bodies ---------------------------------------------------------------------------------------------------------

std::vector<Shape> ShapeReader::Read(uint32_t id, int depth)
{
    m_file.Work(1000);
    if (depth > kDeepest || std::ranges::find(m_open, id) != m_open.end())
    {
        return {};
    }
    m_open.push_back(id);
    std::vector<Shape> shapes = ReadWithoutLook(id, m_file.Find(id), depth);
    m_open.pop_back();
    std::erase_if(shapes, [](const Shape& shape) { return shape.solid.facets.empty(); });
    if (const auto look = m_looks.find(id); look != m_looks.end())
    {
        for (Shape& shape : shapes)
        {
            shape.look = shape.look.value_or(look->second);
        }
    }
    return shapes;
}

std::vector<Shape> ShapeReader::ReadWithoutLook(uint32_t id, const Entity& item, int depth)
{
    const std::string_view name = item.name;
    std::vector<Shape> shapes;
    if (name == "IFCMAPPEDITEM"sv)
    {
        return ReadMapped(item, depth);
    }
    if (name == "IFCBOOLEANCLIPPINGRESULT"sv || name == "IFCBOOLEANRESULT"sv)
    {
        return ReadDifference(item, depth);
    }
    if (name == "IFCCSGSOLID"sv)
    {
        return Read(item.Id(0), depth + 1);
    }
    if (name.ends_with("FACESET"sv) && name != "IFCCONNECTEDFACESET"sv || name == "IFCTRIANGULATEDIRREGULARNETWORK"sv)
    {
        shapes.push_back(ReadFaceSet(id, item));
        return shapes;
    }
    Shape shape;
    if (name.starts_with("IFCEXTRUDEDAREASOLID"sv) || name.starts_with("IFCREVOLVEDAREASOLID"sv) ||
        name == "IFCSURFACEOFLINEAREXTRUSION"sv)
    {
        shape.solid = ReadPulled(item);
    }
    else if (name.starts_with("IFCSWEPTDISKSOLID"sv) || name.ends_with("SWEPTAREASOLID"sv))
    {
        shape.solid = ReadSwept(item);
    }
    else if (name == "IFCCURVEBOUNDEDPLANE"sv || name == "IFCRECTANGULARTRIMMEDSURFACE"sv)
    {
        shape.solid = ReadPlane(item);
    }
    else if (name.starts_with("IFCADVANCEDBREP"sv))
    {
        shape.solid = ReadRound(id);
    }
    else if (name.ends_with("BREP"sv) || name == "IFCFACETEDBREPWITHVOIDS"sv || name.ends_with("SURFACEMODEL"sv) ||
             name.ends_with("SHELL"sv) || name == "IFCCONNECTEDFACESET"sv)
    {
        AddFaces(id, shape.solid, 0);
    }
    else
    {
        shape.solid = ReadSimple(item);
    }
    shapes.push_back(std::move(shape));
    return shapes;
}

// The same shape can be in many places.
std::vector<Shape> ShapeReader::ReadMapped(const Entity& item, int depth)
{
    const Entity source = m_file.Find(item.Id(0));
    const auto [known, isNew] = m_mapped.try_emplace(source.Id(1));
    if (isNew)
    {
        const Entity representation = m_file.Find(source.Id(1));
        std::vector<Shape> all;
        for (const uint32_t each : representation.Ids(3))
        {
            std::ranges::move(Read(each, depth + 1), std::back_inserter(all));
        }
        known->second = std::move(all);
    }
    std::vector<Shape> shapes = known->second;
    const Frame frame = m_file.ReadOperator(item.Id(1)).After(m_file.ReadFrame(source.Id(0)));
    for (Shape& shape : shapes)
    {
        m_file.Work(10 * uint64_t{shape.solid.facets.size()});
        Move(shape.solid, frame);
    }
    return shapes;
}

std::vector<Shape> ShapeReader::ReadDifference(const Entity& item, int depth)
{
    std::vector<Shape> shapes = Read(item.Id(1), depth + 1);
    if (item[0] == ".UNION."sv)
    {
        std::ranges::move(Read(item.Id(2), depth + 1), std::back_inserter(shapes));
    }
    else if (item[0] == ".DIFFERENCE."sv)
    {
        const std::vector<Block> tools = ReadTool(item.Id(2), depth + 1);
        for (Shape& shape : shapes)
        {
            for (const Block& tool : tools)
            {
                m_file.Work(100 * uint64_t{shape.solid.facets.size() + 10 * shape.solid.blocks.size()});
                Cut(shape.solid, tool);
            }
        }
    }
    return shapes;
}

std::vector<Block> ShapeReader::ReadTool(uint32_t id, int depth)
{
    const Entity item = m_file.Find(id);
    if (!item.name.ends_with("HALFSPACE"sv) && item.name != "IFCHALFSPACESOLID"sv)
    {
        std::vector<Block> blocks;
        for (const Shape& shape : Read(id, depth))
        {
            std::ranges::move(BlocksOf(shape.solid), std::back_inserter(blocks));
        }
        return blocks;
    }
    // Everything on one side of a plane
    const Frame frame = m_file.ReadFrame(m_file.Find(item.Id(0)).Id(0));
    const Vector normal = frame.z * (item[1] == ".F."sv ? -1 : 1);
    const Plane plane = {normal, Dot(normal, frame.origin)};
    if (item.name != "IFCPOLYGONALBOUNDEDHALFSPACE"sv)
    {
        return {Block{.planes = {plane}}};
    }
    // Only as wide as this area. Its ends are not needed.
    std::vector<Block> blocks;
    Area area{.outline = ReadCurve(m_file, item.Id(3))};
    CleanUp(area.outline);
    for (Block& block : Extrude(area, {0, 0, 1}).blocks)
    {
        Move(block, m_file.ReadFrame(item.Id(2)));
        block.planes.resize(block.planes.size() - 2);
        block.planes.push_back(plane);
        block.corners.clear();
        blocks.push_back(std::move(block));
    }
    return blocks;
}

Solid ShapeReader::ReadPulled(const Entity& item)
{
    const Profile profile = ReadProfile(m_file, item.Id(0));
    Solid solid;
    if (item.name.starts_with("IFCREVOLVEDAREASOLID"sv))
    {
        const Entity axis = m_file.Find(item.Id(2)); // IFCAXIS1PLACEMENT(#1,#2)
        for (const Area& area : profile.areas)
        {
            Append(solid, Revolve(area, m_file.ReadVector(axis.Id(0)), m_file.ReadVector(axis.Id(1)),
                                  m_file.ToRadians(item.Number(3))));
        }
    }
    else
    {
        solid = ExtrudeAll(profile, Normalize(m_file.ReadVector(item.Id(2))) * item.Number(3));
    }
    Move(solid, item.Id(1) != 0 ? m_file.ReadFrame(item.Id(1)) : Frame());
    return solid;
}

Solid ShapeReader::ReadSwept(const Entity& item)
{
    Solid solid;
    if (item.name.starts_with("IFCSWEPTDISKSOLID"sv))
    {
        // Most of them are bars in concrete, which are thin.
        Facet line = ReadCurve(m_file, item.Id(0));
        const auto tail =
            std::ranges::unique(line, [](const Vector& a, const Vector& b) { return Length(a - b) == 0; });
        line.erase(tail.begin(), tail.end());
        const double radius = std::abs(item.Number(1));
        constexpr int kSides = 8;
        Area area;
        for (int i = 0; i < kSides; ++i)
        {
            const double angle = i * step::kTurn / kSides;
            area.outline.push_back({radius * std::cos(angle), radius * std::sin(angle), 0});
        }
        m_file.Work(1000 * uint64_t{line.size()});
        return Sweep(area, line, {0, 0, 1});
    }
    Facet line = ReadCurve(m_file, item.Id(2));
    const auto tail = std::ranges::unique(line, [](const Vector& a, const Vector& b) { return Length(a - b) == 0; });
    line.erase(tail.begin(), tail.end());
    const bool hasPlane = m_file.NameOf(item.Id(5)) == "IFCPLANE"sv;
    const Vector first = hasPlane ? m_file.ReadFrame(m_file.Find(item.Id(5)).Id(0)).z
                         : item.name.starts_with("IFCFIXEDREFERENCE"sv) ? m_file.ReadVector(item.Id(5))
                                                                        : Vector{0, 0, 1};
    for (const Area& area : ReadProfile(m_file, item.Id(0)).areas)
    {
        m_file.Work(100 * uint64_t{line.size()} * area.outline.size());
        Append(solid, Sweep(area, line, first));
    }
    Move(solid, item.Id(1) != 0 ? m_file.ReadFrame(item.Id(1)) : Frame());
    return solid;
}

// A box, for example. They stand on the plane of the first two axes.
Solid ShapeReader::ReadSimple(const Entity& item)
{
    const auto at = [&](size_t index) { return std::abs(item.Number(index)); };
    const auto makeRound = [&](const Facet& half) {
        return Revolve(Area{.outline = half}, Vector(), Vector{0, 1, 0}, step::kTurn);
    };
    const Frame upright = {.x = {1, 0, 0}, .y = {0, 0, 1}, .z = {0, -1, 0}}; // The second axis goes up.
    Solid solid;
    if (item.name == "IFCBLOCK"sv)
    {
        const double x = at(1);
        const double y = at(2);
        solid = Extrude(Area{.outline = {{0, 0}, {x, 0}, {x, y}, {0, y}}}, {0, 0, at(3)});
    }
    else if (item.name == "IFCRIGHTCIRCULARCYLINDER"sv)
    {
        Facet circle = MakeArc(at(2), at(2), 0, step::kTurn);
        CleanUp(circle);
        solid = Extrude(Area{.outline = std::move(circle)}, {0, 0, at(1)});
    }
    else if (item.name == "IFCRIGHTCIRCULARCONE"sv)
    {
        solid = makeRound({{0, 0}, {at(2), 0}, {0, at(1)}});
        Move(solid, upright);
    }
    else if (item.name == "IFCSPHERE"sv)
    {
        solid = makeRound(MakeArc(at(1), at(1), -step::kTurn / 4, step::kTurn / 2));
        Move(solid, upright);
    }
    else if (item.name == "IFCRECTANGULARPYRAMID"sv)
    {
        const Facet base = {{0, 0}, {at(1), 0}, {at(1), at(2)}, {0, at(2)}};
        const Vector top = {at(1) / 2, at(2) / 2, at(3)};
        for (size_t i = 0; i < base.size(); ++i)
        {
            solid.facets.push_back({base[i], base[(i + 1) % base.size()], top});
        }
        solid.facets.push_back({base.rbegin(), base.rend()});
    }
    Move(solid, item.Id(0) != 0 ? m_file.ReadFrame(item.Id(0)) : Frame());
    return solid;
}

// A part of a plane
Solid ShapeReader::ReadPlane(const Entity& item)
{
    Solid solid;
    const Entity plane = m_file.Find(item.Id(0));
    if (plane.name != "IFCPLANE"sv)
    {
        return solid;
    }
    Area area;
    if (item.name == "IFCCURVEBOUNDEDPLANE"sv)
    {
        area.outline = ReadCurve(m_file, item.Id(1));
        for (const uint32_t hole : item.Ids(2))
        {
            area.holes.push_back(ReadCurve(m_file, hole));
        }
    }
    else
    {
        const double left = item.Number(1);
        const double low = item.Number(2);
        const double right = item.Number(3);
        const double high = item.Number(4);
        area.outline = {{left, low}, {right, low}, {right, high}, {left, high}};
    }
    CleanUp(area.outline);
    AddArea(area, solid);
    Move(solid, m_file.ReadFrame(plane.Id(0)));
    return solid;
}

// --- Surfaces -------------------------------------------------------------------------------------------------------

void ShapeReader::AddFaces(uint32_t id, Solid& solid, int depth)
{
    const Entity item = m_file.Find(id);
    const bool hasFaces = item.name.ends_with("SHELL"sv) || item.name == "IFCCONNECTEDFACESET"sv;
    constexpr int kFurthest = 4;
    if (depth > kFurthest)
    {
        return;
    }
    // A body has only one of them.
    const std::vector<uint32_t> parts = item.Id(0) != 0 ? std::vector{item.Id(0)} : item.Ids(0);
    m_file.Work(1000 * uint64_t{parts.size()});
    for (const uint32_t part : parts)
    {
        hasFaces ? AddFace(m_file.Find(part), solid) : AddFaces(part, solid, depth + 1);
    }
}

void ShapeReader::AddFace(const Entity& face, Solid& solid)
{
    Area area;
    for (const uint32_t id : face.Ids(0))
    {
        const Entity bound = m_file.Find(id); // IFCFACEOUTERBOUND(#1,.T.)
        Facet corners = ReadLoop(m_file.Find(bound.Id(0)));
        CleanUp(corners);
        if (bound[1] == ".F."sv)
        {
            std::ranges::reverse(corners);
        }
        const bool isFirst = area.outline.empty();
        if (isFirst || bound.name == "IFCFACEOUTERBOUND"sv)
        {
            std::swap(area.outline, corners);
        }
        if (!corners.empty())
        {
            area.holes.push_back(std::move(corners));
        }
    }
    AddArea(area, solid);
}

Facet ShapeReader::ReadLoop(const Entity& loop)
{
    Facet corners;
    const std::vector<uint32_t> parts = loop.Ids(0);
    m_file.Work(100 * uint64_t{parts.size()});
    if (loop.name == "IFCPOLYLOOP"sv)
    {
        std::ranges::transform(parts, std::back_inserter(corners), [&](uint32_t id) { return m_file.ReadVector(id); });
        return corners;
    }
    for (const uint32_t id : parts)
    {
        const Entity oriented = m_file.Find(id); // IFCORIENTEDEDGE(*,*,#1,.T.)
        const Entity edge = m_file.Find(oriented.Id(2));
        const auto pointOf = [&](size_t index) { return m_file.ReadVector(m_file.Find(edge.Id(index)).Id(0)); };
        corners.push_back(pointOf(oriented[3] == ".F."sv ? 1 : 0));
    }
    return corners;
}

Shape ShapeReader::ReadFaceSet(uint32_t id, const Entity& set)
{
    Shape shape;
    const std::vector<Vector> points = ReadPointList(m_file, set.Id(0));
    const bool isTriangulated = set.name != "IFCPOLYGONALFACESET"sv;
    std::vector<size_t> numbers;
    for (const std::string_view each : step::Split(step::Inside(set[isTriangulated ? 4 : 3])))
    {
        numbers.push_back(static_cast<size_t>(std::max(step::ToNumber(each), 0.0)));
    }
    const auto readCorners = [&](std::string_view list) {
        Facet corners;
        for (const std::string_view each : step::Split(step::Inside(list)))
        {
            // They count from 1, and there can be another list in between.
            auto index = static_cast<size_t>(std::max(step::ToNumber(each), 0.0));
            index = !numbers.empty() && numbers[0] > 0 ? (index - 1 < numbers.size() ? numbers[index - 1] : 0) : index;
            if (index - 1 < points.size())
            {
                corners.push_back(points[index - 1]);
            }
        }
        CleanUp(corners);
        return corners;
    };
    const auto colors = m_colors.find(id);
    const auto faces = step::Split(step::Inside(set[isTriangulated ? 3 : 2]));
    m_file.Work(500 * uint64_t{faces.size()});
    for (size_t i = 0; i < faces.size(); ++i)
    {
        Area area;
        if (isTriangulated)
        {
            area.outline = readCorners(faces[i]);
        }
        else
        {
            const Entity face = m_file.Find(step::ToId(faces[i])); // IFCINDEXEDPOLYGONALFACE((1,2,3,4))
            area.outline = readCorners(face[0]);
            for (const std::string_view hole : step::Split(step::Inside(face[1])))
            {
                area.holes.push_back(readCorners(hole));
            }
        }
        AddArea(area, shape.solid);
        if (colors != m_colors.end())
        {
            const Model::Color color = i < colors->second.size() ? colors->second[i] : Model::kPlastic;
            shape.colors.resize(shape.solid.facets.size(), color);
        }
    }
    return shape;
}

// Such bodies have round faces with the same surfaces and curves as in STEP files. Only the names of all things are
// different, and nothing has a name of its own.
Solid ShapeReader::ReadRound(uint32_t id)
{
    static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
        {"IFCADVANCEDBREP", "MANIFOLD_SOLID_BREP"},
        {"IFCADVANCEDBREPWITHVOIDS", "BREP_WITH_VOIDS"},
        {"IFCCLOSEDSHELL", "CLOSED_SHELL"},
        {"IFCOPENSHELL", "OPEN_SHELL"},
        {"IFCADVANCEDFACE", "ADVANCED_FACE"},
        {"IFCFACESURFACE", "FACE_SURFACE"},
        {"IFCFACEOUTERBOUND", "FACE_OUTER_BOUND"},
        {"IFCFACEBOUND", "FACE_BOUND"},
        {"IFCEDGELOOP", "EDGE_LOOP"},
        {"IFCPOLYLOOP", "POLY_LOOP"},
        {"IFCORIENTEDEDGE", "ORIENTED_EDGE"},
        {"IFCEDGECURVE", "EDGE_CURVE"},
        {"IFCVERTEXPOINT", "VERTEX_POINT"},
        {"IFCCARTESIANPOINT", "CARTESIAN_POINT"},
        {"IFCDIRECTION", "DIRECTION"},
        {"IFCVECTOR", "VECTOR"},
        {"IFCAXIS2PLACEMENT3D", "AXIS2_PLACEMENT_3D"},
        {"IFCAXIS1PLACEMENT", "AXIS1_PLACEMENT"},
        {"IFCLINE", "LINE"},
        {"IFCPOLYLINE", "POLYLINE"},
        {"IFCCIRCLE", "CIRCLE"},
        {"IFCELLIPSE", "ELLIPSE"},
        {"IFCTRIMMEDCURVE", "TRIMMED_CURVE"},
        {"IFCBSPLINECURVEWITHKNOTS", "B_SPLINE_CURVE_WITH_KNOTS"},
        {"IFCPLANE", "PLANE"},
        {"IFCCYLINDRICALSURFACE", "CYLINDRICAL_SURFACE"},
        {"IFCSPHERICALSURFACE", "SPHERICAL_SURFACE"},
        {"IFCTOROIDALSURFACE", "TOROIDAL_SURFACE"},
        {"IFCBSPLINESURFACEWITHKNOTS", "B_SPLINE_SURFACE_WITH_KNOTS"},
    };
    std::string text;
    std::set<uint32_t> known = {id};
    std::vector<uint32_t> waiting = {id};
    while (!waiting.empty())
    {
        const uint32_t next = waiting.back();
        waiting.pop_back();
        const Entity entity = m_file.Find(next);
        const std::string_view name = entity.name;
        const std::string_view all = step::FindThing(m_file.Things(), next);
        const std::string_view values = step::Inside(all);
        const std::string number = "#" + std::to_string(next) + "=";
        m_file.Work(1000);
        if (name.starts_with("IFCRATIONALBSPLINE"sv))
        {
            // This one has several names, each with its own values.
            const bool isCurve = name == "IFCRATIONALBSPLINECURVEWITHKNOTS"sv;
            const std::string kind = isCurve ? "B_SPLINE_CURVE" : "B_SPLINE_SURFACE";
            const size_t middle = isCurve ? 5 : 7;
            const size_t end = isCurve ? 8 : 12;
            const auto join = [&](size_t from, size_t to) {
                std::string list;
                for (size_t i = from; i < to; ++i)
                {
                    list += (i > from ? "," : "") + std::string(entity[i]);
                }
                return list;
            };
            text += number + "(" + kind + "(" + join(0, middle) + ")" + kind + "_WITH_KNOTS(" + join(middle, end) +
                    ")RATIONAL_" + kind + "(" + std::string(entity[end]) + "));\n";
        }
        else if (name == "IFCSURFACEOFREVOLUTION"sv || name == "IFCSURFACEOFLINEAREXTRUSION"sv)
        {
            // The curve is in a profile, and there is no vector for its way.
            const bool isRound = name == "IFCSURFACEOFREVOLUTION"sv;
            const std::string curve = "('',#" + std::to_string(m_file.Find(entity.Id(0)).Id(2)) + ",#";
            const std::string way = std::to_string(entity.Id(2));
            const std::string vector = std::to_string(3'000'000'000 + next % 1'000'000'000);
            text += isRound ? number + "SURFACE_OF_REVOLUTION" + curve + way + ");\n"
                            : number + "SURFACE_OF_LINEAR_EXTRUSION" + curve + vector + ");\n#" + vector +
                                  "=VECTOR('',#" + way + ",1.);\n";
        }
        else if (const auto* found =
                     std::ranges::find(kNames, name, &std::pair<std::string_view, std::string_view>::first);
                 found != std::end(kNames))
        {
            text += number + std::string(found->second) + "('',";
            text.append(values);
            text += ");\n";
        }
        for (size_t place = values.find('#'); place != values.npos; place = values.find('#', place + 1))
        {
            if (const uint32_t other = step::ToId(values.substr(place)); known.insert(other).second)
            {
                waiting.push_back(other);
            }
        }
    }
    Solid solid;
    const Model model = ReadStep({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    for (const Model::Triangle& triangle : model.triangles)
    {
        Facet facet;
        for (const Model::Point& corner : triangle.corners)
        {
            facet.push_back({corner[0], corner[1], corner[2]});
        }
        solid.facets.push_back(std::move(facet));
    }
    return solid;
}

} // namespace lc::ifc
