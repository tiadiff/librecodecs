// What people have built in Minecraft, and models that they have made for it. The tests write small ones and count the
// sides that somebody can see.

#include "pch.h"

#include "image/block_build.h"
#include "image/block_looks.h"
#include "image/blockbench_file.h"
#include "image/nbt_file.h"
#include "support/made_files.h"

#include <gtest/gtest.h>

#include <format>

namespace lctest
{
namespace
{

using namespace std::string_literals;
using lc::Model;

// --- The format -----------------------------------------------------------------------------------------------------

constexpr int kWithHead = 31; // Packed like a .gz file

enum Kind : char
{
    kShort = 2,
    kInt = 3,
    kBytes = 7,
    kText = 8,
    kList = 9,
    kGroup = 10,
    kInts = 11,
    kLongs = 12,
};

std::string Big(uint64_t number, int bytes)
{
    std::string text;
    for (int i = bytes - 1; i >= 0; --i)
    {
        text += static_cast<char>(number >> 8 * i);
    }
    return text;
}

std::string Name(const std::string& name)
{
    return Big(name.size(), 2) + name;
}

std::string Entry(Kind kind, const std::string& name, const std::string& value)
{
    return std::string(1, kind) + Name(name) + value;
}

std::string Group(const std::string& entries)
{
    return entries + '\0';
}

std::string List(Kind kind, const std::vector<std::string>& values)
{
    std::string text = std::string(1, kind) + Big(values.size(), 4);
    for (const std::string& value : values)
    {
        text += value;
    }
    return text;
}

std::string Number(const std::string& name, int number)
{
    return Entry(kInt, name, Big(static_cast<uint32_t>(number), 4));
}

std::string PlaceOf(int x, int y, int z)
{
    return Group(Number("x", x) + Number("y", y) + Number("z", z));
}

std::string Bytes(const std::string& data)
{
    return Big(data.size(), 4) + data;
}

std::string State(const std::string& name, const std::string& details = "")
{
    return Group(Entry(kText, "Name", Name(name)) + (details.empty() ? "" : Entry(kGroup, "Properties", details)));
}

Model Read(const std::string& root, const std::string& name = "")
{
    const std::string file = Pack(Entry(kGroup, name, Group(root)), kWithHead);
    const std::span<const uint8_t> data(reinterpret_cast<const uint8_t*>(file.data()), file.size());
    EXPECT_TRUE(lc::IsBlockBuild(data));
    return lc::ReadBlockBuild(data);
}

// How many sides look like this, whatever the light is
int CountSides(const Model& model, const std::string& block)
{
    const Model::Color color = lc::LookOfBlock(block).color;
    const auto isLike = [&](const Model::Triangle& triangle) {
        for (size_t i = 0; i < color.size(); ++i)
        {
            if (std::abs(triangle.color[i] - color[i]) > 0.08 * color[i] + 1)
            {
                return false;
            }
        }
        return true;
    };
    return static_cast<int>(std::ranges::count_if(model.triangles, isLike)) / 2;
}

} // namespace

TEST(Nbt, EverythingHasAName)
{
    const std::string file = Entry(kGroup, "root",
                                   Group(Number("number", -5) + Entry(kText, "text", Name("some")) +
                                         Entry(kList, "list", List(kShort, {Big(7, 2), Big(0xffff, 2)})) +
                                         Entry(kLongs, "many", Big(1, 4) + Big(0x0102030405060708, 8))));
    const lc::Tag root = lc::Tag::Parse({reinterpret_cast<const uint8_t*>(file.data()), file.size()});
    EXPECT_EQ(root.Name(), "root");
    EXPECT_EQ(root["number"].Number(), -5);
    EXPECT_EQ(root["text"].Text(), "some");
    EXPECT_EQ(root["list"][1].Number(), -1);
    EXPECT_EQ(root["list"].NumberAt(0), 7);
    EXPECT_EQ(root["many"].NumberAt(0), 0x0102030405060708);
    EXPECT_EQ(root["many"].Count(), 1u);
    EXPECT_TRUE(root["nothing"]["at"]["all"].IsNothing());
    // Every part is needed.
    for (size_t size = 0; size < file.size(); ++size)
    {
        EXPECT_ANY_THROW(lc::Tag::Parse({reinterpret_cast<const uint8_t*>(file.data()), size})) << size;
    }
}

TEST(BlockLooks, NamesSayWhatBlocksLookLike)
{
    const auto look = [](const std::string& block) { return lc::LookOfBlock(block); };
    EXPECT_TRUE(look("minecraft:air").boxes.empty());
    EXPECT_TRUE(look("minecraft:stone").isWhole);
    EXPECT_FALSE(look("minecraft:stone_slab").isWhole);
    EXPECT_TRUE(look("minecraft:stone_slab[type=double,waterlogged=false]").isWhole);
    EXPECT_EQ(look("minecraft:stone_slab[type=top]").boxes[0].from[1], 8);
    EXPECT_EQ(look("minecraft:oak_stairs[facing=east,half=bottom]").boxes.size(), 2u);
    EXPECT_FALSE(look("minecraft:glass").isWhole);
    EXPECT_LT(look("minecraft:blue_stained_glass").opacity, 1);
    EXPECT_EQ(look("minecraft:oak_fence[north=true,east=false,south=true,west=false]").boxes.size(), 2u);
    // Dyes and kinds of wood, some of which contain others
    EXPECT_EQ(look("minecraft:light_blue_wool").color, look("minecraft:light_blue_carpet").color);
    EXPECT_NE(look("minecraft:light_blue_wool").color, look("minecraft:blue_wool").color);
    EXPECT_NE(look("minecraft:dark_oak_planks").color, look("minecraft:oak_planks").color);
    EXPECT_NE(look("minecraft:oak_log").color, look("minecraft:stripped_oak_log").color);
    EXPECT_NE(look("minecraft:redstone_block").color, look("minecraft:stone").color);
    // Nobody knows these, but they are not the same.
    EXPECT_NE(look("other:first_thing").color, look("other:second_thing").color);

    EXPECT_EQ(lc::NameOfOldBlock(35, 14), "red_wool");
    EXPECT_EQ(lc::NameOfOldBlock(53, 6), "oak_stairs[facing=south,half=top]");
    EXPECT_EQ(lc::NameOfOldBlock(44, 11), "cobblestone_slab[type=top]");
    EXPECT_EQ(lc::NameOfOldBlock(5, 5), "dark_oak_planks");
    EXPECT_EQ(lc::NameOfOldBlock(251, 15), "black_concrete");
    EXPECT_EQ(lc::NameOfOldBlock(152, 0), "redstone_block");
    EXPECT_EQ(lc::NameOfOldBlock(4000, 0), "structure_block");
}

TEST(BlockBuild, OfLitematicaIsPacked)
{
    // Two blocks next to each other, and one on top of the second one. Every number has 2 bits.
    const std::string palette =
        List(kGroup, {State("minecraft:air"), State("minecraft:gold_block"), State("minecraft:diamond_block")});
    const uint64_t numbers = 1 | 1 << 2 | 0 << 4 | 2 << 6;
    const std::string region =
        Group(Entry(kGroup, "Position", PlaceOf(5, 0, 0)) + Entry(kGroup, "Size", PlaceOf(2, 2, 1)) +
              Entry(kList, "BlockStatePalette", palette) + Entry(kLongs, "BlockStates", Big(1, 4) + Big(numbers, 8)));
    const Model model = Read(Entry(kGroup, "Regions", Group(Entry(kGroup, "a", region))));
    EXPECT_EQ(CountSides(model, "gold_block"), 9); // of 12, without those where they touch each other
    EXPECT_EQ(CountSides(model, "diamond_block"), 5);
    EXPECT_EQ(model.up, Model::Up::Second);
    // The last one is above the second one.
    float highest = 0;
    float right = 0;
    for (const Model::Triangle& triangle : model.triangles)
    {
        for (const Model::Point& corner : triangle.corners)
        {
            highest = std::max(highest, corner[1]);
            right = corner[1] == 2 ? std::max(right, corner[0]) : right;
        }
    }
    EXPECT_EQ(highest, 2);
    EXPECT_EQ(right, 7);
    // The numbers can go from one word to the next one. With 33 kinds, each of them has 6 bits.
    std::vector<std::string> many(33, State("minecraft:air"));
    many.back() = State("minecraft:gold_block");
    const std::string long_ =
        Group(Entry(kGroup, "Position", PlaceOf(0, 0, 0)) + Entry(kGroup, "Size", PlaceOf(-11, 1, 1)) +
              Entry(kList, "BlockStatePalette", List(kGroup, many)) +
              Entry(kLongs, "BlockStates", Big(2, 4) + Big(uint64_t{32} << 60, 8) + Big(32 >> 4, 8)));
    EXPECT_EQ(CountSides(Read(Entry(kGroup, "Regions", Group(Entry(kGroup, "a", long_)))), "gold_block"), 6);
}

TEST(BlockBuild, OfWorldEditHasAPalette)
{
    const auto size = [](int width, int height, int length) {
        return Entry(kShort, "Width", Big(static_cast<uint16_t>(width), 2)) +
               Entry(kShort, "Height", Big(static_cast<uint16_t>(height), 2)) +
               Entry(kShort, "Length", Big(static_cast<uint16_t>(length), 2));
    };
    // The number of the second one needs two bytes.
    const std::string palette = Group(Number("minecraft:air", 0) + Number("minecraft:gold_block", 1) +
                                      Number("minecraft:oak_slab[type=top]", 200));
    const std::string data = Bytes("\x01\x00\xc8\x01"s);
    const Model second =
        Read(size(3, 1, 1) + Entry(kGroup, "Palette", palette) + Entry(kBytes, "BlockData", data), "Schematic");
    EXPECT_EQ(CountSides(second, "gold_block"), 6);
    EXPECT_EQ(CountSides(second, "oak_slab"), 6);
    // In newer files, there is one more group around everything.
    const std::string blocks = Group(Entry(kGroup, "Palette", palette) + Entry(kBytes, "Data", data));
    const Model third = Read(Entry(kGroup, "Schematic", Group(size(3, 1, 1) + Entry(kGroup, "Blocks", blocks))));
    EXPECT_EQ(third.triangles.size(), second.triangles.size());
    // The oldest ones only have numbers, and more of them if other people have added some.
    const std::string old =
        size(2, 1, 1) + Entry(kBytes, "Blocks", Bytes("\x29\x2c"s)) + Entry(kBytes, "Data", Bytes("\x00\x0b"s));
    const Model first = Read(old, "Schematic");
    EXPECT_EQ(CountSides(first, "gold_block"), 6); // Nothing hides half of a side.
    EXPECT_EQ(CountSides(first, "cobblestone_slab"), 5);
    const Model other =
        Read(old + Entry(kBytes, "AddBlocks", Bytes("\x01"s)) +
                 Entry(kGroup, "SchematicaMapping", Group(Entry(kShort, "minecraft:diamond_block", Big(0x129, 2)))),
             "Schematic");
    EXPECT_EQ(CountSides(other, "diamond_block"), 6);
    EXPECT_ANY_THROW(Read(size(3, 1, 1)));
}

TEST(BlockBuild, OfTheGameIsAList)
{
    const auto block = [](int state, int x, int y, int z) {
        return Group(Number("state", state) +
                     Entry(kList, "pos",
                           List(kInt, {Big(static_cast<uint32_t>(x), 4), Big(static_cast<uint32_t>(y), 4),
                                       Big(static_cast<uint32_t>(z), 4)})));
    };
    const std::string size = Entry(kList, "size", List(kInt, {Big(3, 4), Big(3, 4), Big(3, 4)}));
    const std::string palette =
        Entry(kList, "palette",
              List(kGroup, {State("minecraft:gold_block"), State("minecraft:water"),
                            State("minecraft:oak_stairs", Group(Entry(kText, "half", Name("top"))))}));
    const Model model = Read(size + palette +
                             Entry(kList, "blocks",
                                   List(kGroup, {block(0, 0, 0, 0), block(1, 2, 0, 0), block(1, 2, 1, 0),
                                                 block(2, 0, 2, 2), block(0, 5, 0, 0), block(7, 0, 0, 0)})));
    EXPECT_EQ(CountSides(model, "gold_block"), 6);
    EXPECT_EQ(CountSides(model, "water"), 11); // Water hides water, but its surface is lower than the block.
    EXPECT_EQ(CountSides(model, "oak_stairs"), 12);
    EXPECT_EQ(model.materials.size(), 2u); // Something is behind the water.
}

TEST(Blockbench, BoxesHavePictures)
{
    const auto make = [](const std::string& elements, const std::string& more = "") {
        return R"({"meta": {"format_version": "4.5", "model_format": "free"}, "resolution": {"width": 2, "height": 1},)"
               R"("elements": [)" +
               elements + R"(], "textures": [{"source": "data:image/png;base64,)" +
               EncodeBase64(MakePng({0xff0000, 0x0000ff})) + "\"}]" + more + "}";
    };
    const auto box = [](const std::string& more) {
        return R"({"type": "cube", "uuid": "a", "from": [0, 0, 0], "to": [2, 4, 6], )" + more +
               R"("faces": {"up": {"uv": [1, 0, 2, 1], "texture": 0}, "north": {"uv": [0, 0, 1, 1], "texture": 0},)"
               R"("down": {"uv": [0, 0, 0, 0], "texture": null}}})";
    };
    const Model model = lc::ReadBlockbench(make(box("")));
    EXPECT_TRUE(lc::IsBlockbench(make(box(""))));
    ASSERT_EQ(model.triangles.size(), 4u); // Two of its sides are there.
    EXPECT_EQ(model.pictures.size(), 1u);
    // The first one is at the back, and has the left half of the picture.
    EXPECT_EQ(model.triangles[0].corners[0], (Model::Point{2, 4, 0}));
    EXPECT_EQ(model.covers[0].places[0], (std::array<float, 2>{0, 0}));
    EXPECT_EQ(model.covers[0].places[2], (std::array<float, 2>{0.5f, 1}));
    EXPECT_EQ(model.covers[2].places[0], (std::array<float, 2>{0.5f, 0}));

