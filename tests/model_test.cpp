// Models for 3D printers and for the screen. The tests make them: a cube whose front is red, whose right side is green
// and whose top is blue. It has to look the same in every format.

#include "pch.h"

#include "common/json.h"
#include "image/gltf_file.h"
#include "image/previews.h"
#include "support/made_files.h"
#include "support/usd_writer.h"

#include <draco/compression/encode.h>
#include <draco/mesh/triangle_soup_mesh_builder.h>
#include <gtest/gtest.h>
#include <meshoptimizer.h>

#include <array>
#include <format>
#include <functional>

namespace lctest
{
namespace
{

using namespace std::string_literals;
using Point = std::array<float, 3>;

constexpr uint32_t kRed = 0xff0000;
constexpr uint32_t kGreen = 0x00ff00;
constexpr uint32_t kBlue = 0x0000ff;
constexpr uint32_t kWhite = 0xffffff;

struct Side
{
    std::array<Point, 4> corners; // to the left around it
    uint32_t color = 0;
};

// The third axis goes up, and the second one to the back.
const std::array<Side, 6> kCube = {{
    {{{{-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}}}, kRed},   // the front
    {{{{1, -1, -1}, {1, 1, -1}, {1, 1, 1}, {1, -1, 1}}}, kGreen},     // the right side
    {{{{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}}, kBlue},      // the top
    {{{{1, 1, -1}, {-1, 1, -1}, {-1, 1, 1}, {1, 1, 1}}}, kWhite},     // the back
    {{{{-1, 1, -1}, {-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}}}, kWhite}, // the left side
    {{{{-1, 1, -1}, {1, 1, -1}, {1, -1, -1}, {-1, -1, -1}}}, kWhite}, // the bottom
}};

// The two triangles of a side
constexpr std::array<size_t, 6> kCorners = {0, 1, 2, 0, 2, 3};

std::string Text(const Point& point)
{
    return std::format("{} {} {}", point[0], point[1], point[2]);
}

// The same, when the second axis goes up
Point Lie(const Point& point)
{
    return {point[0], point[2], -point[1]};
}

lc::Picture Draw(const std::string& file)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode(256);
}

// Which colours are there, whatever light falls on it. 0 if nothing is there.
uint32_t HueAt(const lc::Picture& picture, int x, int y)
{
    const uint8_t* const pixel = &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)];
    const int brightest = std::max({pixel[0], pixel[1], pixel[2]});
    uint32_t hue = 0;
    for (int channel = 0; channel < 3; ++channel)
    {
        hue |= pixel[channel] > brightest / 2 ? 0xffu << 8 * channel : 0;
    }
    return pixel[3] > 200 ? hue : 0;
}

// Seen from the front, from the right and from above
void ExpectCube(const std::string& file, const std::string& name)
{
    const lc::Picture picture = Draw(file);
    ASSERT_EQ(picture.width, 256) << name;
    ASSERT_EQ(picture.height, 256) << name;
    EXPECT_TRUE(picture.hasAlpha) << name;
    EXPECT_EQ(HueAt(picture, 84, 159), kRed) << name;
    EXPECT_EQ(HueAt(picture, 192, 149), kGreen) << name;
    EXPECT_EQ(HueAt(picture, 128, 60), kBlue) << name;
    EXPECT_EQ(picture.pixels[3], 0) << name; // Nothing is in the corner.
}

// --- The formats ----------------------------------------------------------------------------------------------------

std::string MakeTextStl()
{
    std::string text = "solid cube\n";
    for (const Side& side : kCube)
    {
        for (size_t i = 0; i < kCorners.size(); ++i)
        {
            text += i % 3 == 0 ? "facet normal 0 0 0\n outer loop\n" : "";
            text += "  vertex " + Text(side.corners[kCorners[i]]) + "\n";
            text += i % 3 == 2 ? " endloop\nendfacet\n" : "";
        }
    }
    return text + "endsolid cube\n";
}

std::string MakeStl()
{
    std::string file = "COLOR=\xff\xff\xff\xff";
    file.resize(80, ' ');
    file += Bytes(static_cast<uint32_t>(2 * kCube.size()));
    for (const Side& side : kCube)
    {
        const auto color = static_cast<uint16_t>((side.color >> 19 & 31) | (side.color >> 11 & 31) << 5 |
                                                 (side.color >> 3 & 31) << 10);
        for (size_t i = 0; i < kCorners.size(); ++i)
        {
            file += i % 3 == 0 ? std::string(12, '\0') : "";
            file += Bytes(side.corners[kCorners[i]]);
            // What is white says that it has the colour of everything.
            file += i % 3 == 2 ? Bytes(side.color == kWhite ? uint16_t{0x8000} : color) : "";
        }
    }
    return file;
}

std::string MakeObj()
{
    std::string text = "# a cube\nmtllib cube.mtl\no cube\n";
    for (const Side& side : kCube)
    {
        for (const Point& corner : side.corners)
        {
            text += "v " + Text(Lie(corner)) +
                    std::format(" {} {} {}\n", side.color >> 16 & 1, side.color >> 8 & 1, side.color & 1);
        }
        // Numbers below 0 count from the end, a slash is followed by something else, and a line may go on.
        text += "s off\nf -4/1/1 -3//2 \\\r\n -2/3 -1\n";
    }
    return text;
}

std::string MakePly(const std::string& format)
{
    std::string file = "ply\nformat " + format + " 1.0\ncomment a cube\nelement vertex 24\nproperty float x\n" +
                       "property float y\nproperty double z\nelement face 6\nproperty list uchar int vertex_indices\n" +
                       "property uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n";
    const bool isText = format == "ascii";
    const auto add = [&](auto number) {
        std::string bytes = Bytes(number);
        if (format == "binary_big_endian")
        {
            std::ranges::reverse(bytes);
        }
        file += isText ? std::format("{} ", number) : bytes;
    };
    for (const Side& side : kCube)
    {
        for (const auto& [x, y, z] : side.corners)
        {
            add(x);
            add(y);
            add(double{z});
            file += isText ? "\n" : "";
        }
    }
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        add(uint8_t{4});
        for (int corner = 0; corner < 4; ++corner)
        {
            add(static_cast<int>(4 * i) + corner);
        }
        for (const int shift : {16, 8, 0})
        {
            add(static_cast<uint8_t>(kCube[i].color >> shift));
        }
        file += isText ? "\n" : "";
    }
    return file;
}

// The cube is lying in one file, and another one says how it has to be turned.
std::string Make3mf()
{
    std::string mesh = "<vertices>";
    std::string triangles = "<triangles>";
    std::string colors;
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        for (const Point& corner : kCube[i].corners)
        {
            const auto [x, y, z] = Lie(corner);
            mesh += std::format(R"(<vertex x="{}" y="{}" z="{}"/>)", x, y, z);
        }
        triangles += std::format(R"(<triangle v1="{0}" v2="{1}" v3="{2}" pid="7" p1="{4}"/>)"
                                 R"(<triangle v1="{0}" v2="{2}" v3="{3}" pid="7" p1="{4}"/>)",
                                 4 * i, 4 * i + 1, 4 * i + 2, 4 * i + 3, i);
        colors += std::format(R"(<m:color color="#{:06X}FF"/>)", kCube[i].color);
    }
    const std::string cube = "<model><resources><m:colorgroup id='7'>" + colors +
                             "</m:colorgroup><object id='1' type='model'><mesh>" + mesh + "</vertices>" + triangles +
                             "</triangles></mesh></object></resources></model>";
    const std::string build = R"(<model><resources><object id="2"><components>)"
                              R"(<component p:path="/3D/Objects/cube.model" objectid="1"/></components></object>)"
                              R"(</resources><build><item objectid="2" transform="1 0 0 0 0 1 0 -1 0 5 6 7"/></build>)"
                              "</model>";
    return MakeArchive({
        {"[Content_Types].xml", "text"},
        {"3D/Objects/cube.model", cube},
        {"3D/3dmodel.model", build},
    });
}

std::string MakeGlb(std::string json, std::string numbers)
{
    json.resize((json.size() + 3) / 4 * 4, ' ');
    numbers.resize((numbers.size() + 3) / 4 * 4, '\0');
    const auto size = [](const std::string& data) { return Bytes(static_cast<uint32_t>(data.size())); };
    const std::string parts = size(json) + "JSON" + json + size(numbers) + "BIN\0"s + numbers;
    return "glTF" + Bytes(2u) + Bytes(static_cast<uint32_t>(12 + parts.size())) + parts;
}

// All numbers of the cube together, in the format of Google
std::string PackDraco()
{
    using draco::FaceIndex;
    using draco::GeometryAttribute;
    draco::TriangleSoupMeshBuilder builder;
    builder.Start(static_cast<int>(2 * kCube.size()));
    const int places = builder.AddAttribute(GeometryAttribute::POSITION, 3, draco::DT_FLOAT32);
    const int spots = builder.AddAttribute(GeometryAttribute::TEX_COORD, 2, draco::DT_FLOAT32);
    const int bones = builder.AddAttribute(GeometryAttribute::GENERIC, 4, draco::DT_UINT8);
    const int weights = builder.AddAttribute(GeometryAttribute::GENERIC, 4, draco::DT_UINT8);
    constexpr std::array<uint8_t, 4> kBones = {1, 0, 0, 0};
    constexpr std::array<uint8_t, 4> kWeights = {255, 0, 0, 0};
    for (uint32_t i = 0; i < 2 * kCube.size(); ++i)
    {
        const auto& corners = kCube[i / 2].corners;
        const size_t* const which = &kCorners[i % 2 * 3];
        builder.SetAttributeValuesForFace(places, FaceIndex(i), corners[which[0]].data(), corners[which[1]].data(),
                                          corners[which[2]].data());
        const std::array spot = {(static_cast<float>(std::min(i / 2, 3u)) + 0.5f) / 4, 0.5f};
        builder.SetPerFaceAttributeValueForFace(spots, FaceIndex(i), spot.data());
        builder.SetPerFaceAttributeValueForFace(bones, FaceIndex(i), kBones.data());
        builder.SetPerFaceAttributeValueForFace(weights, FaceIndex(i), kWeights.data());
    }
    const std::unique_ptr<draco::Mesh> mesh = builder.Finalize();
    draco::Encoder encoder;
    encoder.SetAttributeQuantization(GeometryAttribute::POSITION, 12);
    encoder.SetAttributeQuantization(GeometryAttribute::TEX_COORD, 12);
    draco::EncoderBuffer buffer;
    THROW_HR_IF(E_FAIL, !encoder.EncodeMeshToBuffer(*mesh, &buffer).ok());
    return {buffer.data(), buffer.size()};
}

