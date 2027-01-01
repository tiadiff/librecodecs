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
    // Makes space for that many, which takes a while for the largest models.
    void Expect(size_t triangles);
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
// Those of all corners, with nothing for every end, and nothing at all if it is flat everywhere
std::vector<Model::Point> FindNormals(const Surface& surface);

// Makes triangles of flat faces, which can have any number of corners and go inwards.
class FaceSplitter
{
public:
    using Triangle = std::array<uint32_t, 3>; // the numbers of its corners

    // The result stays until the next call.
    std::span<const Triangle> Split(std::span<const Model::Point> corners);

private:
    bool CutCorners(std::span<const Model::Point> corners);

    std::vector<Triangle> m_triangles;
    std::vector<uint32_t> m_left;
    size_t m_effort = 0;
};

// Shapes around the middle. The second axis goes up.
Surface MakeBox(const Model::Point& size);
Surface MakeSphere(float radius);
Surface MakeCone(float bottom, float top, float height); // or a cylinder

float Dot(const Model::Point& a, const Model::Point& b) noexcept;
Model::Point Cross(const Model::Point& a, const Model::Point& b) noexcept;
Model::Point Subtract(const Model::Point& a, const Model::Point& b) noexcept;
// Nothing stays nothing.
Model::Point WithLengthOne(const Model::Point& a) noexcept;

} // namespace lc
