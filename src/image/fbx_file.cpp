#include "pch.h"

#include "image/fbx_file.h"
#include "image/open_picture.h"

#include <algorithm>
#include <map>

#include <ufbx.h>
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Point = Model::Point;

constexpr size_t kMostTriangles = 4'000'000;

Point ToPoint(const ufbx_vec3& vector) noexcept
{
    return {static_cast<float>(vector.x), static_cast<float>(vector.y), static_cast<float>(vector.z)};
}

uint8_t ToByte(double share) noexcept
{
    return static_cast<uint8_t>((share > 0 ? std::min(share, 1.0) : 0.0) * 255 + 0.5);
}

class FbxFile
{
public:
    explicit FbxFile(std::span<const uint8_t> file)
    {
        constexpr size_t kMostMemory = 1024 * 1024 * 1024;
        constexpr uint32_t kDeepest = 1000;
        ufbx_load_opts options{};
        options.temp_allocator.memory_limit = kMostMemory;
        options.result_allocator.memory_limit = kMostMemory;
        options.node_depth_limit = kDeepest;
        options.ignore_animation = true;
        options.target_axes = ufbx_axes_right_handed_y_up;
        m_scene.reset(ufbx_load_memory(file.data(), file.size(), &options, nullptr));
        THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, m_scene);
    }

    Model Read()
    {
        // The last one belongs to everything that has none.
        for (const ufbx_material* material : m_scene->materials)
        {
            AddMaterial(*material);
        }
        m_model.materials.push_back({.threshold = 1});
        // What is hidden is shown after all if there is nothing else.
        for (const bool isVisible : {true, false})
        {
            for (const ufbx_node* node : m_scene->nodes)
            {
                if (node->visible == isVisible && (isVisible || m_wasEmpty))
                {
                    AddNode(*node);
                }
            }
            m_wasEmpty = m_model.triangles.empty();
        }
        m_model.up = Model::Up::Second;
        return std::move(m_model);
    }

