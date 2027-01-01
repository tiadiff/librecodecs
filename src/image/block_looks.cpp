#include "pch.h"

#include "image/block_looks.h"

#include <algorithm>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Color = Model::Color;
using Box = BlockLook::Box;

struct NamedColor
{
    std::string_view name;
    Color color;
};

// In the order of their old numbers
constexpr NamedColor kDyes[] = {
    {"white", {233, 236, 236}},     {"orange", {240, 118, 19}}, {"magenta", {189, 68, 179}},
    {"light_blue", {58, 175, 217}}, {"yellow", {248, 197, 39}}, {"lime", {112, 185, 25}},
    {"pink", {237, 141, 172}},      {"gray", {62, 68, 71}},     {"light_gray", {142, 142, 134}},
    {"cyan", {21, 137, 145}},       {"purple", {121, 42, 172}}, {"blue", {53, 57, 157}},
    {"brown", {114, 71, 40}},       {"green", {84, 109, 27}},   {"red", {160, 39, 34}},
    {"black", {24, 25, 30}},
};

constexpr std::string_view kDyed[] = {
    "wool",   "concrete", "concrete_powder", "terracotta", "glazed_terracotta", "stained_glass", "stained_glass_pane",
    "carpet", "bed",      "shulker_box",     "banner",     "wall_banner",       "candle",        "candle_cake",
};

// Kinds of wood, also in the order of their old numbers
constexpr NamedColor kWoods[] = {
    {"oak", {162, 131, 79}},     {"spruce", {115, 85, 49}},  {"birch", {193, 176, 122}},    {"jungle", {160, 115, 80}},
    {"acacia", {168, 90, 50}},   {"dark_oak", {67, 43, 20}}, {"pale_oak", {227, 217, 216}}, {"mangrove", {118, 54, 49}},
    {"cherry", {226, 178, 172}}, {"bamboo", {194, 173, 80}}, {"crimson", {101, 49, 71}},    {"warped", {43, 105, 99}},
};
constexpr NamedColor kBarks[] = {
    {"oak", {110, 86, 51}},    {"spruce", {59, 38, 17}},   {"birch", {216, 215, 210}}, {"jungle", {86, 68, 26}},
    {"acacia", {103, 97, 87}}, {"dark_oak", {60, 47, 26}}, {"pale_oak", {88, 78, 74}}, {"mangrove", {84, 67, 41}},
    {"cherry", {55, 33, 44}},  {"crimson", {93, 26, 30}},  {"warped", {58, 58, 78}},
};
constexpr NamedColor kLeaves[] = {
    {"spruce", {62, 100, 62}},   {"birch", {104, 136, 70}},     {"jungle", {62, 134, 34}},
    {"dark_oak", {64, 100, 36}}, {"pale_oak", {116, 124, 114}}, {"mangrove", {76, 128, 38}},
    {"cherry", {229, 172, 194}}, {"azalea", {92, 116, 46}},     {"acacia", {88, 128, 44}},
};