    // It turns around a point, and so does the group around it.
    const auto cornerOf = [&](const std::string& about, const std::string& outline) {
        return lc::ReadBlockbench(make(box(about), outline)).triangles[0].corners[0];
    };
    const Model::Point turned = cornerOf(R"("origin": [0, 0, 0], "rotation": [0, 0, 90],)", "");
    EXPECT_NEAR(turned[0], -4, 1e-4);
    EXPECT_NEAR(turned[1], 2, 1e-4);
    const Model::Point both =
        cornerOf(R"("origin": [0, 0, 0], "rotation": [0, 0, 90],)",
                 R"(,"outliner": [{"uuid": "g", "origin": [0, 0, 0], "rotation": [0, 0, 90], "children": ["a"]}])");
    EXPECT_NEAR(both[0], -2, 1e-4);
    EXPECT_NEAR(both[1], -4, 1e-4);
    // Hidden things stay hidden.
    EXPECT_ANY_THROW(lc::ReadBlockbench(make(box(R"("visibility": false,)"))));
    EXPECT_ANY_THROW(
        lc::ReadBlockbench(make(box(""), R"(,"outliner": [{"uuid": "g", "visibility": false, "children": ["a"]}])")));
}

TEST(Blockbench, MeshesHaveCornersInAnyOrder)
{
    const std::string text =
        R"({"meta": {"model_format": "free"}, "elements": [{"type": "mesh", "uuid": "a", "origin": [10, 0, 0],)"
        R"("vertices": {"a": [0, 0, 0], "b": [2, 0, 0], "c": [0, 2, 0], "d": [2, 2, 0]}, "faces": {"f":)"
        R"({"vertices": ["a", "d", "b", "c"], "uv": {}}, "g": {"vertices": ["a", "b", "c"], "uv": {}},)"
        R"("h": {"vertices": ["a"]}}}]})";
    const Model model = lc::ReadBlockbench(text);
    ASSERT_EQ(model.triangles.size(), 4u);
    double area = 0;
    for (size_t i = 0; i < 2; ++i)
    {
        const auto& [a, b, c] = model.triangles[i].corners;
        area += std::abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / 2;
        EXPECT_GE(a[0], 10);
    }
    EXPECT_NEAR(area, 4, 1e-4); // Otherwise, it would be crossed in the middle.
}

} // namespace lctest
