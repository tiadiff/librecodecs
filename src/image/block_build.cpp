#include "pch.h"

#include "common/unpack.h"
#include "image/block_build.h"
#include "image/block_looks.h"
#include "image/model_builder.h"
#include "image/nbt_file.h"

#include <algorithm>
#include <bit>
#include <map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

using Place = std::array<int, 3>; // to the east, up, and to the south

class BlockBuild
{
public:
    Model Read(const Tag& root)
    {
        // Some have another group around everything.
        const Tag& inside = root["Schematic"].IsNothing() ? root : root["Schematic"];
        if (!inside["Regions"].IsNothing())
        {
            ReadRegions(inside["Regions"]);
        }
        else if (!inside["structure"].IsNothing())
        {
            ReadStructureOfPhone(inside);
        }
        else if (!inside["size"].IsNothing())
        {
            ReadStructure(inside);
        }
        else
        {
            ReadSchematic(inside);
        }
        return std::move(m_builder).Finish(Model::Up::Second);
    }

private:
    // --- What is where ----------------------------------------------------------------------------------------------

    struct Part
    {
        Place size{};
        std::vector<uint16_t> blocks; // from the west to the east, then to the south, and then up
        // Those of Litematica can be so large that they stay packed: as many bits for each block as the largest number
        // of the palette needs, without any space between them.
        const Tag* states = nullptr;
        size_t bits = 0;
        std::vector<uint16_t> palette;

        uint16_t At(size_t index) const noexcept
        {
            if (!states)
            {
                return blocks[index];
            }
            const size_t bit = index * bits;
            const size_t shift = bit % 64;
            uint64_t number = static_cast<uint64_t>(states->NumberAt(bit / 64)) >> shift;
            if (shift + bits > 64)
            {
                number |= static_cast<uint64_t>(states->NumberAt(bit / 64 + 1)) << (64 - shift);
            }
            number &= (uint64_t{1} << bits) - 1;
            return number < palette.size() ? palette[static_cast<size_t>(number)] : uint16_t{0};
        }
        size_t IndexOf(int x, int y, int z) const noexcept
        {
            return (static_cast<size_t>(y) * static_cast<size_t>(size[2]) + static_cast<size_t>(z)) *
                       static_cast<size_t>(size[0]) +
                   static_cast<size_t>(x);
        }
    };