// The first part of a name that is found counts, so those that are part of others come later.
constexpr NamedColor kColors[] = {
    {"grass_block", {112, 152, 74}},
    {"water", {60, 108, 214}},
    {"bubble_column", {60, 108, 214}},
    {"lava", {212, 98, 24}},
    {"magma", {143, 64, 32}},
    {"fire", {226, 140, 40}},
    {"redstone_lamp", {142, 92, 54}},
    {"redstone_ore", {140, 110, 110}},
    {"redstone", {176, 28, 10}},
    {"repeater", {162, 158, 156}},
    {"comparator", {162, 158, 156}},
    {"glowstone", {216, 178, 112}},
    {"sea_lantern", {186, 212, 204}},
    {"soul_lantern", {90, 180, 190}},
    {"lantern", {226, 164, 84}},
    {"shroomlight", {241, 147, 71}},
    {"froglight", {244, 232, 190}},
    {"soul_torch", {92, 214, 220}},
    {"torch", {250, 206, 90}},
    {"candle", {232, 206, 160}},
    {"end_rod", {236, 230, 220}},
    {"beacon", {118, 221, 216}},
    {"bookshelf", {138, 108, 68}},
    {"lectern", {173, 138, 84}},
    {"barrel", {134, 100, 58}},
    {"composter", {112, 70, 31}},
    {"crafting_table", {136, 98, 62}},
    {"fletching_table", {197, 180, 133}},
    {"smithing_table", {60, 60, 72}},
    {"cartography_table", {104, 88, 68}},
    {"loom", {142, 119, 91}},
    {"ender_chest", {44, 62, 66}},
    {"chest", {164, 114, 42}},
    {"jukebox", {110, 76, 54}},
    {"note_block", {104, 72, 50}},
    {"noteblock", {104, 72, 50}},
    {"enchanting_table", {128, 74, 85}},
    {"brewing_stand", {122, 100, 80}},
    {"cauldron", {74, 73, 74}},
    {"anvil", {68, 68, 68}},
    {"grindstone", {142, 142, 142}},
    {"stonecutter", {123, 118, 111}},
    {"furnace", {110, 109, 108}},
    {"smoker", {90, 84, 78}},
    {"dispenser", {122, 121, 121}},
    {"dropper", {122, 121, 121}},
    {"observer", {98, 98, 98}},
    {"crafter", {112, 98, 99}},
    {"hopper", {74, 74, 76}},
    {"sticky_piston", {128, 144, 98}},
    {"piston", {150, 134, 104}},
    {"lever", {112, 92, 66}},
    {"daylight_detector", {131, 116, 95}},
    {"target", {226, 170, 158}},
    {"bell", {252, 218, 82}},
    {"tnt", {200, 74, 66}},
    {"slime", {112, 192, 92}},
    {"honeycomb", {229, 148, 30}},
    {"honey", {251, 186, 53}},
    {"beehive", {158, 127, 76}},
    {"bee_nest", {202, 160, 75}},
    {"hay", {166, 139, 13}},
    {"jack_o_lantern", {214, 152, 52}},
    {"pumpkin", {199, 119, 24}},
    {"melon", {114, 146, 31}},
    {"cactus", {86, 128, 44}},
    {"cake", {248, 222, 214}},
    {"wet_sponge", {171, 181, 70}},
    {"sponge", {196, 193, 75}},
    {"dried_kelp_block", {50, 58, 38}},
    {"bone_block", {210, 206, 179}},
    {"cobweb", {228, 233, 234}},
    {"scaffolding", {171, 132, 74}},
    {"ladder", {124, 97, 54}},
    {"chain", {52, 58, 72}},
    {"rail", {126, 112, 88}},
    {"portal", {116, 52, 190}},
    {"glass", {200, 222, 230}},
    {"blue_ice", {116, 168, 253}},
    {"packed_ice", {142, 180, 250}},
    {"ice", {146, 184, 253}},
    {"snow", {249, 254, 254}},
    {"powder_snow", {248, 253, 253}},
    {"clay", {161, 166, 179}},
    {"gravel", {132, 127, 126}},
    {"soul_sand", {81, 62, 51}},
    {"soul_soil", {76, 58, 47}},
    {"red_sandstone", {187, 99, 29}},
    {"sandstone", {217, 204, 156}},
    {"red_sand", {191, 103, 33}},
    {"sand", {219, 207, 163}},
    {"podzol", {96, 68, 28}},
    {"mycelium", {112, 99, 102}},
    {"farmland", {100, 64, 38}},
    {"dirt_path", {148, 122, 65}},
    {"grass_path", {148, 122, 65}},
    {"rooted_dirt", {144, 104, 77}},
    {"coarse_dirt", {119, 86, 59}},
    {"dirt", {134, 96, 67}},
    {"packed_mud", {142, 107, 80}},
    {"mud_brick", {137, 104, 79}},
    {"mud", {60, 58, 61}},
    {"moss", {90, 110, 45}},
    {"nether_wart", {115, 3, 3}},
    {"warped_wart_block", {23, 120, 121}},
    {"crimson_nylium", {131, 31, 31}},
    {"warped_nylium", {43, 115, 101}},
    {"nether_gold_ore", {116, 55, 42}},
    {"nether_quartz_ore", {118, 66, 62}},
    {"netherrack", {98, 39, 39}},
    {"red_nether_brick", {70, 7, 9}},
    {"nether_brick", {45, 22, 27}},
    {"gilded_blackstone", {56, 43, 39}},
    {"blackstone", {43, 37, 42}},
    {"basalt", {76, 75, 80}},
    {"ancient_debris", {96, 64, 56}},
    {"crying_obsidian", {33, 10, 60}},
    {"obsidian", {16, 11, 25}},
    {"bedrock", {86, 86, 86}},
    {"end_stone", {220, 223, 158}},
    {"end_bricks", {220, 223, 158}},
    {"purpur", {170, 126, 170}},
    {"chorus", {110, 74, 110}},
    {"quartz_ore", {118, 66, 62}},
    {"quartz", {236, 230, 223}},
    {"dark_prismarine", {52, 92, 76}},
    {"prismarine_brick", {99, 172, 158}},
    {"prismarine", {99, 157, 151}},
    {"calcite", {223, 224, 221}},
    {"tuff", {108, 110, 102}},
    {"dripstone", {134, 108, 93}},
    {"amethyst", {134, 98, 191}},
    {"sculk", {13, 30, 36}},
    {"diorite", {189, 189, 189}},
    {"andesite", {136, 136, 137}},
    {"granite", {150, 104, 86}},
    {"resin", {214, 96, 20}},
    {"diamond_ore", {122, 150, 150}},
    {"diamond", {98, 237, 228}},
    {"emerald_ore", {110, 140, 118}},
    {"emerald", {42, 203, 88}},
    {"lapis_ore", {104, 116, 144}},
    {"lapis", {31, 67, 141}},
    {"gold_ore", {148, 136, 108}},
    {"golden_rail", {136, 110, 66}},
    {"gold", {246, 208, 62}},
    {"light_weighted", {246, 208, 62}},
    {"iron_ore", {136, 128, 120}},
    {"iron", {206, 206, 206}},
    {"heavy_weighted", {206, 206, 206}},
    {"netherite", {67, 61, 64}},
    {"coal_ore", {106, 106, 106}},
    {"coal", {17, 16, 16}},
    {"oxidized", {82, 163, 133}},
    {"weathered", {109, 145, 107}},
    {"exposed", {161, 126, 104}},
    {"copper_ore", {126, 126, 118}},
    {"copper", {192, 108, 80}},
    {"deepslate", {80, 80, 83}},
    {"mossy", {112, 122, 98}},
    {"cobblestone", {128, 127, 128}},
    {"smooth_stone", {159, 159, 159}},
    {"stone", {126, 126, 126}},
    {"cobble", {128, 127, 128}},
    {"infested", {126, 126, 126}},
    {"monster_egg", {126, 126, 126}},
    {"brick", {151, 98, 83}},
    {"flower_pot", {124, 69, 54}},
    {"potted", {124, 69, 54}},
    {"terracotta", {152, 94, 68}},
    {"hardened_clay", {152, 94, 68}},
    {"spawner", {40, 50, 64}},
    {"command_block", {180, 132, 106}},
    {"structure_block", {90, 74, 90}},
    {"jigsaw", {80, 70, 80}},
    {"skull", {190, 190, 180}},
    {"head", {160, 130, 100}},
    {"dragon_egg", {13, 9, 16}},
    {"conduit", {160, 140, 113}},
    {"turtle_egg", {229, 226, 192}},
    {"sea_pickle", {90, 98, 40}},
    {"shulker_box", {140, 97, 140}},
    {"carpet", {233, 236, 236}},
    {"wool", {233, 236, 236}},
    {"bed", {160, 39, 34}},
    {"banner", {200, 200, 196}},
    {"tripwire", {180, 180, 180}},
    {"campfire", {170, 110, 60}},
    // Plants
    {"red_mushroom", {200, 46, 45}},
    {"brown_mushroom", {149, 112, 81}},
    {"mushroom_stem", {203, 196, 185}},
    {"poppy", {200, 40, 30}},
    {"red_flower", {200, 40, 30}},
    {"rose", {190, 30, 40}},
    {"tulip", {220, 110, 90}},
    {"dandelion", {246, 214, 50}},
    {"yellow_flower", {246, 214, 50}},
    {"sunflower", {240, 190, 40}},
    {"orchid", {48, 160, 230}},
    {"cornflower", {80, 110, 220}},
    {"allium", {170, 110, 210}},
    {"lilac", {190, 140, 190}},
    {"peony", {226, 170, 210}},
    {"bluet", {220, 226, 220}},
    {"daisy", {226, 226, 216}},
    {"lily_of_the_valley", {230, 236, 230}},
    {"petals", {240, 170, 200}},
    {"dead_bush", {130, 90, 50}},
    {"deadbush", {130, 90, 50}},
    {"wheat", {190, 170, 70}},
    {"carrots", {90, 150, 50}},
    {"potatoes", {90, 150, 60}},
    {"beetroots", {110, 130, 60}},
    {"sugar_cane", {130, 180, 90}},
    {"reeds", {130, 180, 90}},
    {"coral", {200, 90, 140}},
    {"cocoa", {150, 88, 40}},
    {"lichen", {112, 130, 120}},
};

