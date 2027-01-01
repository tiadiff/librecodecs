#pragma once

// Reads models: what 3D printers get and scanners make, which are .stl, .obj, .ply and .3mf files, and those for the
// screen, .glb and .fbx files. All of them only describe a surface, which consists of triangles.

#include "common/input_stream.h"
#include "image/picture.h"

#include <array>
#include <optional>

namespace lc
{

class ZipFile;

struct Model
{
    using Point = std::array<float, 3>;
    using Color = std::array<uint8_t, 3>; // red, green and blue
    // Of everything whose colour nobody knows, which is most of it
    static constexpr Color kPlastic = {142, 170, 204};

    struct Triangle
    {
        std::array<Point, 3> corners{};
        Color color{};
    };
    // What a triangle has besides, if the model is for the screen
    struct Cover
    {
        std::array<Point, 3> normals{};               // at the corners. Nothing if it is flat.
        std::array<std::array<float, 2>, 3> places{}; // of the corners on the picture, from 0 to 1
        size_t material = 0;
    };
    struct Material
    {
        enum class Outside : uint8_t // What there is when the picture ends
        {
            Again,
            Mirrored,
            Edge,
        };
        std::array<Outside, 2> outside{};
        int picture = -1;    // The colours are multiplied with it.
        float opacity = 1;   // below 1 if something behind it can be seen
        float threshold = 0; // What is more transparent in the picture than this is a hole. 1 if there are no holes.
        bool isOneSided = false;
    };
    // The axis that goes up. Printers build along the third one, but programs for the screen often use the second one.
    enum class Up : uint8_t
    {
        Third,
        MaybeThird,
        MaybeSecond,
        Second,
    };
    std::vector<Triangle> triangles;
    std::vector<Cover> covers; // of all triangles, or none
    std::vector<Material> materials;
    std::vector<Picture> pictures;
    bool isCloud = false; // There are only points, and a triangle for each of them whose corners are the same.
    Up up = Up::Third;
};

// Where the three axes and the middle of something go. This turns it, moves it, and makes it larger.
struct Placement
{
    std::array<Model::Point, 4> to = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}}};

    Model::Point Move(const Model::Point& point) const noexcept;
    // First this one, and then another
    Placement Then(const Placement& next) const noexcept;
};

// Nothing if it is something else. Throws when a part is missing.
std::optional<Model> ReadModel(InputStream& input);

// Files with the format 3MF are archives.
bool HasModel(const ZipFile& archive) noexcept;
Model ReadModel(const ZipFile& archive);

} // namespace lc