// Every list of numbers on its own, and what has to be said about it
std::pair<std::string, std::string> PackMeshopt(const std::string& numbers, size_t stride, bool isList)
{
    const size_t count = numbers.size() / stride;
    std::vector<unsigned char> packed(isList ? meshopt_encodeIndexBufferBound(count, count)
                                             : meshopt_encodeVertexBufferBound(count, stride));
    std::string more;
    size_t size = 0;
    if (isList)
    {
        std::vector<unsigned int> corners;
        for (size_t i = 0; i < count; ++i)
        {
            corners.push_back(static_cast<uint8_t>(numbers[i * stride]));
        }
        size = meshopt_encodeIndexBuffer(packed.data(), packed.size(), corners.data(), count);
    }
    else if (stride == sizeof(Point))
    {
        // Every number has an exponent of its own.
        std::string filtered(numbers.size(), '\0');
        meshopt_encodeFilterExp(filtered.data(), count, stride, 15, reinterpret_cast<const float*>(numbers.data()),
                                meshopt_EncodeExpSeparate);
        size = meshopt_encodeVertexBuffer(packed.data(), packed.size(), filtered.data(), count, stride);
        more = R"(,"filter":"EXPONENTIAL")";
    }
    else
    {
        size = meshopt_encodeVertexBuffer(packed.data(), packed.size(), numbers.data(), count, stride);
    }
    return {std::string(reinterpret_cast<const char*>(packed.data()), size),
            std::format(R"("byteStride":{},"count":{},"mode":"{}"{})", stride, count,
                        isList ? "TRIANGLES" : "ATTRIBUTES", more)};
}

enum class Packing
{
    None,
    Draco,
    Meshopt,
};

// The colours are in a picture. The node, or a bone, turns the cube so that the second axis goes up.
std::string MakeGltf(bool isText, bool hasBone, Packing packing = Packing::None)
{
    const std::string picture = MakePng({kRed, kGreen, kBlue, kWhite});
    std::string places;
    std::string spots;
    std::string corners;
    std::string bones;
    std::string weights;
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        for (const Point& corner : kCube[i].corners)
        {
            places += Bytes(corner);
            spots += Bytes(std::array{(static_cast<float>(std::min<size_t>(i, 3)) + 0.5f) / 4, 0.5f});
            bones += "\1\0\0\0"s;
            weights += "\xff\0\0\0"s;
        }
        for (const size_t corner : kCorners)
        {
            corners += Bytes(static_cast<uint16_t>(4 * i + corner));
        }
    }
    std::string numbers;
    std::string views;
    const std::string together = packing == Packing::Draco ? PackDraco() : "";
    constexpr std::array<size_t, 5> kStrides = {12, 8, 2, 4, 4};
    size_t index = 0;
    for (const std::string& part : {places, spots, corners, bones, weights, picture, together})
    {
        const bool isPacked = packing == Packing::Meshopt && index < kStrides.size();
        const bool isMissing = packing == Packing::Draco && index < kStrides.size(); // It is in the last one.
        const auto [packed, about] =
            isPacked ? PackMeshopt(part, kStrides[index], index == 2) : std::pair(isMissing ? "" : part, ""s);
        const std::string where =
            std::format(R"("buffer":0,"byteOffset":{},"byteLength":{})", numbers.size(), packed.size());
        views +=
            (views.empty() ? "" : ",") +
            (isPacked
                 ? std::format(R"({{"buffer":1,"byteLength":{},"extensions":{{"EXT_meshopt_compression":{{{},{}}}}}}})",
                               part.size(), where, about)
                 : "{" + where + "}");
        numbers += packed;
        ++index;
    }
    const std::string extension =
        packing == Packing::Draco ? R"(,"extensions":{"KHR_draco_mesh_compression":{"bufferView":6,"attributes":)"s +
                                        R"({"POSITION":0,"TEXCOORD_0":1,"JOINTS_0":2,"WEIGHTS_0":3}}})"
                                  : "";
    const std::string turn = R"("rotation":[-0.70710678,0,0,0.70710678],"scale":[3,3,3],"translation":[1,2,3])";
    const std::string nodes = hasBone ? R"([{"mesh":0,"skin":0},{"children":[2]},{)" + turn + "}]"
                                      : R"([{"children":[1]},{"mesh":0,)" + turn + "}]";
    const std::string buffer =
        isText ? R"(,"uri":"data:application/octet-stream;base64,)" + EncodeBase64(numbers) + "\"" : "";
    const std::string json =
        R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0,)"s + (hasBone ? "1" : "99") + R"(]}],"nodes":)" + nodes +
        R"(,"skins":[{"joints":[1,2]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,)" +
        R"("JOINTS_0":3,"WEIGHTS_0":4},"indices":2,"material":0)" + extension + "}]}]," +
        R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],"textures":[{"source":0}],)" +
        R"("images":[{"bufferView":5,"mimeType":"image\/png"}],)" +
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":24,"type":"VEC3"},)" +
        R"({"bufferView":1,"componentType":5126,"count":24,"type":"VEC2"},)" +
        R"({"bufferView":2,"componentType":5123,"count":36,"type":"SCALAR"},)" +
        R"({"bufferView":3,"componentType":5121,"count":24,"type":"VEC4"},)" +
        R"({"bufferView":4,"componentType":5121,"count":24,"type":"VEC4","normalized":true}],)" + R"("bufferViews":[)" +
        views + R"(],"buffers":[{"byteLength":)" + std::to_string(numbers.size()) + buffer + "},{}]}";
    return isText ? json : MakeGlb(json, numbers);
}

// The scene says that its third axis goes up, and that its front looks against the second one.
std::string MakeFbx()
{
    std::string places;
    std::string corners;
    std::string looks;
    std::string materials;
    std::string connections = "C: \"OO\",2,0\nC: \"OO\",1,2\n";
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        const std::string comma = i > 0 ? "," : "";
        for (const auto& [x, y, z] : kCube[i].corners)
        {
            places += std::format("{}{},{},{}", places.empty() ? "" : ",", x, y, z);
        }
        corners += comma + std::format("{},{},{},{}", 4 * i, 4 * i + 1, 4 * i + 2, -4 * static_cast<int>(i) - 4);
        looks += comma + std::to_string(i);
        const uint32_t color = kCube[i].color;
        materials +=
            std::format("Material: {0}, \"Material::m{0}\", \"\" {{\nShadingModel: \"lambert\"\nProperties70: {{\n"
                        "P: \"DiffuseColor\", \"Color\", \"\", \"A\",{1},{2},{3}\n}}\n}}\n",
                        10 + i, color >> 16 & 1, color >> 8 & 1, color & 1);
        connections += std::format("C: \"OO\",{},2\n", 10 + i);
    }
    return "; FBX 7.4.0 project file\nFBXHeaderExtension: {\nFBXHeaderVersion: 1003\nFBXVersion: 7400\n}\n"
           "GlobalSettings: {\nVersion: 1000\nProperties70: {\n"
           "P: \"UpAxis\", \"int\", \"Integer\", \"\",2\nP: \"UpAxisSign\", \"int\", \"Integer\", \"\",1\n"
           "P: \"FrontAxis\", \"int\", \"Integer\", \"\",1\nP: \"FrontAxisSign\", \"int\", \"Integer\", \"\",-1\n"
           "P: \"CoordAxis\", \"int\", \"Integer\", \"\",0\nP: \"CoordAxisSign\", \"int\", \"Integer\", \"\",1\n"
           "}\n}\nObjects: {\nGeometry: 1, \"Geometry::cube\", \"Mesh\" {\nVertices: *72 {\na: " +
           places + "\n}\nPolygonVertexIndex: *24 {\na: " + corners +
           "\n}\nLayerElementMaterial: 0 {\nVersion: 101\nName: \"\"\nMappingInformationType: \"ByPolygon\"\n"
           "ReferenceInformationType: \"IndexToDirect\"\nMaterials: *6 {\na: " +
           looks +
           "\n}\n}\nLayer: 0 {\nVersion: 100\nLayerElement: {\nType: \"LayerElementMaterial\"\nTypedIndex: 0\n}\n}\n}\n"
           "Model: 2, \"Model::cube\", \"Mesh\" {\nVersion: 232\n}\n" +
           materials + "}\nConnections: {\n" + connections + "}\n";
}

// Puts the things of a STEP file one after the other, each with a number by which the others know it.
class StepWriter
{
public:
    std::string Add(const std::string& text)
    {
        m_text += std::format("#{} = {};\n", ++m_count, text);
        return std::format("#{}", m_count);
    }

    std::string AddPoint(const Point& point) { return Add(std::format("CARTESIAN_POINT('',({}))", List(point))); }
    std::string AddDirection(const Point& way) { return Add(std::format("DIRECTION('',({}))", List(way))); }
    std::string AddVertex(const Point& point) { return Add("VERTEX_POINT(''," + AddPoint(point) + ")"); }

    std::string AddFrame(const Point& origin, const Point& up, const Point& right)
    {
        const std::string place = AddPoint(origin);
        const std::string axis = AddDirection(up);
        return Add("AXIS2_PLACEMENT_3D(''," + place + "," + axis + "," + AddDirection(right) + ")");
    }

    // From one point to another along a curve
    std::string AddEdge(const Point& from, const Point& to, const std::string& curve)
    {
        const std::string first = AddVertex(from);
        return Add("EDGE_CURVE(''," + first + "," + AddVertex(to) + "," + curve + ",.T.)");
    }

    std::string AddLine(const Point& from, const Point& to)
    {
        const std::string way = AddDirection({to[0] - from[0], to[1] - from[1], to[2] - from[2]});
        const std::string vector = Add("VECTOR(''," + way + ",1.)");
        return AddEdge(from, to, Add("LINE(''," + AddPoint(from) + "," + vector + ")"));
    }

    // Around the third axis, beginning in the direction of the first one
    std::string AddCircle(float radius, float height)
    {
        const std::string frame = AddFrame({0, 0, height}, {0, 0, 1}, {1, 0, 0});
        const Point begin = {radius, 0, height};
        return AddEdge(begin, begin, Add(std::format("CIRCLE('',{},{})", frame, radius)));
    }