    static Part MakePart(int64_t width, int64_t height, int64_t length, int64_t most = 64'000'000)
    {
        constexpr int64_t kLongest = 10'000;
        Require(width > 0 && height > 0 && length > 0);
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE),
                    width > kLongest || height > kLongest || length > kLongest || width * height * length > most);
        return {.size = {static_cast<int>(width), static_cast<int>(height), static_cast<int>(length)}};
    }

    static Part MakeEmptyPart(int64_t width, int64_t height, int64_t length)
    {
        Part part = MakePart(width, height, length);
        part.blocks.resize(static_cast<size_t>(width * height * length));
        return part;
    }

    // The number of a kind of block. 0 is nothing.
    uint16_t NumberOf(const std::string& block)
    {
        const auto [known, isNew] = m_numbers.try_emplace(block);
        if (isNew)
        {
            BlockLook look = LookOfBlock(block);
            constexpr size_t kMostKinds = 65'000;
            if (!look.boxes.empty() && m_looks.size() < kMostKinds)
            {
                known->second = static_cast<uint16_t>(m_looks.size());
                m_looks.push_back(std::move(look));
            }
        }
        return known->second;
    }

    // A block with its details, which are in a group of texts
    static std::string NameOf(const Tag& state)
    {
        std::string name(state["Name"].Text());
        std::string details;
        for (const Tag& detail : state["Properties"].Items())
        {
            details += (details.empty() ? "" : ",") + std::string(detail.Name()) + "=" + std::string(detail.Text());
        }
        return details.empty() ? name : name + "[" + details + "]";
    }

    std::vector<uint16_t> ReadPalette(const Tag& palette)
    {
        std::vector<uint16_t> numbers;
        std::ranges::transform(palette.Items(), std::back_inserter(numbers),
                               [&](const Tag& state) { return NumberOf(NameOf(state)); });
        return numbers;
    }

    // --- Litematica -------------------------------------------------------------------------------------------------

    void ReadRegions(const Tag& regions)
    {
        for (const Tag& region : regions.Items())
        {
            const auto numbersOf = [](const Tag& place) {
                return std::array{place["x"].Number(), place["y"].Number(), place["z"].Number()};
            };
            const auto size = numbersOf(region["Size"]);
            const auto place = numbersOf(region["Position"]);
            std::vector<uint16_t> palette = ReadPalette(region["BlockStatePalette"]);
            if (palette.empty() || std::ranges::find(size, 0) != size.end())
            {
                continue;
            }
            constexpr int64_t kMostPacked = 400'000'000;
            Part part = MakePart(std::abs(size[0]), std::abs(size[1]), std::abs(size[2]), kMostPacked);
            part.states = &region["BlockStates"];
            part.bits = static_cast<size_t>(std::max(std::bit_width(palette.size() - 1), 2));
            part.palette = std::move(palette);
            // Nothing is behind the end.
            const size_t all = static_cast<size_t>(part.size[0]) * static_cast<size_t>(part.size[1]) *
                               static_cast<size_t>(part.size[2]);
            Require(all * part.bits <= (part.states->Count() + 1) * 64);
            // With a negative size, it goes the other way from its place.
            Place corner{};
            for (size_t axis = 0; axis < corner.size(); ++axis)
            {
                const int64_t begin = place[axis] + (size[axis] < 0 ? size[axis] + 1 : 0);
                corner[axis] = static_cast<int>(std::clamp<int64_t>(begin, -100'000, 100'000));
            }
            AddPart(part, corner);
        }
    }

    // --- WorldEdit --------------------------------------------------------------------------------------------------

    void ReadSchematic(const Tag& root)
    {
        // These numbers go up to 65535.
        const auto sizeOf = [&](std::string_view name) { return root[name].Number() & 0xffff; };
        Part part = MakeEmptyPart(sizeOf("Width"), sizeOf("Height"), sizeOf("Length"));
        const Tag& blocks = root["Blocks"];
        const Tag& palette = root["Palette"].IsNothing() ? blocks["Palette"] : root["Palette"];
        if (palette.IsNothing())
        {
            ReadOldBlocks(root, part);
            AddPart(part, {});
            return;
        }
        std::vector<uint16_t> numbers;
        for (const Tag& block : palette.Items())
        {
            const int64_t number = block.Number();
            constexpr int64_t kMost = 100'000;
            if (number >= 0 && number < kMost)
            {
                numbers.resize(std::max(numbers.size(), static_cast<size_t>(number) + 1));
                numbers[static_cast<size_t>(number)] = NumberOf(std::string(block.Name()));
            }
        }
        // Every byte has 7 bits of a number, and says whether there are more.
        const Tag& data = root["BlockData"].IsNothing() ? blocks["Data"] : root["BlockData"];
        size_t place = 0;
        for (size_t i = 0; i < part.blocks.size() && place < data.Count(); ++i)
        {
            uint32_t number = 0;
            for (int shift = 0; shift < 32 && place < data.Count(); shift += 7)
            {
                const auto byte = static_cast<uint32_t>(data.NumberAt(place++) & 0xff);
                number |= (byte & 0x7f) << shift;
                if (byte < 0x80)
                {
                    break;
                }
            }
            part.blocks[i] = number < numbers.size() ? numbers[number] : uint16_t{0};
        }
        AddPart(part, {});
    }

    void ReadOldBlocks(const Tag& root, Part& part)
    {
        std::map<int64_t, std::string_view> names; // of those that are not from the game
        for (const Tag& name : root["SchematicaMapping"].Items())
        {
            names.insert_or_assign(name.Number(), name.Name());
        }
        const Tag& blocks = root["Blocks"];
        const Tag& details = root["Data"];
        const Tag& more = root["AddBlocks"]; // 4 bits for each
        Require(blocks.Count() > 0);
        std::map<int, uint16_t> known;
        for (size_t i = 0; i < std::min(part.blocks.size(), blocks.Count()); ++i)
        {
            const auto high = static_cast<int>(more.NumberAt(i / 2) >> (i % 2 == 0 ? 0 : 4) & 15);
            const int number = static_cast<int>(blocks.NumberAt(i) & 0xff) | high << 8;
            const auto detail = static_cast<int>(details.NumberAt(i) & 15);
            const auto [found, isNew] = known.try_emplace(number << 4 | detail);
            if (isNew)
            {
                constexpr int kEndOfGame = 256;
                const auto name = names.find(number);
                const bool isOther = number >= kEndOfGame && name != names.end();
                found->second = NumberOf(isOther ? std::string(name->second) : NameOfOldBlock(number, detail));
            }
            part.blocks[i] = found->second;
        }
    }

    // --- The game ---------------------------------------------------------------------------------------------------

    void ReadStructure(const Tag& root)
    {
        const Tag& size = root["size"];
        Part part = MakeEmptyPart(size.NumberAt(0), size.NumberAt(1), size.NumberAt(2));
        const std::vector<uint16_t> palette =
            ReadPalette(root["palette"].IsNothing() ? root["palettes"][size_t{0}] : root["palette"]);
        for (const Tag& block : root["blocks"].Items())
        {
            const Tag& place = block["pos"];
            const auto isInside = [&](size_t axis) {
                return place.NumberAt(axis) >= 0 && place.NumberAt(axis) < part.size[axis];
            };
            const auto state = static_cast<size_t>(std::max<int64_t>(block["state"].Number(), 0));
            if (isInside(0) && isInside(1) && isInside(2) && state < palette.size())
            {
                const auto at = [&](size_t axis) { return static_cast<int>(place.NumberAt(axis)); };
                part.blocks[part.IndexOf(at(0), at(1), at(2))] = palette[state];
            }
        }
        AddPart(part, {});
    }

    // Phones and consoles have other names for some details.
    static std::string NameOfPhone(const Tag& block)
    {
        const Tag& states = block["states"];
        std::string name(block["name"].Text());
        name.erase(0, name.find(':') + 1);
        std::string color(states["color"].Text());
        color = color == "silver" ? "light_gray" : color;
        name = color.empty() ? name : color + "_" + name;
        constexpr std::string_view kSides[] = {"east", "west", "south", "north"};
        const Tag& side = states["weirdo_direction"]; // It is really called like this.
        const Tag& half = states["minecraft:vertical_half"];
        const bool isTop =
            states["upside_down_bit"].Number() != 0 || states["top_slot_bit"].Number() != 0 || half.Text() == "top"sv;
        const std::string facing = side.IsNothing() ? std::string(states["minecraft:cardinal_direction"].Text())
                                                    : std::string(kSides[side.Number() & 3]);
        return name + "[facing=" + (facing.empty() ? "north" : facing) + ",half=" + (isTop ? "top" : "bottom") +
               ",type=" + (isTop ? "top" : "bottom") + "]";
    }

    void ReadStructureOfPhone(const Tag& root)
    {
        const Tag& size = root["size"];
        Part part = MakeEmptyPart(size.NumberAt(0), size.NumberAt(1), size.NumberAt(2));
        const Tag& structure = root["structure"];
        std::vector<uint16_t> palette;
        for (const Tag& block : structure["palette"]["default"]["block_palette"].Items())
        {
            palette.push_back(NumberOf(NameOfPhone(block)));
        }
        const Tag& blocks = structure["block_indices"][size_t{0}];
        size_t index = 0;
        for (int x = 0; x < part.size[0]; ++x)
        {
            for (int y = 0; y < part.size[1]; ++y)
            {
                for (int z = 0; z < part.size[2]; ++z, ++index)
                {
                    const int64_t number = blocks.NumberAt(index);
                    const bool isKnown = number >= 0 && number < static_cast<int64_t>(palette.size());
                    part.blocks[part.IndexOf(x, y, z)] = isKnown ? palette[static_cast<size_t>(number)] : uint16_t{0};
                }
            }
        }
        AddPart(part, {});
    }

    // --- What it looks like -----------------------------------------------------------------------------------------

    void AddPart(const Part& part, const Place& corner)
    {
        constexpr size_t kEnough = 6'000'000; // The rest would not make the picture better.
        const auto width = static_cast<size_t>(part.size[0]);
        const auto length = static_cast<size_t>(part.size[2]);
        const size_t all = width * static_cast<size_t>(part.size[1]) * length;
        const bool isPacked = part.states && part.palette[0] == 0;
        for (size_t index = 0; index < all && m_builder.Count() < kEnough;)
        {
            // Most of a large one is air, whose number is usually 0. The last one can go on in the next word.
            const size_t bit = index * part.bits;
            if (isPacked && bit % 64 + part.bits <= 64 && part.states->NumberAt(bit / 64) == 0)
            {
                index = (bit / 64 + 1) * 64 / part.bits;
                continue;
            }
            if (const uint16_t block = part.At(index); block != 0)
            {
                const Place place = {static_cast<int>(index % width), static_cast<int>(index / width / length),
                                     static_cast<int>(index / width % length)};
                AddBlock(part, place, block, corner);
            }
            ++index;
        }
    }

    uint16_t BlockAt(const Part& part, const Place& place) const noexcept
    {
        for (size_t axis = 0; axis < place.size(); ++axis)
        {
            if (place[axis] < 0 || place[axis] >= part.size[axis])
            {
                return 0;
            }
        }
        return part.At(part.IndexOf(place[0], place[1], place[2]));
    }

    void AddBlock(const Part& part, const Place& place, uint16_t number, const Place& corner)
    {
        const BlockLook& look = m_looks[number];
        // Two of the same kind are never exactly the same, because their pictures are not plain.
        const uint32_t mixed = (static_cast<uint32_t>(place[0]) * 73'856'093U) ^
                               (static_cast<uint32_t>(place[1]) * 19'349'663U) ^
                               (static_cast<uint32_t>(place[2]) * 83'492'791U);
        const float light = 0.94f + 0.12f * static_cast<float>(mixed >> 13 & 255) / 255;
        Model::Color color{};
        std::ranges::transform(look.color, color.begin(), [&](uint8_t each) {
            return static_cast<uint8_t>(std::min(static_cast<float>(each) * light, 255.0f));
        });
        for (size_t axis = 0; axis < 3; ++axis)
        {
            for (const bool isFar : {false, true})
            {
                Place next = place;
                next[axis] += isFar ? 1 : -1;
                const uint16_t other = BlockAt(part, next);
                const bool isHidden = m_looks[other].isWhole || (other == number && look.opacity < 1);
                for (const BlockLook::Box& box : look.boxes)
                {
                    const bool isAtEdge = isFar ? box.to[axis] == 16 : box.from[axis] == 0;
                    if (!isAtEdge || !isHidden)
                    {
                        AddFace(box, axis, isFar, place, corner, color, look.opacity);
                    }
                }
            }
        }
    }

    void AddFace(const BlockLook::Box& box, size_t axis, bool isFar, const Place& place, const Place& corner,
                 const Model::Color& color, float opacity)
    {
        const size_t right = (axis + 1) % 3;
        const size_t up = (axis + 2) % 3;
        const auto pointAt = [&](bool isRight, bool isUp) {
            std::array<uint8_t, 3> parts = isFar ? box.to : box.from;
            parts[right] = isRight ? box.to[right] : box.from[right];
            parts[up] = isUp ? box.to[up] : box.from[up];
            Model::Point point{};
            for (size_t i = 0; i < point.size(); ++i)
            {
                point[i] = static_cast<float>(corner[i] + place[i]) + static_cast<float>(parts[i]) / 16;
            }
            return point;
        };
        const Model::Point first = pointAt(false, false);
        const Model::Point second = pointAt(isFar, !isFar);
        const Model::Point third = pointAt(true, true);
        const Model::Point last = pointAt(!isFar, isFar);
        m_builder.Add({first, second, third}, color, opacity);
        m_builder.Add({first, third, last}, color, opacity);
    }

    std::map<std::string, uint16_t> m_numbers;
    std::vector<BlockLook> m_looks = std::vector<BlockLook>(1); // The first one is nothing.
    ModelBuilder m_builder;
};

