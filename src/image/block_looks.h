#pragma once

// What the blocks of Minecraft look like from far away. Their pictures belong to the game, so this only knows which
// colour they have and how much space they fill.

#include "image/model_file.h"

#include <string>
#include <string_view>

namespace lc
{

struct BlockLook
{
    // From one corner to the other, in 16 parts of a block. The second axis goes up.
    struct Box
    {
        std::array<uint8_t, 3> from{};
        std::array<uint8_t, 3> to = {16, 16, 16};
    };
    Model::Color color = Model::kPlastic;
    float opacity = 1;
    std::vector<Box> boxes; // Nothing if nobody can see it.
    bool isWhole = false;   // It fills all of the block, so that nobody can see what is behind it.
};

// "minecraft:oak_stairs[facing=east,half=top]", for example. Unknown ones have a colour that depends on the name.
BlockLook LookOfBlock(std::string_view block);

// The same for the numbers that blocks had in the first years. Each of them has a second number with details.
std::string NameOfOldBlock(int number, int details);

} // namespace lc
