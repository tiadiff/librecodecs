#pragma once

// Reads scans that look like photos from every side, which apps for phones make. They consist of many small clouds,
// each with a place, a size, a direction and a colour, and are known as Gaussian splats. There are many formats for
// them: .splat, .spz, .ksplat, .sog, and .ply files, of which some are packed.

#include "common/input_stream.h"

#include <array>
#include <optional>

namespace lc
{

class ZipFile;

struct Splats
{
    struct Splat
    {
        std::array<float, 3> place{};
        std::array<float, 3> size{};    // along its own three axes
        std::array<int8_t, 4> turn{};   // how these are turned. The number for the angle comes last.
        std::array<uint8_t, 4> color{}; // red, green and blue, and how much is seen of it
    };
    std::vector<Splat> splats;
    bool isUpright = false; // The second axis goes up. Otherwise it goes down, and the third one away from the viewer.
};

// Nothing if it is something else. Throws when a part is missing.
std::optional<Splats> ReadSplats(InputStream& input, const wchar_t* name);

// The format .sog is an archive with pictures, whose pixels are numbers.
bool HasSplats(const ZipFile& archive) noexcept;
Splats ReadSplats(const ZipFile& archive);

} // namespace lc