constexpr std::string_view kPlants[] = {
    "sapling",    "tulip",      "poppy",        "dandelion",    "orchid",      "allium",         "bluet",
    "daisy",      "cornflower", "lily_of",      "fern",         "short_grass", "tall_grass",     "tallgrass",
    "seagrass",   "dead_bush",  "deadbush",     "wheat",        "carrots",     "potatoes",       "beetroots",
    "kelp",       "sugar_cane", "reeds",        "cobweb",       "web",         "roots",          "lilac",
    "peony",      "rose",       "sunflower",    "flower",       "propagule",   "sprouts",        "bush",
    "petals",     "coral_fan",  "double_plant", "pumpkin_stem", "melon_stem",  "twisting_vines", "weeping_vines",
    "cave_vines", "dripleaf",   "sea_pickle",   "nether_wart",  "fire",        "pitcher",        "fungus",
    "cocoa",
};

Color Mix(const Color& one, const Color& other, float share) noexcept
{
    Color mixed{};
    for (size_t i = 0; i < mixed.size(); ++i)
    {
        mixed[i] =
            static_cast<uint8_t>(static_cast<float>(one[i]) * (1 - share) + static_cast<float>(other[i]) * share);
    }
    return mixed;
}

// A name, and what stands in brackets behind it
class Block
{
public:
    explicit Block(std::string_view text) noexcept
    {
        const size_t bracket = std::min(text.find('['), text.size());
        m_details = text.substr(bracket);
        m_name = text.substr(0, bracket);
        m_name.remove_prefix(m_name.find(':') + 1); // 0 if there is none
    }

