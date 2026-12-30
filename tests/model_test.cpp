// Models for 3D printers and for the screen. The tests make them: a cube whose front is red, whose right side is green
// and whose top is blue. It has to look the same in every format.

#include "pch.h"

#include "common/json.h"
#include "image/previews.h"
#include "support/made_files.h"

#include <gtest/gtest.h>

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

// --- The formats ---------------------------------------------------------------------------------------------------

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

// The colours are in a picture. The node, or a bone, turns the cube so that the second axis goes up.
std::string MakeGltf(bool isText, bool hasBone)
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
    for (const std::string& part : {places, spots, corners, bones, weights, picture})
    {
        views += std::format(R"({}{{"buffer":0,"byteOffset":{},"byteLength":{}}})", views.empty() ? "" : ",",
                             numbers.size(), part.size());
        numbers += part;
    }
    const std::string turn = R"("rotation":[-0.70710678,0,0,0.70710678],"scale":[3,3,3],"translation":[1,2,3])";
    const std::string nodes = hasBone ? R"([{"mesh":0,"skin":0},{"children":[2]},{)" + turn + "}]"
                                      : R"([{"children":[1]},{"mesh":0,)" + turn + "}]";
    const std::string buffer =
        isText ? R"(,"uri":"data:application/octet-stream;base64,)" + EncodeBase64(numbers) + "\"" : "";
    const std::string json =
        R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0,)"s + (hasBone ? "1" : "99") + R"(]}],"nodes":)" + nodes +
        R"(,"skins":[{"joints":[1,2]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,)" +
        R"("JOINTS_0":3,"WEIGHTS_0":4},"indices":2,"material":0}]}],)" +
        R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],"textures":[{"source":0}],)" +
        R"("images":[{"bufferView":5,"mimeType":"image\/png"}],)" +
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":24,"type":"VEC3"},)" +
        R"({"bufferView":1,"componentType":5126,"count":24,"type":"VEC2"},)" +
        R"({"bufferView":2,"componentType":5123,"count":36,"type":"SCALAR"},)" +
        R"({"bufferView":3,"componentType":5121,"count":24,"type":"VEC4"},)" +
        R"({"bufferView":4,"componentType":5121,"count":24,"type":"VEC4","normalized":true}],)" + R"("bufferViews":[)" +
        views + R"(],"buffers":[{"byteLength":)" + std::to_string(numbers.size()) + buffer + "}]}";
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
    {"FBX", MakeFbx},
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

// Scanners often only know points, and every one of them becomes a dot.
TEST(Model, MayConsistOfPoints)
{
    const std::string points = "v -1 0 0 1 0 0\nv 1 0 0 0 0 1\n";
    const lc::Picture picture = Draw(points);
    EXPECT_EQ(HueAt(picture, 8, 88), kRed);
    EXPECT_EQ(HueAt(picture, 248, 167), kBlue);
    EXPECT_EQ(HueAt(picture, 128, 128), 0u);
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
