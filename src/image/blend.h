#pragma once

// Puts pixels on top of others, in all the ways that GIMP knows. See https://docs.gimp.org for what they look like, and
// https://developer.gimp.org/core/standards/xcf for their numbers.

namespace lc
{

// As a screen wants them, from 0 to 1.
struct BlendPixel
{
    float red = 0;
    float green = 0;
    float blue = 0;
    float opacity = 0;
};

struct BlendRule
{
    // Where colours are mixed. A profile of the picture is not taken into account.
    enum class Space : uint8_t
    {
        Light, // as eyes see from far away
        Screen,
        Lab, // by brightness and tone
    };

    // What can be seen where only one of them is.
    enum class Area : uint8_t
    {
        Both,
        Below,
        Above,
        Common,
    };

    int mode = 0;
    Space blend = Space::Screen;
    Space composite = Space::Screen;
    Area area = Area::Both;
    bool isLimited = false; // to colours that a screen can show, as in older versions of GIMP

    // Also where there is nothing above it.
    bool HidesWhatIsBelow() const noexcept { return area == Area::Above || area == Area::Common; }

    // From the numbers in a file. Those that are 0 are not there.
    static BlendRule Create(int mode, int blendSpace, int compositeSpace, int compositeMode) noexcept;
};

float ToLight(float value) noexcept;
float ToScreen(float light) noexcept;

void Blend(std::span<BlendPixel> below, std::span<const BlendPixel> above, const BlendRule& rule) noexcept;

} // namespace lc