    std::string_view Name() const noexcept { return m_name; }
    bool Has(std::string_view part) const noexcept { return m_name.find(part) != m_name.npos; }
    bool Ends(std::string_view end) const noexcept { return m_name.ends_with(end); }
    // Nothing if nobody has said so
    std::string_view operator[](std::string_view detail) const noexcept
    {
        for (size_t place = m_details.find(detail); place != m_details.npos; place = m_details.find(detail, place + 1))
        {
            const size_t end = place + detail.size();
            if (place > 0 && m_details[place - 1] != '_' && end < m_details.size() && m_details[end] == '=')
            {
                const std::string_view value = m_details.substr(end + 1);
                return value.substr(0, value.find_first_of(",]"));
            }
        }
        return {};
    }

private:
    std::string_view m_name;
    std::string_view m_details;
};

// Of the name without the one of a dye. Nothing if it has none.
const NamedColor* FindDye(const Block& block, std::string_view& rest) noexcept
{
    for (const NamedColor& dye : kDyes)
    {
        const std::string_view name = block.Name();
        if (name.starts_with(dye.name) && name.size() > dye.name.size() && name[dye.name.size()] == '_')
        {
            rest = name.substr(dye.name.size() + 1);
            if (std::ranges::find(kDyed, rest) != std::end(kDyed))
            {
                return &dye;
            }
        }
    }
    return nullptr;
}

template <size_t kCount>
const Color* FindKind(const NamedColor (&kinds)[kCount], const Block& block) noexcept
{
    // The name of one can be a part of another one, such as oak and dark_oak.
    const NamedColor* best = nullptr;
    for (const NamedColor& kind : kinds)
    {
        if (block.Has(kind.name) && (!best || kind.name.size() > best->name.size()))
        {
            best = &kind;
        }
    }
    return best ? &best->color : nullptr;
}

Color ColorOf(const Block& block) noexcept
{
    constexpr Color kUsualLeaves = {72, 112, 40};
    std::string_view rest;
    if (const NamedColor* const dye = FindDye(block, rest))
    {
        return rest == "terracotta"sv ? Mix(dye->color, {152, 94, 68}, 0.5f) : dye->color;
    }
    if (block.Has("leaves"sv) || block.Has("azalea"sv))
    {
        const Color* const known = FindKind(kLeaves, block);
        return known ? *known : kUsualLeaves;
    }
    const bool isLog = (block.Ends("_log"sv) || block.Ends("_wood"sv) || block.Ends("_stem"sv) ||
                        block.Ends("_hyphae"sv) || block.Ends("log"sv)) &&
                       !block.Has("stripped"sv);
    if (const Color* const bark = isLog ? FindKind(kBarks, block) : nullptr)
    {
        return *bark;
    }
    if (const Color* const wood =
            block.Has("nylium"sv) || block.Has("roots"sv) || block.Has("wart"sv) || block.Has("vines"sv)
                ? nullptr
                : FindKind(kWoods, block))
    {
        const bool isSapling = block.Has("sapling"sv) || block.Has("propagule"sv);
        return isSapling ? kUsualLeaves : *wood;
    }
    const auto* const known =
        std::ranges::find_if(kColors, [&](const NamedColor& color) { return block.Has(color.name); });
    if (known != std::end(kColors))
    {
        return known->color;
    }
    if (std::ranges::any_of(kPlants, [&](std::string_view plant) { return block.Has(plant); }) ||
        block.Has("grass"sv) || block.Has("vine"sv) || block.Has("lily"sv) || block.Has("algae"sv))
    {
        return {96, 144, 56};
    }
    // Things of other people, from which nobody can know what they look like. Different ones should be different.
    uint32_t hash = 2166136261;
    for (const char letter : block.Name())
    {
        hash = (hash ^ static_cast<uint8_t>(letter)) * 16777619;
    }
    const auto part = [&](int shift) { return static_cast<uint8_t>(90 + (hash >> shift & 127)); };
    return {part(0), part(8), part(16)};
}