    // A minus in front of an edge means that the loop follows it backwards.
    std::string AddLoop(const std::vector<std::string>& edges)
    {
        std::string list;
        for (const std::string& edge : edges)
        {
            const bool isBackwards = edge.starts_with('-');
            list += (list.empty() ? "" : ",") + Add("ORIENTED_EDGE('',*,*," + edge.substr(isBackwards ? 1 : 0) + "," +
                                                    (isBackwards ? ".F." : ".T.") + ")");
        }
        return Add("FACE_BOUND(''," + Add("EDGE_LOOP('',(" + list + "))") + ",.T.)");
    }

    std::string AddFace(const std::string& bounds, const std::string& surface)
    {
        return Add("ADVANCED_FACE('',(" + bounds + ")," + surface + ",.T.)");
    }

    void AddColor(const std::string& thing, uint32_t color)
    {
        const std::string rgb =
            Add(std::format("COLOUR_RGB('',{}.,{}.,{}.)", color >> 16 & 1, color >> 8 & 1, color & 1));
        const std::string area = Add("FILL_AREA_STYLE('',(" + Add("FILL_AREA_STYLE_COLOUR(''," + rgb + ")") + "))");
        const std::string side = Add("SURFACE_SIDE_STYLE('',(" + Add("SURFACE_STYLE_FILL_AREA(" + area + ")") + "))");
        const std::string usage =
            Add("PRESENTATION_STYLE_ASSIGNMENT((" + Add("SURFACE_STYLE_USAGE(.BOTH.," + side + ")") + "))");
        Add("STYLED_ITEM('',(" + usage + ")," + thing + ")");
    }

    std::string AddBody(const std::string& faces)
    {
        return Add("MANIFOLD_SOLID_BREP(''," + Add("CLOSED_SHELL('',(" + faces + "))") + ")");
    }

    std::string Finish() const
    {
        return "ISO-10303-21;\nHEADER;\nFILE_NAME('it''s; a part','','','','','','');\nENDSEC;\nDATA;\n" + m_text +
               "ENDSEC;\nEND-ISO-10303-21;\n";
    }

private:
    static std::string List(const Point& point)
    {
        return std::format("{:.6f},{:.6f},{:.6f}", point[0], point[1], point[2]);
    }

    std::string m_text;
    int m_count = 0;
};

// The cube is lying, and belongs to a machine in which it stands.
std::string MakeStep()
{
    StepWriter file;
    std::string faces;
    for (const auto& [corners, color] : kCube)
    {
        std::array<Point, 4> lying{};
        std::ranges::transform(corners, lying.begin(), Lie);
        std::vector<std::string> edges;
        for (size_t i = 0; i < lying.size(); ++i)
        {
            edges.push_back(file.AddLine(lying[i], lying[(i + 1) % lying.size()]));
        }
        const auto wayTo = [&](size_t corner) {
            return Point{(lying[corner][0] - lying[0][0]) / 2, (lying[corner][1] - lying[0][1]) / 2,
                         (lying[corner][2] - lying[0][2]) / 2};
        };
        const auto [x1, y1, z1] = wayTo(1);
        const auto [x2, y2, z2] = wayTo(3);
        const Point outside = {y1 * z2 - z1 * y2, z1 * x2 - x1 * z2, x1 * y2 - y1 * x2};
        const std::string plane = file.Add("PLANE(''," + file.AddFrame(lying[0], outside, wayTo(1)) + ")");
        const std::string face = file.AddFace(file.AddLoop(edges), plane);
        file.AddColor(face, color);
        faces += (faces.empty() ? "" : ",") + face;
    }
    const std::string usual = file.AddFrame({0, 0, 0}, {0, 0, 1}, {1, 0, 0});
    const std::string standing = file.AddFrame({5, 6, 7}, {0, -1, 0}, {1, 0, 0});
    const std::string context = file.Add("REPRESENTATION_CONTEXT('','')");
    const std::string body = file.AddBody(faces);
    const std::string part =
        file.Add("ADVANCED_BREP_SHAPE_REPRESENTATION('',(" + usual + "," + body + ")," + context + ")");
    const std::string whole = file.Add("SHAPE_REPRESENTATION('',(" + standing + ")," + context + ")");
    const auto describe = [&](const std::string& shape) {
        const std::string product = file.Add("PRODUCT_DEFINITION('','',$,$)");
        file.Add("SHAPE_DEFINITION_REPRESENTATION(" + file.Add("PRODUCT_DEFINITION_SHAPE('',''," + product + ")") +
                 "," + shape + ")");
        return product;
    };
    const std::string partProduct = describe(part);
    const std::string wholeProduct = describe(whole);
    // The whole comes first here, which most programs do the other way round.
    const std::string change = file.Add("ITEM_DEFINED_TRANSFORMATION('',''," + standing + "," + usual + ")");
    const std::string relation = file.Add("(REPRESENTATION_RELATIONSHIP('',''," + whole + "," + part +
                                          ") REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION(" + change +
                                          ") SHAPE_REPRESENTATION_RELATIONSHIP())");
    const std::string usage =
        file.Add("NEXT_ASSEMBLY_USAGE_OCCURRENCE('','',''," + wholeProduct + "," + partProduct + ",$)");
    file.Add("CONTEXT_DEPENDENT_SHAPE_REPRESENTATION(" + relation + "," +
             file.Add("PRODUCT_DEFINITION_SHAPE('',''," + usage + ")") + ")");
    return file.Finish();
}

// Lines with 80 letters, as on punched cards. Either every side has edges of its own, or all of them are a body.
std::string MakeIges(bool isBody)
{
    struct Entity
    {
        int kind = 0;
        int color = 0; // the number of another one
        std::string numbers;
    };
    std::vector<Entity> entities;
    const auto add = [&](int kind, const std::string& numbers, int color = 0) {
        entities.push_back({kind, color, std::format("{},{};", kind, numbers)});
        return static_cast<int>(2 * entities.size() - 1);
    };
    const auto text = [](const Point& point) {
        return std::format("{:.1f},{:.1f},{:.1f}", point[0], point[1], point[2]);
    };
    std::string corners;
    std::string edges;
    std::vector<std::pair<int, int>> planes; // and their colours
    std::vector<std::vector<int>> lines;
    for (const Side& side : kCube)
    {
        const auto share = [&](int shift) { return (side.color >> shift & 0xff) / 2.55; };
        const int color = add(314, std::format("{:.3f},{:.3f},{:.3f}", share(16), share(8), share(0)));
        const auto& [a, b, c, d] = side.corners;
        const Point normal = {(a[0] + c[0]) / 2, (a[1] + c[1]) / 2, (a[2] + c[2]) / 2};
        const int plane = isBody ? add(190, std::format("{},{}", add(116, text(normal) + ",0"), add(123, text(normal))))
                                 : add(108, text(normal) + ",1.0D0,0");
        planes.emplace_back(plane, color);
        lines.emplace_back();
        for (size_t i = 0; i < 4; ++i)
        {
            lines.back().push_back(add(110, text(side.corners[i]) + "," + text(side.corners[(i + 1) % 4])));
            corners += "," + text(side.corners[i]);
        }
    }
    std::string faces;
    const int points = isBody ? add(502, "24" + corners) : 0;
    for (size_t i = 0; i < 24 && isBody; ++i)
    {
        const size_t next = i % 4 == 3 ? i - 3 : i + 1;
        edges += std::format(",{},{},{},{},{}", lines[i / 4][i % 4], points, i + 1, points, next + 1);
    }
    const int edgeList = isBody ? add(504, "24" + edges) : 0;
    for (size_t side = 0; side < kCube.size(); ++side)
    {
        const auto& [plane, color] = planes[side];
        if (isBody)
        {
            std::string loop = "4";
            for (size_t i = 0; i < 4; ++i)
            {
                loop += std::format(",0,{},{},1,0", edgeList, 4 * side + i + 1);
            }
            faces += std::format(",{},1", add(510, std::format("{},1,1,{}", plane, add(508, loop)), -color));
            continue;
        }
        const std::string all =
            std::format("4,{},{},{},{}", lines[side][0], lines[side][1], lines[side][2], lines[side][3]);
        const int edge = add(142, std::format("0,{},0,{},2", plane, add(102, all)));
        add(144, std::format("{},1,0,{}", plane, edge), -color);
    }
    if (isBody)
    {
        add(186, std::format("{},1,0", add(514, "6" + faces)));
    }

    std::string directory;
    std::string numbers;
    int line = 0;
    for (size_t i = 0; i < entities.size(); ++i)
    {
        const Entity& entity = entities[i];
        const int first = line + 1;
        for (size_t place = 0; place < entity.numbers.size(); place += 64)
        {
            numbers += std::format("{:<64}{:>8}P{:>7}\n", entity.numbers.substr(place, 64), 2 * i + 1, ++line);
        }
        directory += std::format("{:>8}{:>8}{:>8}{:>8}{:>8}{:>8}{:>8}{:>8}00000000D{:>7}\n", entity.kind, first, 0, 0,
                                 0, 0, 0, 0, 2 * i + 1);
        directory += std::format("{:>8}{:>8}{:>8}{:>8}{:>8}{:>8}{:>8}{:>8}{:>8}D{:>7}\n", entity.kind, 0, entity.color,
                                 line - first + 1, 0, "", "", "CUBE", 0, 2 * i + 2);
    }
    return std::format("{:<72}S{:>7}\n{:<72}G{:>7}\n", "A cube", 1, "1H,,1H;,4Hcube,8Hcube.igs;", 1) + directory +
           numbers +
           std::format("{:<72}T{:>7}\n", std::format("S{:>7}G{:>7}D{:>7}P{:>7}", 1, 1, 2 * entities.size(), line), 1);
}

// 3D Studio: pieces with a number and a length, which can have others in them
std::string MakeStudio()
{
    const auto piece = [](int kind, const std::string& content) {
        return Bytes(static_cast<uint16_t>(kind)) + Bytes(static_cast<uint32_t>(content.size() + 6)) + content;
    };
    std::string materials;
    std::string points;
    std::string faces;
    std::string groups;
    for (uint16_t i = 0; i < kCube.size(); ++i)
    {
        const uint32_t color = kCube[i].color;
        const std::string name = std::format("side {}", i) + "\0"s;
        const std::string channels = {static_cast<char>(color >> 16), static_cast<char>(color >> 8),
                                      static_cast<char>(color)};
        materials += piece(0xafff, piece(0xa000, name) + piece(0xa010, piece(0x0011, "\x40\x40\x40"s)) +
                                       piece(0xa020, piece(0x0011, channels)) + piece(0xa050, piece(0x0030, "\0\0"s)));
        for (const Point& corner : kCube[i].corners)
        {
            points += Bytes(corner[0]) + Bytes(corner[1]) + Bytes(corner[2]);
        }
        for (size_t corner = 0; corner < kCorners.size(); ++corner)
        {
            faces += Bytes(static_cast<uint16_t>(4 * i + kCorners[corner])) + (corner % 3 == 2 ? "\7\0"s : ""s);
        }
        groups += piece(0x4130, name + Bytes(uint16_t{2}) + Bytes(static_cast<uint16_t>(2 * i)) +
                                    Bytes(static_cast<uint16_t>(2 * i + 1)));
    }
    const std::string mesh = piece(0x4110, Bytes(uint16_t{24}) + points) +
                             piece(0x4120, Bytes(uint16_t{12}) + faces + groups + piece(0x4150, std::string(48, '\1')));
    return piece(0x4d4d,
                 piece(0x0002, Bytes(3u)) + piece(0x3d3d, materials + piece(0x4000, "cube\0"s + piece(0x4100, mesh))));
}