private:
    struct Free
    {
        void operator()(ufbx_scene* scene) const noexcept { ufbx_free_scene(scene); }
        void operator()(ufbx_mesh* mesh) const noexcept { ufbx_free_mesh(mesh); }
    };

    // The number of a picture in the model. -1 if it is in another file, or nobody can read it.
    int FindPicture(const ufbx_texture* texture)
    {
        const ufbx_texture* const file =
            texture && texture->file_textures.count > 0 ? texture->file_textures.data[0] : texture;
        if (!file || file->content.size == 0)
        {
            return -1;
        }
        const auto [known, isNew] = m_pictures.try_emplace(file->content.data, -1);
        constexpr size_t kMostPictures = 1000;
        if (isNew && m_model.pictures.size() < kMostPictures)
        {
            const size_t count = m_scene->texture_files.count;
            const int size = count > 64 ? 256 : count > 16 ? 512 : 1024;
            const std::span data(static_cast<const uint8_t*>(file->content.data), file->content.size);
            try
            {
                m_model.pictures.push_back(OpenPicture(data)->Decode(size));
                known->second = static_cast<int>(m_model.pictures.size()) - 1;
            }
            CATCH_LOG(); // It is better to see the model without it.
        }
        return known->second;
    }

    void AddMaterial(const ufbx_material& material)
    {
        const ufbx_material_map& color = material.pbr.base_color;
        const ufbx_real factor = material.pbr.base_factor.has_value ? material.pbr.base_factor.value_real : 1;
        // Where leaves and hair end, is only in their pictures.
        const bool hasHoles = material.pbr.opacity.texture != nullptr;
        Model::Material& added = m_model.materials.emplace_back();
        added.picture = FindPicture(color.texture);
        added.threshold = hasHoles ? 0.5f : 1.0f;
        // Most programs leave the colour below a picture as it was, and do not use it.
        const bool isPainted = added.picture >= 0;
        m_colors.push_back(isPainted || !color.has_value
                               ? Model::Color{255, 255, 255}
                               : Model::Color{ToByte(color.value_vec3.x * factor), ToByte(color.value_vec3.y * factor),
                                              ToByte(color.value_vec3.z * factor)});
    }

    void AddNode(const ufbx_node& node)
    {
        if (node.mesh)
        {
            AddMesh(node, *node.mesh);
        }
        else if (const ufbx_nurbs_surface* const round = ufbx_as_nurbs_surface(node.attrib))
        {
            // Some surfaces are described by a few numbers, and only become triangles now.
            const std::unique_ptr<ufbx_mesh, Free> mesh(ufbx_tessellate_nurbs_surface(round, nullptr, nullptr));
            if (mesh)
            {
                AddMesh(node, *mesh);
            }
        }
    }

    void AddMesh(const ufbx_node& node, const ufbx_mesh& mesh)
    {
        const ufbx_skin_deformer* const skin = mesh.skin_deformers.count > 0 ? mesh.skin_deformers.data[0] : nullptr;
        std::vector<uint32_t> corners(3 * mesh.max_face_triangles);
        for (size_t face = 0; face < mesh.faces.count; ++face)
        {
            const uint32_t number = face < mesh.face_material.count ? mesh.face_material.data[face] : 0;
            const ufbx_material* const material = number < node.materials.count ? node.materials.data[number] : nullptr;
            const size_t look = material ? material->typed_id : m_colors.size();
            const uint32_t count = ufbx_triangulate_face(corners.data(), corners.size(), &mesh, mesh.faces.data[face]);
            for (size_t i = 0; i < count; ++i)
            {
                AddTriangle(node, mesh, skin, &corners[3 * i], look);
            }
        }
    }

    void AddTriangle(const ufbx_node& node, const ufbx_mesh& mesh, const ufbx_skin_deformer* skin,
                     const uint32_t* corners, size_t look)
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_model.triangles.size() >= kMostTriangles);
        Model::Triangle triangle{.color = look < m_colors.size() ? m_colors[look] : Model::kPlastic};
        Model::Cover cover{.material = look};
        std::array<ufbx_real, 3> color{};
        for (size_t i = 0; i < 3; ++i)
        {
            const uint32_t corner = corners[i];
            const uint32_t vertex = mesh.vertex_indices.data[corner];
            const ufbx_matrix matrix =
                skin ? ufbx_get_skin_vertex_matrix(skin, vertex, &node.geometry_to_world) : node.geometry_to_world;
            const ufbx_vec3 place = ufbx_get_vertex_vec3(&mesh.vertex_position, corner);
            triangle.corners[i] = ToPoint(ufbx_transform_position(&matrix, place));
            if (!std::ranges::all_of(triangle.corners[i], [](float value) { return std::abs(value) < 1e12f; }))
            {
                return;
            }
            if (mesh.vertex_normal.exists)
            {
                const ufbx_matrix directions = ufbx_matrix_for_normals(&matrix);
                const ufbx_vec3 normal = ufbx_get_vertex_vec3(&mesh.vertex_normal, corner);
                cover.normals[i] = ToPoint(ufbx_transform_direction(&directions, normal));
            }
            if (mesh.vertex_uv.exists)
            {
                // The first row of a picture is at its top, which has the highest number here.
                const ufbx_vec2 spot = ufbx_get_vertex_vec2(&mesh.vertex_uv, corner);
                cover.places[i] = {static_cast<float>(spot.x), static_cast<float>(1 - spot.y)};
            }
            if (mesh.vertex_color.exists)
            {
                const ufbx_vec4 own = ufbx_get_vertex_vec4(&mesh.vertex_color, corner);
                color = {color[0] + own.x / 3, color[1] + own.y / 3, color[2] + own.z / 3};
            }
        }
        if (mesh.vertex_color.exists && m_model.materials[look].picture < 0)
        {
            triangle.color = {ToByte(color[0]), ToByte(color[1]), ToByte(color[2])};
        }
        m_model.triangles.push_back(triangle);
        m_model.covers.push_back(cover);
    }

    std::unique_ptr<ufbx_scene, Free> m_scene;
    std::map<const void*, int> m_pictures; // the data in the file, and the numbers in the model
    std::vector<Model::Color> m_colors;    // of the materials
    bool m_wasEmpty = false;
    Model m_model;
};

} // namespace

bool IsFbx(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return text.starts_with("Kaydara FBX Binary"sv) || text.starts_with("; FBX "sv) ||
           text.substr(0, 4096).find("FBXHeaderExtension:"sv) != text.npos;
}

Model ReadFbx(std::span<const uint8_t> file)
{
    return FbxFile(file).Read();
}

} // namespace lc
