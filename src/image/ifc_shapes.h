#pragma once

// The bodies in models of buildings. Most of them are areas that somebody has pulled through the room, often with parts
// that are cut off. Others are only surfaces.

#include "image/ifc_curves.h"
#include "image/model_file.h"

#include <map>
#include <optional>
#include <unordered_map>

namespace lc::ifc
{

struct Look
{
    Model::Color color{};
    float opacity = 1;
};

struct Shape
{
    step::Solid solid;
    std::optional<Look> look;         // Nothing if it has none of its own.
    std::vector<Model::Color> colors; // of every facet, or none
};

class ShapeReader
{
public:
    explicit ShapeReader(File& file);

    // What something in the list of a representation looks like. Nothing if it has no surface.
    std::vector<Shape> Read(uint32_t id, int depth = 0);
    // What to cut out of other bodies
    std::vector<step::Block> ReadTool(uint32_t id, int depth = 0);
    // How something with this style looks, which can also be the style of a material
    std::optional<Look> FindLook(uint32_t style, int depth = 0) const;

private:
    void ReadLooks();
    void ReadColorsOfFaces();
    std::vector<Shape> ReadWithoutLook(uint32_t id, const Entity& item, int depth);
    std::vector<Shape> ReadMapped(const Entity& item, int depth);
    std::vector<Shape> ReadDifference(const Entity& item, int depth);
    step::Solid ReadPulled(const Entity& item);
    step::Solid ReadSwept(const Entity& item);
    step::Solid ReadSimple(const Entity& item);
    step::Solid ReadPlane(const Entity& item);
    step::Solid ReadRound(uint32_t id);
    void AddFaces(uint32_t id, step::Solid& solid, int depth);
    void AddFace(const Entity& face, step::Solid& solid);
    step::Facet ReadLoop(const Entity& loop);
    Shape ReadFaceSet(uint32_t id, const Entity& set);

    File& m_file;
    std::unordered_map<uint32_t, Look> m_looks;                       // of things in a representation
    std::unordered_map<uint32_t, std::vector<Model::Color>> m_colors; // of the faces of others
    std::map<uint32_t, std::vector<Shape>> m_mapped;                  // of representations that are used more than once
    std::vector<uint32_t> m_open; // what it is reading. Nothing can be a part of itself.
};

} // namespace lc::ifc