std::string MakeOff(bool isFace, const char* between = " ")
{
    std::string points;
    std::string faces;
    int count = 0;
    for (const Side& side : kCube)
    {
        const std::string color = std::format("{} {} {}", side.color >> 16, side.color >> 8 & 0xff, side.color & 0xff);
        for (const Point& corner : side.corners)
        {
            points += Text(corner) + (isFace ? "" : " " + color + " 255") + "\n";
        }
        faces += std::format("4{4}{0}{4}{1}{4}{2}{4}{3} ", count, count + 1, count + 2, count + 3, between) +
                 (isFace ? color : "") + "\n";
        count += 4;
    }
    return "# a cube\n"s + (isFace ? "OFF" : "COFF") + "\n24 6 0 # and nothing else\n\n" + points + faces;
}

std::string MakeAmf()
{
    std::string points;
    std::string volumes;
    std::string materials;
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        for (const Point& corner : kCube[i].corners)
        {
            points += std::format("<vertex><coordinates><x>{}</x><y>{}</y><z>{}</z></coordinates></vertex>", corner[0],
                                  corner[1], corner[2]);
        }
        const size_t first = 4 * i;
        volumes += std::format("<volume materialid=\"{0}\"><triangle><v1>{1}</v1><v2>{2}</v2><v3>{3}</v3></triangle>"
                               "<triangle><v1>{1}</v1><v2>{3}</v2><v3>{4}</v3></triangle></volume>",
                               i + 1, first, first + 1, first + 2, first + 3);
        const uint32_t color = kCube[i].color;
        materials += std::format("<material id=\"{}\"><color><r>{}</r><g>{}</g><b>{}</b></color></material>", i + 1,
                                 (color >> 16) / 255.0, (color >> 8 & 0xff) / 255.0, (color & 0xff) / 255.0);
    }
    return "<?xml version=\"1.0\"?>\n<amf unit=\"millimeter\"><object id=\"0\"><mesh><vertices>" + points +
           "</vertices>" + volumes + "</mesh></object>" + materials + "</amf>";
}

// A cube of cubes. It lies on its side in the file, and the scene puts it up again.
std::string MakeVoxels(bool isTurned)
{
    const auto piece = [](const std::string& kind, const std::string& content) {
        return kind + Bytes(static_cast<uint32_t>(content.size())) + Bytes(0u) + content;
    };
    constexpr int kSize = 5;
    std::string cubes;
    uint32_t count = 0;
    for (int i = 0; i < kSize * kSize * kSize; ++i)
    {
        const int x = i % kSize;
        const int y = i / kSize % kSize;
        const int z = i / kSize / kSize;
        const int color = z == kSize - 1 ? 3 : y == 0 ? 1 : x == kSize - 1 ? 2 : 4;
        const std::array<int, 3> place = isTurned ? std::array{y, z, x} : std::array{x, y, z};
        cubes += {static_cast<char>(place[0]), static_cast<char>(place[1]), static_cast<char>(place[2]),
                  static_cast<char>(color)};
        ++count;
    }
    std::string file = "VOX " + Bytes(150u) + piece("MAIN", "") + piece("SIZE", Bytes(5u) + Bytes(5u) + Bytes(5u)) +
                       piece("XYZI", Bytes(count) + cubes);
    if (isTurned)
    {
        const auto text = [](const std::string& word) { return Bytes(static_cast<uint32_t>(word.size())) + word; };
        const auto node = [&](uint32_t number, uint32_t child, const std::string& frame) {
            return piece("nTRN", Bytes(number) + Bytes(0u) + Bytes(child) + Bytes(-1) + Bytes(0) + Bytes(1u) + frame);
        };
        // The first row has its 1 in the third column, and the second one in the first.
        file += node(0, 1, Bytes(0u)) + piece("nGRP", Bytes(1u) + Bytes(0u) + Bytes(1u) + Bytes(2u)) +
                node(2, 3, Bytes(2u) + text("_r") + text("2") + text("_t") + text("7 -3 12")) +
                piece("nSHP", Bytes(3u) + Bytes(0u) + Bytes(1u) + Bytes(0u) + Bytes(0u));
    }
    return file + piece("RGBA", "\xff\0\0\xff"s + "\0\xff\0\xff"s + "\0\0\xff\xff"s + std::string(4 * 253, '\xff'));
}

// The second axis goes up, unless the file says something else.
std::string MakeCollada(bool isLying)
{
    std::string points;
    std::string shapes;
    std::string effects;
    std::string materials;
    std::string looks;
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        for (const Point& corner : kCube[i].corners)
        {
            points += Text(isLying ? Lie(corner) : corner) + " ";
        }
        const size_t first = 4 * i;
        shapes +=
            i % 2 == 0
                ? std::format("<triangles material=\"look{0}\" count=\"2\"><input semantic=\"VERTEX\" "
                              "source=\"#cube-vertices\" offset=\"0\"/><input semantic=\"TEXCOORD\" source=\"#x\" "
                              "offset=\"1\"/><p>{1} 0 {2} 1 {3} 2 {1} 0 {3} 2 {4} 3</p></triangles>",
                              i, first, first + 1, first + 2, first + 3)
                : std::format("<polylist material=\"look{0}\" count=\"1\"><input semantic=\"VERTEX\" "
                              "source=\"#cube-vertices\" offset=\"0\"/><vcount>4</vcount><p>{1} {2} {3} {4}</p>"
                              "</polylist>",
                              i, first, first + 1, first + 2, first + 3);
        const uint32_t color = kCube[i].color;
        effects += std::format("<effect id=\"effect{}\"><profile_COMMON><technique><phong><diffuse><color>{} {} {} 1"
                               "</color></diffuse></phong></technique></profile_COMMON></effect>",
                               i, (color >> 16) / 255.0, (color >> 8 & 0xff) / 255.0, (color & 0xff) / 255.0);
        materials += std::format("<material id=\"material{0}\"><instance_effect url=\"#effect{0}\"/></material>", i);
        looks += std::format("<instance_material symbol=\"look{0}\" target=\"#material{0}\"/>", i);
    }
    // Two movements that undo each other
    return "<?xml version=\"1.0\"?>\n<COLLADA version=\"1.4.1\"><asset>"s + (isLying ? "" : "<up_axis>Z_UP</up_axis>") +
           "</asset><library_effects>" + effects + "</library_effects><library_materials>" + materials +
           "</library_materials><library_geometries><geometry id=\"cube\"><mesh><source id=\"places\"><float_array "
           "id=\"array\" count=\"72\">" +
           points +
           "</float_array><technique_common><accessor source=\"#array\" count=\"24\" stride=\"3\"/></technique_common>"
           "</source><vertices id=\"cube-vertices\"><input semantic=\"POSITION\" source=\"#places\"/></vertices>" +
           shapes +
           "</mesh></geometry></library_geometries><library_visual_scenes><visual_scene id=\"scene\"><node>"
           "<translate>5 0 0</translate><rotate>0 0 1 90</rotate><node><matrix>0 1 0 0 -1 0 0 0 0 0 1 0 0 0 0 "
           "1</matrix>"
           "<instance_geometry url=\"#cube\"><bind_material><technique_common>" +
           looks +
           "</technique_common></bind_material></instance_geometry></node></node></visual_scene></"
           "library_visual_scenes>"
           "<scene><instance_visual_scene url=\"#scene\"/></scene></COLLADA>";
}

// Here the second axis goes up as well.
std::string MakeVrml()
{
    std::string shapes = "#VRML V2.0 utf8\n# a cube\nDEF Nothing Group { }\nTransform { translation 1 2 3 "
                         "rotation 0 1 0 1.5707963 scale 2 2 2 children [ Transform { rotation 0 1 0 -1.5707963\n"
                         "children [\n";
    for (const Side& side : kCube)
    {
        shapes +=
            std::format("Shape {{ appearance Appearance {{ material Material {{ diffuseColor {} {} {} }} }}\n",
                        (side.color >> 16) / 255.0, (side.color >> 8 & 0xff) / 255.0, (side.color & 0xff) / 255.0);
        shapes += "geometry IndexedFaceSet { solid FALSE coord Coordinate { point [";
        for (const Point& corner : side.corners)
        {
            shapes += Text(Lie(corner)) + ", ";
        }
        shapes += "] } coordIndex [0, 1, 2, 3, -1] } }\n";
    }
    return shapes + "USE Nothing ] } ] }\nROUTE a.b TO c.d\n";
}

std::string MakeX3d()
{
    std::string points;
    std::string corners;
    std::string colors;
    int count = 0;
    for (const Side& side : kCube)
    {
        for (const Point& corner : side.corners)
        {
            points += Text(Lie(corner)) + ", ";
            corners += std::format("{} ", count++);
        }
        corners += "-1 ";
        colors += std::format("{} {} {} ", (side.color >> 16) / 255.0, (side.color >> 8 & 0xff) / 255.0,
                              (side.color & 0xff) / 255.0);
    }
    return "<?xml version='1.0'?>\n<!DOCTYPE X3D>\n<X3D version='3.3'><head/><Scene><Shape><IndexedFaceSet "
           "colorPerVertex='false' coordIndex='" +
           corners + "'><Coordinate point='" + points + "'/><Color color='" + colors +
           "'/></IndexedFaceSet></Shape></Scene></X3D>";
}

std::string InBrackets(const Point& point)
{
    return std::format("({}, {}, {})", point[0], point[1], point[2]);
}