// Thin things have a direction in which they are attached, or look.
Box PlateAt(std::string_view side, uint8_t thickness) noexcept
{
    const auto begin = static_cast<uint8_t>(16 - thickness);
    if (side == "up"sv)
    {
        return {{0, begin, 0}, {16, 16, 16}};
    }
    if (side == "north"sv)
    {
        return {{0, 0, 0}, {16, 16, thickness}};
    }
    if (side == "south"sv)
    {
        return {{0, 0, begin}, {16, 16, 16}};
    }
    if (side == "west"sv)
    {
        return {{0, 0, 0}, {thickness, 16, 16}};
    }
    if (side == "east"sv)
    {
        return {{begin, 0, 0}, {16, 16, 16}};
    }
    return {{0, 0, 0}, {16, thickness, 16}};
}

std::string_view OppositeOf(std::string_view side) noexcept
{
    constexpr std::pair<std::string_view, std::string_view> kSides[] = {
        {"north", "south"}, {"south", "north"}, {"west", "east"}, {"east", "west"}, {"up", "down"}, {"down", "up"},
    };
    const auto* const found = std::ranges::find(kSides, side, &std::pair<std::string_view, std::string_view>::first);
    return found != std::end(kSides) ? found->second : "north"sv;
}

// Fences, walls and panes reach to those next to them.
std::vector<Box> MakeArms(const Block& block, uint8_t post, uint8_t arm, uint8_t low, uint8_t high)
{
    const auto beginOf = [](uint8_t width) { return static_cast<uint8_t>(8 - width / 2); };
    const auto endOf = [](uint8_t width) { return static_cast<uint8_t>(8 + width / 2); };
    std::vector<Box> boxes = {{{beginOf(post), 0, beginOf(post)}, {endOf(post), 16, endOf(post)}}};
    const auto reaches = [&](std::string_view side) {
        const std::string_view value = block[side];
        return !value.empty() && value != "false"sv && value != "none"sv;
    };
    const uint8_t from = beginOf(arm);
    const uint8_t to = endOf(arm);
    if (reaches("west"sv) || reaches("east"sv))
    {
        const uint8_t begin = reaches("west"sv) ? 0 : from;
        const uint8_t end = reaches("east"sv) ? 16 : to;
        boxes.push_back({{begin, low, from}, {end, high, to}});
    }
    if (reaches("north"sv) || reaches("south"sv))
    {
        const uint8_t begin = reaches("north"sv) ? 0 : from;
        const uint8_t end = reaches("south"sv) ? 16 : to;
        boxes.push_back({{from, low, begin}, {to, high, end}});
    }
    return boxes;
}