// A group without a name or with a short one, and what is in it
bool IsGroup(std::span<const uint8_t> data, bool isLowestFirst) noexcept
{
    constexpr uint8_t kGroup = 10;
    constexpr uint8_t kLastKind = 12;
    if (data.size() < 8 || data[0] != kGroup)
    {
        return false;
    }
    const size_t length = isLowestFirst ? data[1] | data[2] << 8 : data[1] << 8 | data[2];
    return length < 40 && data.size() > length + 6 && data[length + 3] <= kLastKind && data[length + 3] != 0;
}

bool IsFromPhone(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()),
                                std::min<size_t>(beginning.size(), 64));
    return IsGroup(beginning, true) && text.find("format_version"sv) != text.npos;
}

} // namespace

bool IsBlockBuild(std::span<const uint8_t> beginning)
{
    constexpr size_t kEnough = 100;
    return IsFromPhone(beginning) || (IsPacked(beginning) && IsGroup(UnpackBeginning(beginning, kEnough), false));
}

Model ReadBlockBuild(std::span<const uint8_t> file)
{
    constexpr size_t kLongest = 1 << 30;
    if (IsFromPhone(file))
    {
        return BlockBuild().Read(Tag::Parse(file, true));
    }
    const std::vector<uint8_t> data = Unpack(file, kLongest);
    return BlockBuild().Read(Tag::Parse(data));
}

} // namespace lc