// The second axis goes up here as well, and something turns the cube: its place, or a bone that moves.
std::string MakeUsda(bool hasBones)
{
    std::string points;
    std::string corners;
    std::string colors;
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        for (const Point& corner : kCube[i].corners)
        {
            points += InBrackets(corner) + ", ";
        }
        corners += std::format("{}, {}, {}, {}, ", 4 * i, 4 * i + 1, 4 * i + 2, 4 * i + 3);
        const uint32_t color = kCube[i].color;
        colors += std::format("({}, {}, {}), ", color >> 16 & 1, color >> 8 & 1, color & 1);
    }
    const std::string mesh =
        "        int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]\n        int[] faceVertexIndices = [" + corners +
        "]\n        point3f[] points = [" + points + "]\n        color3f[] primvars:displayColor = [" + colors +
        "] (\n            interpolation = \"uniform\"\n        )\n"
        "        uniform token subdivisionScheme = \"none\"\n";
    const std::string beginning =
        "#usda 1.0\n(\n    defaultPrim = \"World\"\n    doc = \"\"\"A \"cube\" (\"\"\"\n)\n\n";
    if (!hasBones)
    {
        return beginning +
               "def Xform \"World\"\n{\n    # What is first in the list comes last.\n"
               "    double3 xformOp:translate.timeSamples = {\n        0: (1, 2, 3),\n        10: (4, 5, 6),\n    }\n"
               "    quatf xformOp:orient = (0.70710678, -0.70710678, 0, 0)\n"
               "    float3 xformOp:translate:pivot = (7, 8, 9)\n    float3 xformOp:rotateXYZ = (90, 0, 90)\n"
               "    float3 xformOp:scale = (3, 3, 3)\n    float3 xformOp:rotateZYX = (90, 0, 90)\n"
               "    uniform token[] xformOpOrder = [\"xformOp:translate\", \"xformOp:translate:pivot\", "
               "\"xformOp:orient\", \"xformOp:rotateXYZ\", \"!invert!xformOp:rotateXYZ\", \"xformOp:scale\", "
               "\"!invert!xformOp:translate:pivot\"]\n\n    def Mesh \"Cube\"\n    {\n" +
               mesh +
               "    }\n\n    def Sphere \"Hidden\"\n    {\n        double radius = 100\n"
               "        token visibility = \"invisible\"\n    }\n\n    over \"Nothing\"\n    {\n"
               "        def Sphere \"Ball\"\n        {\n            double radius = 100\n        }\n    }\n}\n";
    }
    const std::string unit = "( (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1) )";
    const std::string moved = "( (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (5, 6, 7, 1) )";
    return beginning + "def SkelRoot \"World\"\n{\n    rel skel:skeleton = </World/Bones>\n" +
           "    def Skeleton \"Bones\"\n    {\n        uniform token[] joints = [\"Root\", \"Root/Arm\"]\n" +
           "        uniform matrix4d[] bindTransforms = [" + unit + ", " + moved + "]\n" +
           "        uniform matrix4d[] restTransforms = [" + unit + ", " + unit + "]\n" +
           "        rel skel:animationSource = </World/Moves>\n    }\n\n    def SkelAnimation \"Moves\"\n    {\n" +
           "        uniform token[] joints = [\"Root/Arm\", \"Root\"]\n" +
           "        float3[] translations = [(0, 0, 0), (1, 2, 3)]\n" + "        quatf[] rotations.timeSamples = {\n" +
           "            0: [(1, 0, 0, 0), (0.70710678, -0.70710678, 0, 0)],\n" +
           "            1: [(1, 0, 0, 0), (1, 0, 0, 0)],\n        }\n" +
           "        half3[] scales = [(3, 3, 3), (1, 1, 1)]\n    }\n\n    def Mesh \"Cube\"\n    {\n" + mesh +
           "        matrix4d primvars:skel:geomBindTransform = " + moved + "\n" +
           "        int[] primvars:skel:jointIndices = [1, 0] (\n            elementSize = 2\n" +
           "            interpolation = \"constant\"\n        )\n        float[] primvars:skel:jointWeights = [1, 0] "
           "(\n" +
           "            elementSize = 2\n            interpolation = \"constant\"\n        )\n    }\n}\n";
}

// Every side is a thing of its own whose colour is in a picture. Phones show such archives.
std::string MakeUsdz(bool isInOther)
{
    std::string sides;
    for (size_t i = 0; i < kCube.size(); ++i)
    {
        sides += std::format(
            "    def Mesh \"Side{}\"\n    {{\n        int[] faceVertexCounts = [4]\n"
            "        int[] faceVertexIndices = [0, 1, 2, 3]\n        point3f[] points = [{}, {}, {}, {}]\n"
            "        texCoord2f[] primvars:st = [(0, 0), ({}, 0.5)] (\n"
            "            interpolation = \"faceVarying\"\n        )\n"
            "        int[] primvars:st:indices = [1, 1, 1, 1]\n    }}\n",
            i, InBrackets(kCube[i].corners[0]), InBrackets(kCube[i].corners[1]), InBrackets(kCube[i].corners[2]),
            InBrackets(kCube[i].corners[3]), (static_cast<float>(std::min<size_t>(i, 3)) + 0.5f) / 4);
    }
    const std::string part =
        "#usda 1.0\n\ndef Xform \"Cube\"\n{\n    rel material:binding = </Cube/Look>\n" + sides +
        "    def Material \"Look\"\n    {\n        asset inputs:picture = @../pictures/colors.png@\n"
        "        token outputs:surface.connect = </Cube/Look/Surface.outputs:surface>\n\n"
        "        def Shader \"Surface\"\n        {\n            uniform token info:id = \"UsdPreviewSurface\"\n"
        "            color3f inputs:diffuseColor = (0.5, 0.5, 0.5)\n"
        "            color3f inputs:diffuseColor.connect = </Cube/Look/Picture.outputs:rgb>\n"
        "            token outputs:surface\n        }\n\n        def Shader \"Picture\"\n        {\n"
        "            uniform token info:id = \"UsdUVTexture\"\n"
        "            asset inputs:file.connect = </Cube/Look.inputs:picture>\n"
        "            float2 inputs:st.connect = </Cube/Look/Places.outputs:result>\n"
        "            float3 outputs:rgb\n        }\n\n        def Shader \"Places\"\n        {\n"
        "            uniform token info:id = \"UsdPrimvarReader_float2\"\n"
        "            string inputs:varname = \"st\"\n            float2 outputs:result\n        }\n    }\n}\n";
    const std::string root =
        "#usda 1.0\n(\n    defaultPrim = \"World\"\n    upAxis = \"Z\"\n)\n\ndef Xform \"World\" (\n"
        "    variants = {\n        string size = \"right\"\n    }\n    prepend variantSets = \"size\"\n)\n{\n"
        "    variantSet \"size\" = {\n        \"wrong\" {\n            def Sphere \"Ball\"\n            {\n"
        "                double radius = 100\n            }\n        }\n        \"right\" {\n"
        "            def \"Cube\" (\n                prepend references = @./parts/cube.usda@</Cube>\n            )\n"
        "            {\n            }\n        }\n    }\n}\n";
    const std::string archive = MakeArchive({
        {"scene.usda", root},
        {"parts/cube.usda", part},
        {"pictures/colors.png", MakePng({kRed, kGreen, kBlue, kWhite})},
    });
    const std::string other =
        "#usda 1.0\n(\n    upAxis = \"Z\"\n)\ndef \"Scene\" (\n    payload = @0/scene.usdz@\n)\n{\n}\n";
    return isInOther ? MakeArchive({{"other.usda", other}, {"0/scene.usdz", archive}}) : archive;
}

// The same with numbers instead of a text. What is copied to a place is said by a variant.
std::string MakeUsdc()
{
    std::vector<float> points;
    std::vector<float> colors;
    std::vector<int32_t> corners;
    for (const Side& side : kCube)
    {
        for (const Point& corner : side.corners)
        {
            points.insert(points.end(), corner.begin(), corner.end());
            corners.push_back(static_cast<int32_t>(corners.size()));
        }
        for (const int shift : {16, 8, 0})
        {
            colors.push_back(static_cast<float>(side.color >> shift & 1));
        }
    }
    UsdWriter file;
    const uint64_t there = UsdWriter::IsThere();
    const uint64_t cube = file.AddWord("Mesh");
    file.Add("/", {{"defaultPrim", file.AddWord("World")},
                   {"upAxis", file.AddWord("Z")},
                   {"primChildren", file.AddChildren({"Kinds", "World"})}});
    file.Add("/Kinds", {{"specifier", there + 2}, {"primChildren", file.AddChildren({"Cube"})}});
    file.Add("/Kinds/Cube", {{"specifier", there}, {"typeName", cube}});
    file.Add("/Kinds/Cube.points", {{"default", file.AddPoints(points)}});
    file.Add("/Kinds/Cube.faceVertexCounts", {{"default", file.AddIntegers({4, 4, 4, 4, 4, 4}, false)}});
    file.Add("/Kinds/Cube.faceVertexIndices", {{"default", file.AddIntegers(corners, true)}});
    file.Add("/Kinds/Cube.primvars:displayColor",
             {{"default", file.AddPoints(colors)}, {"interpolation", file.AddWord("uniform")}});
    file.Add("/World", {{"specifier", there},
                        {"typeName", file.AddWord("Xform")},
                        {"primChildren", file.AddChildren({"Copies"})},
                        {"variantSelection", file.AddChoice("look", "right")}});
    file.Add("/World/Copies", {{"specifier", there}, {"typeName", file.AddWord("PointInstancer")}});
    file.Add("/World/Copies.protoIndices", {{"default", file.AddIntegers({0}, false)}});
    file.Add("/World/Copies.positions",
             {{"timeSamples", file.AddFilm({file.AddPoints({5, 6, 7}), file.AddPoints({8, 9, 10})})}});
    file.Add("/World/{look=other}", {{"primChildren", file.AddChildren({"Ball"})}});
    file.Add("/World/{look=other}/Ball", {{"specifier", there}, {"typeName", file.AddWord("Sphere")}});
    file.Add("/World/{look=right}", {{"primChildren", file.AddChildren({"Copies"})}});
    file.Add("/World/{look=right}/Copies", {{"specifier", there + 1}});
    file.Add("/World/{look=right}/Copies.prototypes", {{"targetPaths", file.AddFirstPath("/Kinds/Cube")}});
    return file.Finish();
}