std::vector<Box> BoxesOf(const Block& block)
{
    const auto flat = [](uint8_t height) { return std::vector<Box>{{{0, 0, 0}, {16, height, 16}}}; };
    const auto narrow = [](uint8_t width, uint8_t height) {
        const auto from = static_cast<uint8_t>(8 - width / 2);
        const auto to = static_cast<uint8_t>(8 + width / 2);
        return std::vector<Box>{{{from, 0, from}, {to, height, to}}};
    };
    const std::string_view facing = block["facing"];
    if (block.Name() == "air"sv || block.Ends("_air"sv) || block.Name() == "structure_void"sv ||
        block.Name() == "light"sv || block.Name() == "barrier"sv || block.Name() == "moving_piston"sv ||
        block.Name() == "piston_extension"sv)
    {
        return {};
    }
    if (block.Ends("slab"sv))
    {
        const std::string_view kind = block["type"];
        return kind == "double"sv ? flat(16) : kind == "top"sv ? std::vector<Box>{PlateAt("up"sv, 8)} : flat(8);
    }
    if (block.Ends("stairs"sv))
    {
        const bool isTurned = block["half"] == "top"sv;
        Box back = PlateAt(facing.empty() ? "north"sv : facing, 8);
        back.from[1] = isTurned ? 0 : 8;
        back.to[1] = isTurned ? 8 : 16;
        return {PlateAt(isTurned ? "up"sv : "down"sv, 8), back};
    }
    if (block.Ends("fence"sv))
    {
        return MakeArms(block, 4, 2, 6, 15);
    }
    if (block.Ends("wall"sv))
    {
        return MakeArms(block, 8, 6, 0, 14);
    }
    if (block.Ends("pane"sv) || block.Ends("bars"sv))
    {
        return MakeArms(block, 2, 2, 0, 16);
    }
    if (block.Ends("fence_gate"sv))
    {
        const bool isAcross = facing == "north"sv || facing == "south"sv || facing.empty();
        return {isAcross ? Box{{0, 5, 7}, {16, 16, 9}} : Box{{7, 5, 0}, {9, 16, 16}}};
    }
    if (block.Ends("trapdoor"sv))
    {
        const std::string_view closed = block["half"] == "top"sv ? "up"sv : "down"sv;
        return {PlateAt(block["open"] == "true"sv ? OppositeOf(facing) : closed, 3)};
    }
    if (block.Ends("door"sv))
    {
        return {PlateAt(OppositeOf(facing), 3)};
    }
    if (block.Name() == "snow"sv || block.Name() == "snow_layer"sv)
    {
        const std::string_view layers = block["layers"];
        return flat(static_cast<uint8_t>(layers.empty() ? 2 : std::clamp((layers[0] - '0') * 2, 2, 16)));
    }
    if (block.Has("carpet"sv) || block.Has("pressure_plate"sv) || block.Has("wire"sv) || block.Ends("rail"sv) ||
        block.Has("lily_pad"sv) || block.Has("waterlily"sv))
    {
        return flat(1);
    }
    if (block.Has("repeater"sv) || block.Has("comparator"sv))
    {
        return flat(3);
    }
    if (block.Has("ladder"sv) || block.Has("wall_sign"sv) || block.Name() == "vine"sv || block.Has("lichen"sv) ||
        block.Has("wall_banner"sv))
    {
        return {PlateAt(OppositeOf(facing), 1)};
    }
    if (block.Has("button"sv) || block.Has("lever"sv) || block.Has("hook"sv))
    {
        return narrow(6, 4);
    }
    if (block.Has("piston_head"sv))
    {
        return {PlateAt(facing, 4)};
    }
    if (block.Ends("bed"sv))
    {
        return flat(9);
    }
    if (block.Has("torch"sv) || block.Has("end_rod"sv) || block.Has("chain"sv) || block.Has("lightning_rod"sv) ||
        block.Has("sign"sv) || block.Has("banner"sv))
    {
        return narrow(2, block.Has("torch"sv) ? 10 : 16);
    }
    if (block.Has("candle"sv) || block.Has("pot"sv) && !block.Has("potato"sv) ||
        block.Ends("lantern"sv) && !block.Has("sea_"sv) && !block.Has("jack"sv))
    {
        return narrow(6, 8);
    }
    if (block.Has("skull"sv) || block.Ends("_head"sv) || block.Has("turtle_egg"sv))
    {
        return narrow(8, 8);
    }
    if (block.Name() == "bamboo"sv)
    {
        return narrow(4, 16);
    }
    if (block.Has("daylight_detector"sv) || block.Has("campfire"sv))
    {
        return flat(7);
    }
    const bool isPlant = std::ranges::any_of(kPlants, [&](std::string_view plant) { return block.Has(plant); });
    if ((isPlant || block.Name() == "grass"sv) && !block.Ends("block"sv) && !block.Has("rooted"sv))
    {
        return narrow(8, 12);
    }
    if (block.Ends("mushroom"sv))
    {
        return narrow(6, 8);
    }
    if (block.Has("chest"sv) || block.Has("cactus"sv))
    {
        return {{{1, 0, 1}, {15, 15, 15}}};
    }
    if (block.Has("water"sv) || block.Has("lava"sv) || block.Has("farmland"sv) || block.Has("path"sv))
    {
        return flat(15);
    }
    if (block.Has("enchanting_table"sv) || block.Ends("cake"sv) || block.Has("stonecutter"sv))
    {
        return flat(10);
    }
    return flat(16);
}

float OpacityOf(const Block& block) noexcept
{
    if (block.Has("water"sv) || block.Has("bubble_column"sv))
    {
        return 0.55f;
    }
    if ((block.Has("glass"sv) && !block.Has("tinted"sv)) || block.Has("web"sv))
    {
        return 0.4f;
    }
    const bool isPale =
        block.Has("portal"sv) || block.Name() == "ice"sv || block.Has("slime"sv) || block.Has("honey_"sv);
    return isPale ? 0.75f : 1.0f;
}

} // namespace

BlockLook LookOfBlock(std::string_view text)
{
    const Block block(text);
    BlockLook look{.color = ColorOf(block), .opacity = OpacityOf(block), .boxes = BoxesOf(block)};
    look.isWhole = look.opacity == 1 && std::ranges::any_of(look.boxes, [](const Box& box) {
                       return box.from == std::array<uint8_t, 3>{} && box.to == std::array<uint8_t, 3>{16, 16, 16};
                   });
    return look;
}

