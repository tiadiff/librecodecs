#pragma once

// Puts models for the screen together, whose surface can be round and sheer.

#include "image/model_file.h"

namespace lc
{

using Corners = std::array<Model::Point, 3>;

class ModelBuilder
{
public:
    // The normals are those of the corners. The surface is flat if there are none.
    void Add(const Corners& corners, const Model::Color& color, float opacity = 1, const Corners& normals = {});
    size_t Count() const noexcept { return m_model.triangles.size(); }
    // Throws when there is nothing to see.
    Model Finish(Model::Up up) &&;

private:
    Model m_model;
};

// Faces with any number of corners, which are points that they share
struct Surface
{
    static constexpr uint32_t kEnd = UINT32_MAX; // behind the corners of a face

    std::vector<Model::Point> points;
    std::vector<uint32_t> corners;
    std::vector<Model::Color> faceColors;   // One is for all of them.
    std::vector<Model::Color> cornerColors; // as many as there are corners, with one for every end, or none
    std::vector<uint32_t> groups;           // Faces with a common bit are round where they meet. None, or one for each.
    float crease = 0;                       // or those with a smaller angle between them, in radians
    float opacity = 1;
};

void AddSurface(ModelBuilder& builder, const Surface& surface, const Placement& placement = {});

float Dot(const Model::Point& a, const Model::Point& b) noexcept;
Model::Point Cross(const Model::Point& a, const Model::Point& b) noexcept;
Model::Point Subtract(const Model::Point& a, const Model::Point& b) noexcept;
// Nothing stays nothing.
Model::Point WithLengthOne(const Model::Point& a) noexcept;

} // namespace lc