const std::vector<std::pair<std::string, std::function<std::string()>>> kFormats = {
    {"STL", MakeStl},
    {"OBJ", MakeObj},
    {"PLY as a text", [] { return MakePly("ascii"); }},
    {"PLY", [] { return MakePly("binary_little_endian"); }},
    {"PLY with the highest bytes first", [] { return MakePly("binary_big_endian"); }},
    {"3MF", Make3mf},
    {"GLB", [] { return MakeGltf(false, false); }},
    {"GLB with a bone", [] { return MakeGltf(false, true); }},
    {"glTF", [] { return MakeGltf(true, false); }},
    {"GLB packed with Draco", [] { return MakeGltf(false, true, Packing::Draco); }},
    {"GLB packed with meshoptimizer", [] { return MakeGltf(false, true, Packing::Meshopt); }},
    {"FBX", MakeFbx},
    {"STEP", MakeStep},
    {"IGES", [] { return MakeIges(false); }},
    {"IGES with a body", [] { return MakeIges(true); }},
    {"3D Studio", MakeStudio},
    {"OFF with colours of faces", [] { return MakeOff(true); }},
    {"OFF with colours of points", [] { return MakeOff(false); }},
    {"OFF with a line for every number", [] { return MakeOff(false, "\n"); }},
    {"AMF", MakeAmf},
    {"AMF in an archive", [] { return MakeArchive({{"cube.amf", MakeAmf()}}); }},
    {"MagicaVoxel", [] { return MakeVoxels(false); }},
    {"MagicaVoxel with a scene", [] { return MakeVoxels(true); }},
    {"COLLADA", [] { return MakeCollada(false); }},
    {"COLLADA for the screen", [] { return MakeCollada(true); }},
    {"VRML", MakeVrml},
    {"X3D", MakeX3d},
    {"USD as a text", [] { return MakeUsda(false); }},
    {"USD with bones", [] { return MakeUsda(true); }},
    {"USD", MakeUsdc},
    {"USD in an archive", [] { return MakeUsdz(false); }},
    {"USD in an archive in another one", [] { return MakeUsdz(true); }},
};

TEST(Model, LooksTheSameInEveryFormat)
{
    for (const auto& [name, make] : kFormats)
    {
        ExpectCube(make(), name);
    }
    // This one has no colours, so it looks like plastic.
    const lc::Picture plain = Draw(MakeTextStl());
    const lc::Picture colorful = Draw(MakeStl());
    for (size_t i = 3; i < plain.pixels.size(); i += 4)
    {
        ASSERT_EQ(plain.pixels[i], colorful.pixels[i]);
    }
    EXPECT_NE(HueAt(plain, 84, 159), 0u);
}

// Programs for construction only say how round something is. The same as triangles has to cover the same pixels.
TEST(Model, HasRoundSurfaces)
{
    constexpr float kTurn = 6.2831853f;
    using Surface = std::function<Point(float right, float up)>;
    // A surface with 100 by 100 parts, whose places go from 0 to 1
    const auto draw = [](const std::vector<Surface>& surfaces) {
        constexpr int kParts = 100;
        std::string triangles;
        uint32_t count = 0;
        for (const Surface& surface : surfaces)
        {
            for (int i = 0; i < kParts * kParts; ++i)
            {
                const auto at = [&](int right, int up) {
                    return Bytes(surface(static_cast<float>(i % kParts + right) / kParts,
                                         static_cast<float>(i / kParts + up) / kParts));
                };
                for (const int side : {0, 1})
                {
                    triangles += std::string(12, '\0') + at(0, 0) + at(1, side) + at(side == 0 ? 1 : 0, 1) + "\0\0"s;
                    ++count;
                }
            }
        }
        return Draw(std::string(80, ' ') + Bytes(count) + triangles);
    };
    const auto isAlike = [](const lc::Picture& one, const lc::Picture& other) {
        int different = 0;
        int all = 0;
        for (size_t i = 3; i < one.pixels.size(); i += 4)
        {
            different += std::abs(one.pixels[i] - other.pixels[i]) > 100 ? 1 : 0;
            all += other.pixels[i] > 100 ? 1 : 0;
        }
        EXPECT_GT(all, 5000);
        return 100 * different < all;
    };
    const auto disc = [](float radius, float height) -> Surface {
        return [=](float right, float up) {
            return Point{up * radius * std::cos(kTurn * right), up * radius * std::sin(kTurn * right), height};
        };
    };
    // Around the third axis, with a radius and a height for every place
    const auto turned = [](std::function<std::pair<float, float>(float up)> side) -> Surface {
        return [=](float right, float up) {
            const auto [radius, height] = side(up);
            return Point{radius * std::cos(kTurn * right), radius * std::sin(kTurn * right), height};
        };
    };

    for (const bool hasSeam : {false, true})
    {
        StepWriter file;
        const std::string low = file.AddCircle(1, 0);
        const std::string high = file.AddCircle(1, 2);
        const std::string frame = file.AddFrame({0, 0, 0}, {0, 0, 1}, {1, 0, 0});
        const std::string round = file.Add("CYLINDRICAL_SURFACE(''," + frame + ",1.)");
        const std::string seam = file.AddLine({1, 0, 0}, {1, 0, 2});
        const std::string sides = hasSeam ? file.AddLoop({low, seam, "-" + high, "-" + seam})
                                          : file.AddLoop({low}) + "," + file.AddLoop({"-" + high});
        const std::string top = file.Add("PLANE(''," + file.AddFrame({0, 0, 2}, {0, 0, 1}, {1, 0, 0}) + ")");
        const std::string wall = file.AddFace(sides, round);
        file.AddBody(wall + "," + file.AddFace(file.AddLoop({high}), top));
        const Surface expected = turned([](float up) { return std::pair(1.0f, 2 * up); });
        EXPECT_TRUE(isAlike(Draw(file.Finish()), draw({expected, disc(1, 2)}))) << hasSeam;
    }

    // What has no edges, and what ends in a point
    const auto drawFace = [](const std::string& surface, const std::vector<std::pair<float, float>>& circles) {
        StepWriter file;
        std::string bounds;
        for (const auto& [radius, height] : circles)
        {
            bounds += (bounds.empty() ? "" : ",") + file.AddLoop({file.AddCircle(radius, height)});
        }
        const std::string frame = file.AddFrame({0, 0, 0}, {0, 0, 1}, {1, 0, 0});
        file.AddBody(file.AddFace(
            bounds, file.Add(surface.substr(0, surface.find('#')) + frame + surface.substr(surface.find('#') + 1))));
        return Draw(file.Finish());
    };
    const auto arc = [](float middle, float radius, float from, float to) {
        return [=](float up) {
            const float angle = kTurn * (from + (to - from) * up);
            return std::pair(middle + radius * std::cos(angle), radius * std::sin(angle));
        };
    };
    EXPECT_TRUE(isAlike(drawFace("SPHERICAL_SURFACE('',#,2.)", {}), draw({turned(arc(0, 2, -0.25f, 0.25f))})));
    EXPECT_TRUE(isAlike(drawFace("SPHERICAL_SURFACE('',#,2.)", {{2.0f, 0.0f}}), draw({turned(arc(0, 2, 0, 0.25f))})));
    EXPECT_TRUE(isAlike(drawFace("TOROIDAL_SURFACE('',#,3.,1.)", {}), draw({turned(arc(3, 1, 0, 1))})));
    const Surface cone = turned([](float up) { return std::pair(2 - 2 * up, 2 * up); });
    EXPECT_TRUE(isAlike(drawFace("CONICAL_SURFACE('',#,2.,-0.7853982)", {{2.0f, 0.0f}}), draw({cone})));

    // A quarter of a pipe, which is closed in the other direction, and the same made of a circle that is turned
    for (const bool isTurned : {false, true})
    {
        StepWriter file;
        const std::string right = file.AddFrame({3, 0, 0}, {0, -1, 0}, {1, 0, 0});
        const std::string back = file.AddFrame({0, 3, 0}, {1, 0, 0}, {0, 1, 0});
        const std::string circle = file.Add("CIRCLE(''," + right + ",1.)");
        const std::string first = file.AddLoop({file.AddEdge({4, 0, 0}, {4, 0, 0}, circle)});
        const std::string last =
            file.AddLoop({file.AddEdge({0, 4, 0}, {0, 4, 0}, file.Add("CIRCLE(''," + back + ",1.)"))});
        const std::string frame = file.AddFrame({0, 0, 0}, {0, 0, 1}, {1, 0, 0});
        const std::string axis = file.AddPoint({0, 0, 0}) + "," + file.AddDirection({0, 0, 1});
        const std::string surface = isTurned ? file.Add("SURFACE_OF_REVOLUTION(''," + circle + "," +
                                                        file.Add("AXIS1_PLACEMENT(''," + axis + ")") + ")")
                                             : file.Add("TOROIDAL_SURFACE(''," + frame + ",3.,1.)");
        file.AddBody(file.AddFace(first + "," + last, surface));
        const Surface expected = [&](float along, float around) {
            const float radius = 3 + std::cos(kTurn * around);
            return Point{radius * std::cos(kTurn / 4 * along), radius * std::sin(kTurn / 4 * along),
                         std::sin(kTurn * around)};
        };
        EXPECT_TRUE(isAlike(Draw(file.Finish()), draw({expected}))) << isTurned;
    }

    // A quarter of a cylinder as a spline, which needs weights for that
    StepWriter file;
    const float weight = std::sqrt(0.5f);
    const std::array<Point, 3> corners = {{{1, 0, 0}, {1, 1, 0}, {0, 1, 0}}};
    std::string points;
    std::array<std::string, 2> rows;
    for (const auto& [x, y, z] : corners)
    {
        const std::string low = file.AddPoint({x, y, 0});
        points += (points.empty() ? "" : ",") + "("s + low + "," + file.AddPoint({x, y, 2}) + ")";
        rows[0] += (rows[0].empty() ? "" : ",") + low;
        rows[1] += (rows[1].empty() ? "" : ",") + file.AddPoint({x, y, 2});
    }
    const std::string bend = std::format("(1.,{},1.)", weight);
    const auto addArc = [&](size_t row) {
        const std::string curve = file.Add("(BOUNDED_CURVE() B_SPLINE_CURVE(2,(" + rows[row] +
                                           "),.UNSPECIFIED.,.F.,.F.) B_SPLINE_CURVE_WITH_KNOTS((3,3),(0.,1.),"
                                           ".UNSPECIFIED.) CURVE() RATIONAL_B_SPLINE_CURVE(" +
                                           "(" + bend.substr(1, bend.size() - 2) + ")) REPRESENTATION_ITEM(''))");
        const float height = 2 * static_cast<float>(row);
        return file.AddEdge({1, 0, height}, {0, 1, height}, curve);
    };
    const std::string weights = std::format("((1.,1.),({0},{0}),(1.,1.))", weight);
    const std::string surface =
        file.Add("(BOUNDED_SURFACE() B_SPLINE_SURFACE(2,1,(" + points +
                 "),.UNSPECIFIED.,.F.,.F.,.F.) "
                 "B_SPLINE_SURFACE_WITH_KNOTS((3,3),(2,2),(0.,1.),(0.,1.),.UNSPECIFIED.) RATIONAL_B_SPLINE_SURFACE(" +
                 weights + ") REPRESENTATION_ITEM('') SURFACE())");
    file.AddBody(file.AddFace(file.AddLoop({addArc(0), file.AddLine({0, 1, 0}, {0, 1, 2}), "-" + addArc(1),
                                            "-" + file.AddLine({1, 0, 0}, {1, 0, 2})}),
                              surface));
    const Surface quarter = [&](float right, float up) {
        return Point{std::cos(kTurn / 4 * right), std::sin(kTurn / 4 * right), 2 * up};
    };
    EXPECT_TRUE(isAlike(Draw(file.Finish()), draw({quarter})));
}