std::string NameOfOldBlock(int number, int details)
{
    static constexpr std::string_view kNames[] = {
        "air",
        "stone",
        "grass_block",
        "dirt",
        "cobblestone",
        "planks",
        "sapling",
        "bedrock",
        "water",
        "water",
        "lava",
        "lava",
        "sand",
        "gravel",
        "gold_ore",
        "iron_ore",
        "coal_ore",
        "log",
        "leaves",
        "sponge",
        "glass",
        "lapis_ore",
        "lapis_block",
        "dispenser",
        "sandstone",
        "note_block",
        "red_bed",
        "golden_rail",
        "detector_rail",
        "sticky_piston",
        "cobweb",
        "tallgrass",
        "dead_bush",
        "piston",
        "piston_head",
        "wool",
        "piston_extension",
        "dandelion",
        "poppy",
        "brown_mushroom",
        "red_mushroom",
        "gold_block",
        "iron_block",
        "double_stone_slab",
        "stone_slab",
        "bricks",
        "tnt",
        "bookshelf",
        "mossy_cobblestone",
        "obsidian",
        "torch",
        "fire",
        "spawner",
        "oak_stairs",
        "chest",
        "redstone_wire",
        "diamond_ore",
        "diamond_block",
        "crafting_table",
        "wheat",
        "farmland",
        "furnace",
        "furnace",
        "oak_sign",
        "oak_door",
        "ladder",
        "rail",
        "cobblestone_stairs",
        "oak_wall_sign",
        "lever",
        "stone_pressure_plate",
        "iron_door",
        "oak_pressure_plate",
        "redstone_ore",
        "redstone_ore",
        "redstone_torch",
        "redstone_torch",
        "stone_button",
        "snow",
        "ice",
        "snow_block",
        "cactus",
        "clay",
        "sugar_cane",
        "jukebox",
        "oak_fence",
        "pumpkin",
        "netherrack",
        "soul_sand",
        "glowstone",
        "nether_portal",
        "jack_o_lantern",
        "cake",
        "repeater",
        "repeater",
        "stained_glass",
        "oak_trapdoor",
        "infested_stone",
        "stone_bricks",
        "brown_mushroom_block",
        "red_mushroom_block",
        "iron_bars",
        "glass_pane",
        "melon",
        "pumpkin_stem",
        "melon_stem",
        "vine",
        "oak_fence_gate",
        "brick_stairs",
        "stone_brick_stairs",
        "mycelium",
        "lily_pad",
        "nether_bricks",
        "nether_brick_fence",
        "nether_brick_stairs",
        "nether_wart",
        "enchanting_table",
        "brewing_stand",
        "cauldron",
        "end_portal",
        "end_portal_frame",
        "end_stone",
        "dragon_egg",
        "redstone_lamp",
        "redstone_lamp",
        "double_wooden_slab",
        "wooden_slab",
        "cocoa",
        "sandstone_stairs",
        "emerald_ore",
        "ender_chest",
        "tripwire_hook",
        "tripwire",
        "emerald_block",
        "spruce_stairs",
        "birch_stairs",
        "jungle_stairs",
        "command_block",
        "beacon",
        "cobblestone_wall",
        "flower_pot",
        "carrots",
        "potatoes",
        "oak_button",
        "skull",
        "anvil",
        "chest",
        "light_weighted_pressure_plate",
        "heavy_weighted_pressure_plate",
        "comparator",
        "comparator",
        "daylight_detector",
        "redstone_block",
        "nether_quartz_ore",
        "hopper",
        "quartz_block",
        "quartz_stairs",
        "activator_rail",
        "dropper",
        "terracotta",
        "stained_glass_pane",
        "leaves2",
        "log2",
        "acacia_stairs",
        "dark_oak_stairs",
        "slime_block",
        "barrier",
        "iron_trapdoor",
        "prismarine",
        "sea_lantern",
        "hay_block",
        "carpet",
        "terracotta_block",
        "coal_block",
        "packed_ice",
        "double_plant",
        "white_banner",
        "white_wall_banner",
        "daylight_detector",
        "red_sandstone",
        "red_sandstone_stairs",
        "double_red_sandstone_slab",
        "red_sandstone_slab",
        "spruce_fence_gate",
        "birch_fence_gate",
        "jungle_fence_gate",
        "dark_oak_fence_gate",
        "acacia_fence_gate",
        "spruce_fence",
        "birch_fence",
        "jungle_fence",
        "dark_oak_fence",
        "acacia_fence",
        "spruce_door",
        "birch_door",
        "jungle_door",
        "acacia_door",
        "dark_oak_door",
        "end_rod",
        "chorus_plant",
        "chorus_flower",
        "purpur_block",
        "purpur_pillar",
        "purpur_stairs",
        "double_purpur_slab",
        "purpur_slab",
        "end_stone_bricks",
        "beetroots",
        "dirt_path",
        "end_portal",
        "command_block",
        "command_block",
        "ice",
        "magma_block",
        "nether_wart_block",
        "red_nether_bricks",
        "bone_block",
        "structure_void",
        "observer",
    };
    constexpr int kFirstShulkerBox = 219;
    constexpr int kFirstGlazed = 235;
    constexpr int kConcrete = 251;
    const auto dyed = [](int color, std::string_view kind) {
        return std::string(kDyes[color & 15].name) + "_" + std::string(kind);
    };
    const auto wooden = [&](int kind, std::string_view what) {
        return std::string(kWoods[std::clamp(kind, 0, 5)].name) + "_" + std::string(what);
    };
    if (number >= kConcrete)
    {
        return number <= kConcrete + 1 ? dyed(details, "concrete") : "structure_block";
    }
    if (number >= kFirstShulkerBox)
    {
        return number >= kFirstGlazed ? dyed(number - kFirstGlazed, "glazed_terracotta")
                                      : dyed(number - kFirstShulkerBox, "shulker_box");
    }
    const std::string_view name =
        number >= 0 && static_cast<size_t>(number) < std::size(kNames) ? kNames[number] : "unknown"sv;
    for (const std::string_view kind :
         {"wool"sv, "stained_glass"sv, "terracotta"sv, "stained_glass_pane"sv, "carpet"sv})
    {
        if (name == kind)
        {
            return dyed(details, kind);
        }
    }
    const bool isTop = (details & 8) != 0;
    if (name == "stone"sv)
    {
        constexpr std::string_view kStones[] = {"stone",   "granite",  "granite", "diorite",
                                                "diorite", "andesite", "andesite"};
        return std::string(kStones[std::clamp(details, 0, 6)]);
    }
    if (name == "dirt"sv || name == "sand"sv)
    {
        return name == "sand"sv ? (details == 1 ? "red_sand" : "sand")
               : details == 1   ? "coarse_dirt"
               : details == 2   ? "podzol"
                                : "dirt";
    }
    if (name == "planks"sv || name == "sapling"sv)
    {
        return wooden(details & 7, name);
    }
    if (name == "log"sv || name == "leaves"sv)
    {
        return wooden(details & 3, name);
    }
    if (name == "log2"sv || name == "leaves2"sv)
    {
        return wooden(4 + (details & 1), name == "log2"sv ? "log" : "leaves");
    }
    if (name == "wooden_slab"sv || name == "double_wooden_slab"sv)
    {
        return wooden(details & 7, "slab") +
               (name == "wooden_slab"sv ? isTop ? "[type=top]" : "[type=bottom]" : "[type=double]");
    }
    if (name == "stone_slab"sv || name == "double_stone_slab"sv)
    {
        constexpr std::string_view kStones[] = {"smooth_stone", "sandstone",   "oak",          "cobblestone",
                                                "brick",        "stone_brick", "nether_brick", "quartz"};
        return std::string(kStones[details & 7]) + "_slab" +
               (name == "stone_slab"sv ? isTop ? "[type=top]" : "[type=bottom]" : "[type=double]");
    }
    if (name.ends_with("_slab"sv))
    {
        const bool isDouble = name.starts_with("double_"sv);
        return std::string(isDouble ? name.substr(7) : name) + (isDouble ? "[type=double]"
                                                                : isTop  ? "[type=top]"
                                                                         : "[type=bottom]");
    }
    if (name.ends_with("_stairs"sv))
    {
        constexpr std::string_view kSides[] = {"east", "west", "south", "north"};
        return std::string(name) + "[facing=" + std::string(kSides[details & 3]) +
               ",half=" + ((details & 4) != 0 ? "top]" : "bottom]");
    }
    if (name == "ladder"sv || name.ends_with("_wall_sign"sv))
    {
        constexpr std::string_view kSides[] = {"north", "south", "west", "east"};
        return std::string(name) + "[facing=" + std::string(kSides[(details - 2) & 3]) + "]";
    }
    if (name == "snow"sv)
    {
        return "snow[layers=" + std::to_string((details & 7) + 1) + "]";
    }
    if (name == "terracotta_block"sv)
    {
        return "terracotta";
    }
    return std::string(name);
}

} // namespace lc