// Nobody should get into trouble because a file ends too early, or says something that cannot be.
TEST(Model, MayBeDamaged)
{
    const auto isHarmless = [](const std::string& file) {
        try
        {
            const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()));
            return !reader || !reader->Decode(64).pixels.empty();
        }
        catch (const wil::ResultException&)
        {
            return true;
        }
    };
    for (const auto& [name, make] : kFormats)
    {
        const std::string file = make();
        for (size_t length = 0; length < file.size(); length += 1 + file.size() / 100)
        {
            EXPECT_TRUE(isHarmless(file.substr(0, length))) << name << " with " << length;
            std::string changed = file;
            changed[length] = static_cast<char>(changed[length] ^ 0x15);
            EXPECT_TRUE(isHarmless(changed)) << name << " with another " << length;
        }
    }

    const auto draw = [](const std::string& file) { return Draw(file).width; };
    const std::string beginning = "ply\nformat binary_little_endian 1.0\nelement vertex ";
    EXPECT_THROW(draw(beginning + "18446744073709551615\nend_header\nabc"), wil::ResultException);
    EXPECT_THROW(draw(beginning + "3000000000\nproperty char x\nend_header\nabc"), wil::ResultException);
    EXPECT_THROW(draw("v 1 2 3\nv 1 2 4\nf 1 2 3\n"), wil::ResultException) << "There are only two corners.";
    const std::string endless =
        R"(<model><object id="1"><component objectid="1"/></object><item objectid="1"/></model>)";
    EXPECT_THROW(draw(MakeArchive({{"3D/3dmodel.model", endless}})), wil::ResultException);
    EXPECT_THROW(draw(MakeGlb(R"({"scenes":[{"nodes":[0]}],"nodes":[{"children":[0]}]})", "")), wil::ResultException);
}

// Some programs write "nan" if they could not calculate something, and in a damaged file there can be anything.
TEST(Model, LeavesOutWhatIsNowhere)
{
    const std::string square = "v 0 0 0\nv 2 0 0\nv 2 0 1\nv 0 0 1\nf 1 2 3\nf 1 3 4\n";
    const lc::Picture whole = Draw(square);
    for (const std::string& strange : {"nan 0 0"s, "0 inf 0"s, "0 0 -inf"s, "1e30 0 1"s})
    {
        EXPECT_EQ(Draw(square + "v " + strange + "\nf 1 2 5\n").pixels, whole.pixels) << strange;
    }
    const auto showFaces = [](const std::string& more) {
        std::string file =
            "0 SECTION 2 ENTITIES 0 3DFACE 10 0 20 0 30 0 11 2 21 0 31 0 12 2 22 0 32 1 13 0 23 0 33 1 " + more +
            "0 ENDSEC 0 EOF ";
        std::ranges::replace(file, ' ', '\n');
        return Draw(file).pixels;
    };
    EXPECT_EQ(showFaces("0 3DFACE 10 0 20 0 30 0 11 1e308 21 0 31 0 12 0 22 -1e308 32 1 "), showFaces(""));
}

// Such numbers are infinite as soon as somebody calculates with them. Nobody can say how many parts something then has.
TEST(Model, NumbersMayBeTooLarge)
{
    StepWriter file;
    const std::string frame = file.AddFrame({0, 0, 0}, {0, 0, 1}, {1, 0, 0});
    const std::string arc = file.AddEdge({2, 0, 0}, {0, 2, 0}, file.Add("CIRCLE(''," + frame + ",2.)"));
    const std::string sides =
        file.AddLoop({arc, file.AddLine({0, 2, 0}, {0, 0, 0}), file.AddLine({0, 0, 0}, {2, 0, 0})});
    file.AddBody(file.AddFace(sides, file.Add("PLANE(''," + frame + ")")));
    const std::string quarter = file.Finish();
    EXPECT_EQ(Draw(quarter).width, 256);

    const auto replace = [](std::string text, const std::string& number, const std::string& other) {
        for (size_t place = text.find(number); place != text.npos; place = text.find(number, place + other.size()))
        {
            text.replace(place, number.size(), other);
        }
        return text;
    };
    for (const auto& [least, most] :
         {std::pair("-1e308"s, "1e308"s), std::pair("0."s, "1e308"s), std::pair("1e308"s, "2."s)})
    {
        const std::string strange = replace(replace(quarter, "2.000000", most), "0.000000", least);
        EXPECT_THROW(Draw(strange), wil::ResultException) << least << " " << most;
    }
}

// Scanners often only know points, and every one of them becomes a dot.
TEST(Model, MayConsistOfPoints)
{
    const std::string scene =
        "#usda 1.0\ndef Points \"Dust\"\n{\n    point3f[] points = [(-1, 0, 0), (1, 0, 0)]\n    color3f[] "
        "primvars:displayColor = [(1, 0, 0), (0, 0, 1)] (\n        interpolation = \"vertex\"\n    )\n}\n";
    for (const std::string& points : {"v -1 0 0 1 0 0\nv 1 0 0 0 0 1\n"s, scene})
    {
        const lc::Picture picture = Draw(points);
        EXPECT_EQ(HueAt(picture, 8, 88), kRed) << points;
        EXPECT_EQ(HueAt(picture, 248, 167), kBlue) << points;
        EXPECT_EQ(HueAt(picture, 128, 128), 0u) << points;
    }
}

// A corner of a square is missing, and there is a hole in another one. The faces are the same as if they were made of
// triangles, wherever they begin.
TEST(Model, FacesCanGoInwards)
{
    const std::vector<Point> points = {{0, 0, 0}, {2, 0, 0}, {2, 0, 1}, {1, 0, 1}, {1, 0, 2}, {0, 0, 2}, {3, 0, 0},
                                       {7, 0, 0}, {7, 0, 4}, {3, 0, 4}, {4, 0, 1}, {4, 0, 3}, {6, 0, 3}, {6, 0, 1}};
    using Faces = std::vector<std::vector<int>>;
    const Faces triangles = {{0, 1, 2},  {0, 2, 3},   {0, 3, 4},  {0, 4, 5},   {6, 7, 13}, {6, 13, 10},
                             {7, 8, 12}, {7, 12, 13}, {8, 9, 11}, {8, 11, 12}, {9, 6, 10}, {9, 10, 11}};
    const Faces whole = {{2, 3, 4, 5, 0, 1}, {7, 8, 9, 6, 10, 11, 12, 13, 10, 6}};
    const auto join = [](const auto& list, const auto& toText, const std::string& between) {
        std::string text;
        for (const auto& item : list)
        {
            text += (text.empty() ? "" : between) + toText(item);
        }
        return text;
    };
    const auto cornersOf = [&](const Faces& faces, const std::string& between, const std::string& end, int first) {
        return join(
            faces,
            [&](const std::vector<int>& face) {
                return join(face, [&](int corner) { return std::to_string(corner + first); }, between);
            },
            end);
    };
    const auto sizesOf = [&](const Faces& faces, const std::string& between) {
        return join(faces, [](const std::vector<int>& face) { return std::to_string(face.size()); }, between);
    };
    const auto count = [](const Faces& faces) { return std::to_string(faces.size()); };
    const std::vector<std::pair<std::string, std::function<std::string(const Faces&)>>> formats = {
        {"OBJ",
         [&](const Faces& faces) {
             return "v " + join(points, Text, "\nv ") + "\nf " + cornersOf(faces, " ", "\nf ", 1) + "\n";
         }},
        {"PLY",
         [&](const Faces& faces) {
             std::string lines;
             for (const std::vector<int>& face : faces)
             {
                 lines += std::to_string(face.size()) + " " + cornersOf({face}, " ", "", 0) + "\n";
             }
             return "ply\nformat ascii 1.0\nelement vertex 14\nproperty float x\nproperty float y\nproperty float z\n"
                    "element face " +
                    count(faces) + "\nproperty list uchar int vertex_index\nend_header\n" + join(points, Text, "\n") +
                    "\n" + lines;
         }},
        {"COLLADA",
         [&](const Faces& faces) {
             return "<COLLADA><library_geometries><geometry id=\"a\"><mesh><source id=\"b\"><float_array>" +
                    join(points, Text, " ") +
                    "</float_array></source><polylist><input semantic=\"POSITION\" source=\"#b\"/><vcount>" +
                    sizesOf(faces, " ") + "</vcount><p>" + cornersOf(faces, " ", " ", 0) +
                    "</p></polylist></mesh></geometry></library_geometries></COLLADA>";
         }},
        {"VRML",
         [&](const Faces& faces) {
             return "#VRML V2.0 utf8\nShape { geometry IndexedFaceSet { solid FALSE coord Coordinate { point [" +
                    join(points, Text, ", ") + "] } coordIndex [" + cornersOf(faces, " ", " -1 ", 0) + "] } }";
         }},
        {"USD",
         [&](const Faces& faces) {
             return "#usda 1.0\ndef Mesh \"Sheet\"\n{\n    int[] faceVertexCounts = [" + sizesOf(faces, ", ") +
                    "]\n    int[] faceVertexIndices = [" + cornersOf(faces, ", ", ", ", 0) +
                    "]\n    point3f[] points = [" + join(points, InBrackets, ", ") + "]\n}\n";
         }},
    };
    for (const auto& [name, make] : formats)
    {
        const lc::Picture expected = Draw(make(triangles));
        const lc::Picture drawn = Draw(make(whole));
        int different = 0;
        int all = 0;
        for (size_t i = 3; i < expected.pixels.size(); i += 4)
        {
            different += std::abs(expected.pixels[i] - drawn.pixels[i]) > 32 ? 1 : 0;
            all += expected.pixels[i] > 128 ? 1 : 0;
        }
        EXPECT_GT(all, 5000) << name;
        EXPECT_LT(different, 20) << name;
    }
}

// Shapes that only have a name and a size, and what goes along a line
TEST(Model, MayConsistOfSolids)
{
    const auto draw = [](const std::string& geometry) {
        return Draw(
            "#VRML V2.0 utf8\nShape { appearance Appearance { material Material { diffuseColor 1 0 0 } } geometry " +
            geometry + " }");
    };
    const auto covered = [](const lc::Picture& picture) {
        size_t count = 0;
        for (size_t i = 3; i < picture.pixels.size(); i += 4)
        {
            count += picture.pixels[i] > 128 ? 1 : 0;
        }
        return static_cast<double>(count) / (picture.width * picture.height);
    };
    constexpr double kRound = 3.14159 / 4 * 0.94 * 0.94;
    EXPECT_NEAR(covered(draw("Sphere { radius 3 }")), kRound, 0.01);
    const double box = covered(draw("Box { size 1 2 3 }"));
    EXPECT_NEAR(covered(draw("Extrusion { crossSection [1.5 .5 -1.5 .5 -1.5 -.5 1.5 -.5 1.5 .5] spine [0 0 0, 0 2 0] "
                             "orientation 0 1 0 1.5707963 }")),
                box, 0.01);
    EXPECT_NEAR(
        covered(draw("IndexedFaceSet { creaseAngle 1 coord Coordinate { point [-.5 -1 -1.5, .5 -1 -1.5, .5 1 -1.5, "
                     "-.5 1 -1.5, -.5 -1 1.5, .5 -1 1.5, .5 1 1.5, -.5 1 1.5] } coordIndex [0 1 2 3 -1 4 5 6 7 -1 "
                     "0 1 5 4 -1 3 2 6 7 -1 0 3 7 4 -1 1 2 6 5] }")),
        box, 0.01);
    const lc::Picture cylinder = draw("Cylinder { radius 1 height 2 }");
    const lc::Picture cone = draw("Cone { bottomRadius 1 height 2 }");
    EXPECT_GT(covered(cylinder), 0.5);
    EXPECT_GT(covered(cone), 0.3);
    EXPECT_EQ(HueAt(cone, 128, 160), kRed);
    EXPECT_EQ(HueAt(cone, 30, 30), 0u);
    EXPECT_EQ(HueAt(draw("ElevationGrid { xDimension 3 zDimension 3 height [0 0 0 0 1 0 0 0 0] }"), 128, 128), kRed);
    EXPECT_THROW(draw("ElevationGrid { xDimension 100000 zDimension 100000 height [0 0 0 0 1 0 0 0 0] }"),
                 wil::ResultException);
    EXPECT_THROW(draw("Text { string \"} ] {\" }"), wil::ResultException);
}

// PLY does not say which axis goes up. But a pyramid stands on its bottom.
TEST(Model, StandsOnItsBottom)
{
    const auto makePyramid = [](bool isLying, bool isStl) {
        const std::array<Point, 5> corners = {{{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}, {0, 0, 3}}};
        constexpr size_t kTriangles[][3] = {{0, 1, 4}, {1, 2, 4}, {2, 3, 4}, {3, 0, 4}, {0, 2, 1}, {0, 3, 2}};
        std::string ply = "ply\nformat ascii 1.0\nelement vertex 5\nproperty float x\nproperty float y\n"
                          "property float z\nelement face 6\nproperty list uchar int vertex_index\nend_header\n";
        std::string stl = "solid\nfacet\n";
        const auto turned = [&](size_t corner) { return Text(isLying ? Lie(corners[corner]) : corners[corner]); };
        for (size_t i = 0; i < corners.size(); ++i)
        {
            ply += turned(i) + "\n";
        }
        for (const auto& [a, b, c] : kTriangles)
        {
            ply += std::format("3 {} {} {}\n", a, b, c);
            stl += "vertex " + turned(a) + " vertex " + turned(b) + " vertex " + turned(c) + "\n";
        }
        return Draw(isStl ? stl : ply).pixels;
    };
    EXPECT_EQ(makePyramid(true, false), makePyramid(false, false));
    EXPECT_NE(makePyramid(true, true), makePyramid(false, true)) << "Printers always count the third axis as up.";
}

// A red sheet stands behind a blue one.
TEST(Model, MayHaveHolesAndGlass)
{
    const auto drawSheets = [](const std::string& material, bool isTurned) {
        std::string numbers;
        for (const float z : {0.0f, 1.0f})
        {
            for (int corner = 0; corner < 4; ++corner)
            {
                const float x = corner % 2 == 0 ? -1.0f : 1.0f;
                const float y = corner < 2 ? -1.0f : 1.0f;
                numbers += Bytes(std::array{isTurned && z > 0 ? -x : x, y, z / 100});
            }
        }
        const std::string json =
            R"({"asset":{},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"bufferViews":[)"
            R"({"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48}],"buffers":[{}],"accessors":[)"
            R"({"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},)"
            R"({"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"}],"meshes":[{"primitives":[)"
            R"({"attributes":{"POSITION":0},"mode":5,"material":0},)"
            R"({"attributes":{"POSITION":1},"mode":5,"material":1}]}],)"
            R"("materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},{)" +
            material + "}]}";
        return HueAt(Draw(MakeGlb(json, numbers)), 128, 128);
    };
    const std::string color = R"("pbrMetallicRoughness":{"baseColorFactor":[0,0,1,0]})";
    EXPECT_EQ(drawSheets(color, false), kBlue) << "Nobody said that it is transparent.";
    EXPECT_EQ(drawSheets(color + R"(,"alphaMode":"BLEND")", false), kRed);
    EXPECT_EQ(drawSheets(color, true), kRed) << "Its back is not seen.";
    EXPECT_EQ(drawSheets(color + R"(,"doubleSided":true)", true), kBlue);
    const std::string glass =
        R"("pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1]},"extensions":{"KHR_materials_transmission":)"
        R"({"transmissionFactor":0.67}})";
    EXPECT_EQ(drawSheets(glass, false), kRed | kBlue) << "Both can be seen.";
}

// Figures in the format VRM. This one only consists of an arm, which goes from its body to the side.
TEST(Model, FiguresStandLikePeople)
{
    const auto readTip = [](const std::string& extensions, const std::string& more = "") {
        const std::string triangle =
            Bytes(std::array{Point{0, 0, 0}, Point{1, 0, 0}, Point{0, 0, 0.5f}}); // Its tip is the second corner.
        const std::string file =
            R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"children":[1],"translation":[1,5,0]},)"
            R"({"mesh":0,"translation":[1,0,0]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
            R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],"bufferViews":[{"buffer":0,)"
            R"("byteLength":36}],"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,)" +
            EncodeBase64(triangle) + R"("}],"extensions":{)" + extensions + "}" + more + "}";
        const lc::Model model = lc::ReadGltf({reinterpret_cast<const uint8_t*>(file.data()), file.size()});
        return model.triangles.at(0).corners[1];
    };
    const auto expectPlace = [](const Point& place, const Point& expected) {
        for (size_t axis = 0; axis < 3; ++axis)
        {
            EXPECT_NEAR(place[axis], expected[axis], 0.01f) << axis;
        }
    };
    const std::string bones =
        R"("VRMC_vrm":{"humanoid":{"humanBones":{"leftUpperArm":{"node":0},"leftLowerArm":{"node":1}}}})";
    expectPlace(readTip(""), {3, 5, 0});
    expectPlace(readTip(bones), {1 + 2 * 0.4226f, 5 - 2 * 0.9063f, 0});
    expectPlace(readTip(bones, R"(,"extensionsUsed":["VRMC_node_constraint"])"), {3, 5, 0});
    // Those of the first version look to the other side.
    expectPlace(readTip(R"("VRM":{"humanoid":{"humanBones":[{"bone":"head","node":7}]}})"), {-3, 5, 0});
    expectPlace(readTip(R"("VRM":{"humanoid":{"humanBones":[{"bone":"leftUpperArm","node":0},)"
                        R"({"bone":"leftLowerArm","node":1}]}})"),
                {-1 - 2 * 0.4226f, 5 - 2 * 0.9063f, 0});
}

TEST(Model, IsNotEverythingWithItsName)
{
    // Compilers also call their files .obj, and some languages have similar words.
    for (const std::string& file : {"\x64\x86\x07\0\x5c\x41\x2f\x66"s, "var x = 1;\n"s, "f 1 2 3\n"s, ""s,
                                    "{\"name\": \"something else\"}"s, "solid ground\n"s, "v is a letter\n"s})
    {
        EXPECT_EQ(lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get())), nullptr) << file;
    }
}

TEST(Json, KnowsWhatIsThere)
{
    const std::string text = R"( {"a": [1, -2.5e1, true, null, "x\"y"], "b": {}, "c": "", "": 7, "d": {"e": 12.0}} )";
    const lc::Json json = lc::Json::Parse(text);
    EXPECT_EQ(json["a"].Items().size(), 5u);
    EXPECT_EQ(json["a"][0].Index(), 1u);
    EXPECT_EQ(json["a"][1].Number(), -25);
    EXPECT_TRUE(json["a"][2].IsTrue());
    EXPECT_TRUE(json["a"][3].IsNothing());
    EXPECT_EQ(json["a"][4].Text(), "x\\\"y");
    EXPECT_TRUE(json["b"].Items().empty());
    EXPECT_FALSE(json["b"].IsNothing());
    EXPECT_FALSE(json["c"].IsNothing());
    EXPECT_EQ(json[""].Number(), 7);
    EXPECT_EQ(json["d"]["e"].Index(), 12u);
    EXPECT_TRUE(json["x"]["y"][3]["z"].IsNothing());
    EXPECT_EQ(json["x"].Number(4), 4);
    EXPECT_EQ(json["x"].Index(), SIZE_MAX);
    // Python writes this, although nobody may.
    EXPECT_EQ(lc::Json::Parse("[NaN]")[0].Number(4), 4);
    EXPECT_EQ(lc::Json::Parse("[-Infinity]")[0].Number(4), 4);
}

TEST(Json, MustBeWhole)
{
    for (const std::string& text : {""s, "{"s, "["s, "[1,"s, "[1 2]"s, "{\"a\"}"s, "{\"a\":}"s, "{a:1}"s, "\"a"s,
                                    "\"a\\"s, "[1}"s, std::string(1000, '[')})
    {
        EXPECT_THROW(lc::Json::Parse(text), wil::ResultException) << text;
    }
}

} // namespace
} // namespace lctest
