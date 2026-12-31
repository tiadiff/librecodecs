#include "pch.h"

#include "image/gltf_file.h"
#include "common/json.h"
#include "image/open_picture.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <map>
#include <numbers>

extern "C"
{
#include <libavutil/base64.h>
}
#include <draco/compression/decode.h>
#include <meshoptimizer.h>
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Point = Model::Point;
using Material = Model::Material;
using Bytes = std::span<const uint8_t>;

constexpr size_t kMostTriangles = 4'000'000;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

std::string_view ToText(Bytes data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

uint32_t ReadNumber(Bytes data, size_t place) noexcept
{
    uint32_t number = 0;
    memcpy(&number, &data[place], sizeof(number));
    return number;
}

// The screen shows more of what is dark than there is light.
float ToScreen(float light) noexcept
{
    return std::pow(std::clamp(light, 0.0f, 1.0f), 1 / 2.2f);
}

// Numbers that belong to the corners of triangles, a few for each of them
struct Numbers
{
    enum Type : size_t
    {
        Int8 = 5120,
        Uint8,
        Int16,
        Uint16,
        Uint32 = 5125,
        Float,
    };
    Bytes data;
    size_t stride = 0;
    size_t count = 0;
    size_t channels = 0;
    size_t type = 0;
    bool isNormalized = false; // The largest integer stands for 1.

    float At(size_t index, size_t channel) const noexcept
    {
        const auto read = [&]<typename Number>(Number number) {
            memcpy(&number, &data[index * stride + channel * sizeof(number)], sizeof(number));
            const auto value = static_cast<float>(number);
            const bool isShare = isNormalized && std::is_integral_v<Number>;
            return isShare ? std::max(value / static_cast<float>(std::numeric_limits<Number>::max()), -1.0f) : value;
        };
        switch (type)
        {
        case Int8:
            return read(int8_t{});
        case Uint8:
            return read(uint8_t{});
        case Int16:
            return read(int16_t{});
        case Uint16:
            return read(uint16_t{});
        default:
            return read(float{});
        }
    }

    // The number of a corner. SIZE_MAX if it cannot be one.
    size_t IndexAt(size_t index) const noexcept
    {
        const size_t place = index * stride;
        return type == Uint8    ? data[place]
               : type == Uint16 ? size_t{data[place]} | size_t{data[place + 1]} << 8
               : type == Uint32 ? ReadNumber(data, place)
                                : SIZE_MAX;
    }

    Point PointAt(size_t index) const noexcept { return {At(index, 0), At(index, 1), At(index, 2)}; }
};

class GltfFile
{
public:
    explicit GltfFile(Bytes file)
    {
        constexpr size_t kHeader = 12;
        constexpr size_t kPartHeader = 8;
        std::string_view text = ToText(file);
        Bytes data;
        if (text.starts_with("glTF"sv))
        {
            // The description comes first, and then the numbers.
            Require(file.size() >= kHeader + kPartHeader && ReadNumber(file, 4) == 2);
            const size_t length = ReadNumber(file, kHeader);
            Require(length <= file.size() - kHeader - kPartHeader);
            text = text.substr(kHeader + kPartHeader, length);
            const Bytes rest = file.subspan(kHeader + kPartHeader + length);
            data = rest.size() > kPartHeader ? rest.subspan(kPartHeader) : Bytes();
        }
        m_root = Json::Parse(text);
        for (const Json& buffer : m_root["buffers"].Items())
        {
            m_buffers.push_back(buffer["uri"].IsNothing() && m_buffers.empty() ? data : ReadAddress(buffer["uri"]));
        }
    }

    Model Read()
    {
        ReadMaterials();
        const auto& nodes = m_root["nodes"].Items();
        m_places.resize(nodes.size());
        m_turns.resize(nodes.size());
        std::vector<size_t> visible = PlaceAll();
        if (LowerArms())
        {
            visible = PlaceAll();
        }
        for (const size_t node : visible)
        {
            AddMesh(nodes[node], m_places[node]);
        }
        m_model.up = Model::Up::Second;
        return std::move(m_model);
    }

private:
    // One of the lists of triangles in a model
    struct Part
    {
        Numbers corners;
        Numbers places;
        Numbers normals;
        Numbers pictures; // where they are on it
        Numbers colors;
        Numbers joints; // of a figure that moves
        Numbers weights;
        const std::vector<Placement>* bones = nullptr;
        Placement placement;
        size_t material = 0;
    };

    // Data in the text itself. Empty if it is somewhere else.
    Bytes ReadAddress(const Json& address)
    {
        constexpr std::string_view kMark = ";base64,";
        const std::string_view text = address.Text();
        const size_t mark = text.substr(0, 200).find(kMark);
        if (!text.starts_with("data:"sv) || mark == text.npos)
        {
            return {};
        }
        std::string letters(text.substr(mark + kMark.size()));
        std::erase(letters, '\\'); // Some programs put it in front of every slash.
        std::vector<uint8_t>& data = m_data.emplace_back(static_cast<size_t>(AV_BASE64_DECODE_SIZE(letters.size())));
        const int length = av_base64_decode(data.data(), letters.c_str(), static_cast<int>(data.size()));
        data.resize(static_cast<size_t>(std::max(length, 0)));
        return data;
    }

    // Many websites want small files. Whoever asks for the numbers gets what they were before.
    Bytes ReadView(size_t index)
    {
        const Json& view = m_root["bufferViews"][index];
        const Json& usual = view["extensions"]["EXT_meshopt_compression"];
        const Json& packed = usual.IsNothing() ? view["extensions"]["KHR_meshopt_compression"] : usual;
        if (packed.IsNothing())
        {
            return ReadPart(view);
        }
        const auto [known, isNew] = m_unpacked.try_emplace(index);
        if (isNew)
        {
            known->second = Unpack(packed, ReadPart(packed));
        }
        return known->second;
    }

    static std::vector<uint8_t> Unpack(const Json& packed, Bytes data)
    {
        const size_t count = packed["count"].Index(0);
        const size_t stride = packed["byteStride"].Index(0);
        const std::string_view mode = packed["mode"].Text();
        const std::string_view filter = packed["filter"].Text();
        const bool isAttribute = mode == "ATTRIBUTES"sv;
        const bool isList = mode == "TRIANGLES"sv;
        constexpr size_t kLargest = 512 * 1024 * 1024;
        Require(isAttribute ? stride > 0 && stride <= 256 && stride % 4 == 0 : stride == 2 || stride == 4);
        Require(count <= kLargest / stride && (!isList || count % 3 == 0));
        std::vector<uint8_t> numbers(count * stride);
        const int result =
            isAttribute ? meshopt_decodeVertexBuffer(numbers.data(), count, stride, data.data(), data.size())
            : isList    ? meshopt_decodeIndexBuffer(numbers.data(), count, stride, data.data(), data.size())
                        : meshopt_decodeIndexSequence(numbers.data(), count, stride, data.data(), data.size());
        Require(result == 0);
        if (filter == "OCTAHEDRAL"sv && (stride == 4 || stride == 8))
        {
            meshopt_decodeFilterOct(numbers.data(), count, stride);
        }
        else if (filter == "QUATERNION"sv && stride == 8)
        {
            meshopt_decodeFilterQuat(numbers.data(), count, stride);
        }
        else if (filter == "EXPONENTIAL"sv)
        {
            meshopt_decodeFilterExp(numbers.data(), count, stride);
        }
        else if (filter == "COLOR"sv && (stride == 4 || stride == 8))
        {
            meshopt_decodeFilterColor(numbers.data(), count, stride);
        }
        return numbers;
    }

    // Others compress all numbers of a list together, in the format Draco.
    void ReadDraco(const Json& source, Part& part)
    {
        const Json& packed = source["extensions"]["KHR_draco_mesh_compression"];
        const Bytes data = ReadView(packed["bufferView"].Index());
        draco::DecoderBuffer buffer;
        buffer.Init(reinterpret_cast<const char*>(data.data()), data.size());
        auto result = draco::Decoder().DecodeMeshFromBuffer(&buffer);
        Require(result.ok());
        const std::unique_ptr<draco::Mesh> mesh = std::move(result).value();
        constexpr size_t kCorner = sizeof(uint32_t);
        std::vector<uint8_t>& corners = m_data.emplace_back(size_t{mesh->num_faces()} * 3 * kCorner);
        for (uint32_t i = 0; i < mesh->num_faces(); ++i)
        {
            for (size_t j = 0; j < 3; ++j)
            {
                const uint32_t corner = mesh->face(draco::FaceIndex(i))[j].value();
                memcpy(&corners[(3 * size_t{i} + j) * kCorner], &corner, kCorner);
            }
        }
        part.corners = {corners, kCorner, size_t{mesh->num_faces()} * 3, 1, Numbers::Uint32};

        const auto read = [&](std::string_view name) {
            const size_t number = packed["attributes"][name].Index();
            const draco::PointAttribute* const attribute =
                number < UINT32_MAX ? mesh->GetAttributeByUniqueId(static_cast<uint32_t>(number)) : nullptr;
            const size_t channels = attribute ? static_cast<size_t>(attribute->num_components()) : 0;
            if (channels == 0 || channels > 4)
            {
                return Numbers();
            }
            // Only the description outside knows whether the largest integer stands for 1.
            const Json& accessor = m_root["accessors"][source["attributes"][name].Index()];
            const draco::DataType type = attribute->data_type();
            const float most = type == draco::DT_UINT8    ? 255.0f
                               : type == draco::DT_INT8   ? 127.0f
                               : type == draco::DT_UINT16 ? 65535.0f
                               : type == draco::DT_INT16  ? 32767.0f
                                                          : 1.0f;
            const bool isShare = accessor["normalized"].IsTrue() && !attribute->normalized();
            const size_t stride = channels * sizeof(float);
            std::vector<uint8_t>& values = m_data.emplace_back(mesh->num_points() * stride);
            for (uint32_t i = 0; i < mesh->num_points(); ++i)
            {
                std::array<float, 4> value{};
                attribute->ConvertValue<float>(attribute->mapped_index(draco::PointIndex(i)),
                                               static_cast<int8_t>(channels), value.data());
                std::ranges::for_each(value, [&](float& each) { each /= isShare ? most : 1; });
                memcpy(&values[i * stride], value.data(), stride);
            }
            return Numbers{values, stride, mesh->num_points(), channels, Numbers::Float};
        };
        part.places = read("POSITION");
        part.normals = read("NORMAL");
        part.pictures = read(m_looks[part.material].set);
        part.colors = read("COLOR_0");
        part.joints = read("JOINTS_0");
        part.weights = read("WEIGHTS_0");
    }

    // Empty if it is not in this file, or if nobody can read it.
    Bytes ReadPart(const Json& view) const
    {
        const size_t buffer = view["buffer"].Index();
        const size_t offset = view["byteOffset"].Index(0);
        const size_t length = view["byteLength"].Index(0);
        const Bytes data = buffer < m_buffers.size() ? m_buffers[buffer] : Bytes();
        return offset <= data.size() && length <= data.size() - offset ? data.subspan(offset, length) : Bytes();
    }

    Numbers ReadNumbers(const Json& index)
    {
        constexpr std::pair<std::string_view, size_t> kTypes[] = {
            {"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16},
        };
        const Json& accessor = m_root["accessors"][index.Index()];
        const auto type =
            std::ranges::find(kTypes, accessor["type"].Text(), &std::pair<std::string_view, size_t>::first);
        Numbers numbers{.type = accessor["componentType"].Index(0)};
        const size_t size = numbers.type == Numbers::Int8 || numbers.type == Numbers::Uint8     ? 1
                            : numbers.type == Numbers::Int16 || numbers.type == Numbers::Uint16 ? 2
                            : numbers.type == Numbers::Uint32 || numbers.type == Numbers::Float ? 4
                                                                                                : 0;
        const size_t view = accessor["bufferView"].Index();
        const Bytes data = ReadView(view);
        const size_t offset = accessor["byteOffset"].Index(0);
        if (type == std::end(kTypes) || size == 0 || offset >= data.size())
        {
            return numbers;
        }
        const size_t length = size * type->second;
        const size_t stride = m_root["bufferViews"][view]["byteStride"].Index(0);
        numbers.channels = type->second;
        numbers.stride = stride > 0 && stride < 256 ? stride : length;
        numbers.data = data.subspan(offset);
        numbers.isNormalized = accessor["normalized"].IsTrue();
        const size_t most = numbers.data.size() < length ? 0 : (numbers.data.size() - length) / numbers.stride + 1;
        numbers.count = std::min(accessor["count"].Index(0), most);
        return numbers;
    }

    // Pictures are only read when they are needed.
    int FindPicture(const Json& texture)
    {
        const Json& found = m_root["textures"][texture["index"].Index()];
        const Json& newer = found["extensions"]["EXT_texture_webp"]["source"];
        const size_t index = (newer.IsNothing() ? found["source"] : newer).Index();
        const Json& image = m_root["images"][index];
        const auto [known, isNew] = m_pictures.try_emplace(index, -1);
        constexpr size_t kMostPictures = 1000;
        if (isNew && !image.IsNothing() && m_model.pictures.size() < kMostPictures)
        {
            const size_t view = image["bufferView"].Index();
            const Bytes data = view != SIZE_MAX ? ReadView(view) : ReadAddress(image["uri"]);
            // The more there are, the smaller everything is that they are on.
            const size_t count = m_root["images"].Items().size();
            const int size = count > 64 ? 256 : count > 16 ? 512 : 1024;
            try
            {
                m_model.pictures.push_back(OpenPicture(data)->Decode(size));
                known->second = static_cast<int>(m_model.pictures.size()) - 1;
            }
            CATCH_LOG(); // It is better to see the model without it.
        }
        return known->second;
    }

    void ReadMaterials()
    {
        const auto toOutside = [](const Json& wrap) {
            constexpr size_t kEdge = 33071;
            constexpr size_t kMirrored = 33648;
            const size_t number = wrap.Index(0);
            return number == kEdge       ? Material::Outside::Edge
                   : number == kMirrored ? Material::Outside::Mirrored
                                         : Material::Outside::Again;
        };
        for (const Json& source : m_root["materials"].Items())
        {
            const Json& older = source["extensions"]["KHR_materials_pbrSpecularGlossiness"];
            const Json& usual = source["pbrMetallicRoughness"];
            const Json& texture =
                usual["baseColorTexture"].IsNothing() ? older["diffuseTexture"] : usual["baseColorTexture"];
            const Json& factor =
                usual["baseColorFactor"].IsNothing() ? older["diffuseFactor"] : usual["baseColorFactor"];
            const Json& sampler = m_root["samplers"][m_root["textures"][texture["index"].Index()]["sampler"].Index()];
            const Json& change = texture["extensions"]["KHR_texture_transform"];
            Look look;
            look.material.outside = {toOutside(sampler["wrapS"]), toOutside(sampler["wrapT"])};
            look.material.picture = texture.IsNothing() ? -1 : FindPicture(texture);
            look.material.isOneSided = !source["doubleSided"].IsTrue();
            const std::string_view mode = source["alphaMode"].Text();
            const auto opacity = static_cast<float>(factor[3].Number(1));
            // Glass usually says that it lets light through.
            const auto light =
                static_cast<float>(source["extensions"]["KHR_materials_transmission"]["transmissionFactor"].Number());
            constexpr float kGlass = 0.75f;
            look.material.opacity = (mode == "BLEND"sv ? opacity : 1) * (1 - kGlass * std::clamp(light, 0.0f, 1.0f));
            look.material.threshold = mode == "MASK"sv    ? static_cast<float>(source["alphaCutoff"].Number(0.5))
                                      : mode == "BLEND"sv ? 0.0f
                                                          : 1.0f;
            for (size_t i = 0; i < look.color.size(); ++i)
            {
                look.color[i] = ToScreen(static_cast<float>(factor[i].Number(1)));
            }
            const size_t set = change["texCoord"].Index(texture["texCoord"].Index(0));
            look.set = set == 1 ? "TEXCOORD_1"sv : "TEXCOORD_0"sv;
            const auto turn = static_cast<float>(change["rotation"].Number());
            const auto wide = static_cast<float>(change["scale"][0].Number(1));
            const auto high = static_cast<float>(change["scale"][1].Number(1));
            look.change = {
                std::cos(turn) * wide,  std::sin(turn) * high, static_cast<float>(change["offset"][0].Number()),
                -std::sin(turn) * wide, std::cos(turn) * high, static_cast<float>(change["offset"][1].Number()),
            };
            m_model.materials.push_back(look.material);
            m_looks.push_back(look);
        }
        // The last one belongs to everything that has none.
        m_model.materials.push_back({.threshold = 1, .isOneSided = true});
        Look none{.material = m_model.materials.back(), .set = "TEXCOORD_0"sv};
        std::ranges::transform(Model::kPlastic, none.color.begin(), [](uint8_t channel) { return channel / 255.0f; });
        m_looks.push_back(none);
    }

    static Placement PlacementOf(const Json& node)
    {
        const auto number = [](const Json& list, size_t index, double usual) {
            return static_cast<float>(list[index].Number(usual));
        };
        Placement placement;
        if (const Json& matrix = node["matrix"]; !matrix.IsNothing())
        {
            for (size_t i = 0; i < 12; ++i)
            {
                placement.to[i / 3][i % 3] = number(matrix, i / 3 * 4 + i % 3, 0);
            }
            return placement;
        }
        const Json& turn = node["rotation"];
        const float x = number(turn, 0, 0);
        const float y = number(turn, 1, 0);
        const float z = number(turn, 2, 0);
        const float w = number(turn, 3, 1);
        placement.to = {{
            {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
            {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
            {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)},
            {number(node["translation"], 0, 0), number(node["translation"], 1, 0), number(node["translation"], 2, 0)},
        }};
        for (size_t axis = 0; axis < 3; ++axis)
        {
            const float scale = number(node["scale"], axis, 1);
            std::ranges::for_each(placement.to[axis], [&](float& value) { value *= scale; });
        }
        return placement;
    }

    // Figures in the first version of the format VRM look to the other side.
    std::vector<size_t> PlaceAll()
    {
        constexpr Placement kTurned = {.to = {{{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 0}}}};
        const Placement whole = m_root["extensions"]["VRM"].IsNothing() ? Placement() : kTurned;
        std::vector<size_t> visible;
        for (const Json& root : m_root["scenes"][m_root["scene"].Index(0)]["nodes"].Items())
        {
            Place(root.Index(), whole, 0, visible);
        }
        return visible;
    }

    // They also stand there with their arms to both sides, because that is easier for programs. Nobody stands like
    // that.
    bool LowerArms()
    {
        bool isTurned = false;
        // Other parts can follow the arms, and nobody else would move them.
        const auto& used = m_root["extensionsUsed"].Items();
        if (std::ranges::any_of(used, [](const Json& name) { return name.Text() == "VRMC_node_constraint"sv; }))
        {
            return false;
        }
        for (const std::string_view side : {"left"sv, "right"sv})
        {
            const size_t upper = FindBone(std::string(side) + "UpperArm");
            const size_t lower = FindBone(std::string(side) + "LowerArm");
            if (upper >= m_places.size() || lower >= m_places.size())
            {
                continue;
            }
            const Point& from = m_places[upper].to[3];
            const Point& to = m_places[lower].to[3];
            const float across = to[0] - from[0];
            const float up = to[1] - from[1];
            if (std::abs(across) > 2 * std::abs(up))
            {
                constexpr float kAngle = 65 * std::numbers::pi_v<float> / 180;
                m_turns[upper] = across > 0 ? -kAngle : kAngle;
                isTurned = true;
            }
        }
        return isTurned;
    }

    // The two versions have different lists.
    size_t FindBone(const std::string& name) const
    {
        const Json& extensions = m_root["extensions"];
        for (const Json& bone : extensions["VRM"]["humanoid"]["humanBones"].Items())
        {
            if (bone["bone"].Text() == name)
            {
                return bone["node"].Index();
            }
        }
        return extensions["VRMC_vrm"]["humanoid"]["humanBones"][name]["node"].Index();
    }

    void Place(size_t index, const Placement& parent, int depth, std::vector<size_t>& visible)
    {
        constexpr int kDeepest = 1000;
        const Json& node = m_root["nodes"][index];
        const Json& isVisible = node["extensions"]["KHR_node_visibility"]["visible"];
        if (node.IsNothing() || (!isVisible.IsNothing() && !isVisible.IsTrue()))
        {
            return;
        }
        // Nothing stands in two places, so there are not more of them than there are nodes.
        Require(depth < kDeepest && visible.size() < m_places.size());
        m_places[index] = PlacementOf(node).Then(parent);
        if (const float angle = m_turns[index]; angle != 0)
        {
            // Around itself, like the hand of a clock
            for (size_t axis = 0; axis < 3; ++axis)
            {
                Point& to = m_places[index].to[axis];
                to = {to[0] * std::cos(angle) - to[1] * std::sin(angle),
                      to[0] * std::sin(angle) + to[1] * std::cos(angle), to[2]};
            }
        }
        visible.push_back(index);
        for (const Json& child : node["children"].Items())
        {
            Place(child.Index(), m_places[index], depth + 1, visible);
        }
    }

    void AddMesh(const Json& node, const Placement& placement)
    {
        const Json& mesh = m_root["meshes"][node["mesh"].Index()];
        const Json& skin = m_root["skins"][node["skin"].Index()];
        std::vector<Placement> bones;
        if (!skin.IsNothing())
        {
            const Numbers inverse = ReadNumbers(skin["inverseBindMatrices"]);
            for (const Json& joint : skin["joints"].Items())
            {
                Placement rest;
                for (size_t i = 0; i < 12 && inverse.channels == 16 && bones.size() < inverse.count; ++i)
                {
                    rest.to[i / 3][i % 3] = inverse.At(bones.size(), i / 3 * 4 + i % 3);
                }
                Require(joint.Index() < m_places.size());
                bones.push_back(rest.Then(m_places[joint.Index()]));
            }
        }
        for (const Json& source : mesh["primitives"].Items())
        {
            const Json& attributes = source["attributes"];
            Part part;
            part.material = std::min(source["material"].Index(), m_looks.size() - 1);
            const bool isPacked = !source["extensions"]["KHR_draco_mesh_compression"].IsNothing();
            if (isPacked)
            {
                ReadDraco(source, part);
            }
            else
            {
                part.corners = ReadNumbers(source["indices"]);
                part.places = ReadNumbers(attributes["POSITION"]);
                part.normals = ReadNumbers(attributes["NORMAL"]);
                part.pictures = ReadNumbers(attributes[m_looks[part.material].set]);
                part.colors = ReadNumbers(attributes["COLOR_0"]);
                part.joints = ReadNumbers(attributes["JOINTS_0"]);
                part.weights = ReadNumbers(attributes["WEIGHTS_0"]);
            }
            part.bones = !bones.empty() && part.joints.channels == 4 && part.weights.channels == 4 ? &bones : nullptr;
            part.placement = placement;
            constexpr size_t kTriangles = 4;
            AddPart(part, isPacked ? kTriangles : source["mode"].Index(kTriangles),
                    isPacked || !source["indices"].IsNothing());
        }
    }

    void AddPart(const Part& part, size_t mode, bool hasCorners)
    {
        constexpr size_t kTriangles = 4;
        constexpr size_t kStrip = 5;
        constexpr size_t kFan = 6;
        const size_t count = hasCorners ? part.corners.count : part.places.count;
        if (part.places.channels != 3 || mode < kTriangles || mode > kFan)
        {
            return;
        }
        const auto cornerAt = [&](size_t place) {
            const size_t corner = hasCorners ? part.corners.IndexAt(place) : place;
            Require(corner < part.places.count);
            return corner;
        };
        const size_t step = mode == kTriangles ? 3 : 1;
        for (size_t i = 0; i + 3 <= count; i += step)
        {
            const size_t first = mode == kFan ? 0 : i;
            // Every second one of a strip goes around in the other direction.
            const size_t swapped = mode == kStrip ? i % 2 : 0;
            AddTriangle(part, {cornerAt(first), cornerAt(i + 1 + swapped), cornerAt(i + 2 - swapped)});
        }
    }

    // Where this corner of a figure is depends on several bones.
    static Placement PlacementOf(const Part& part, size_t corner) noexcept
    {
        if (!part.bones || corner >= part.joints.count || corner >= part.weights.count)
        {
            return part.placement;
        }
        Placement mixed{{}};
        float sum = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            const float bone = part.joints.At(corner, i);
            const float weight = part.weights.At(corner, i);
            if (bone >= 0 && bone < static_cast<float>(part.bones->size()) && weight > 0)
            {
                const Placement& placement = (*part.bones)[static_cast<size_t>(bone)];
                sum += weight;
                for (size_t j = 0; j < 12; ++j)
                {
                    mixed.to[j / 3][j % 3] += weight * placement.to[j / 3][j % 3];
                }
            }
        }
        for (size_t j = 0; j < 12 && sum > 0; ++j)
        {
            mixed.to[j / 3][j % 3] /= sum;
        }
        return sum > 0 ? mixed : part.placement;
    }

    void AddTriangle(const Part& part, const std::array<size_t, 3>& corners)
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_model.triangles.size() >= kMostTriangles);
        constexpr std::array<float, 3> kWhite = {1, 1, 1};
        const Look& look = m_looks[part.material];
        // Something that has a colour of its own does not need one.
        const bool isColored = part.colors.channels >= 3 && part.material == m_looks.size() - 1;
        const std::array<float, 3>& usual = isColored ? kWhite : look.color;
        Model::Triangle triangle;
        Model::Cover cover{.material = part.material};
        std::array<float, 3> color{};
        for (size_t i = 0; i < corners.size(); ++i)
        {
            const size_t corner = corners[i];
            Placement placement = PlacementOf(part, corner);
            triangle.corners[i] = placement.Move(part.places.PointAt(corner));
            if (!std::ranges::all_of(triangle.corners[i], [](float value) { return std::abs(value) < 1e12f; }))
            {
                return;
            }
            if (part.normals.channels == 3 && corner < part.normals.count)
            {
                // What is made flat along an axis has to look along it, so this is not as simple as with places.
                const auto& [x, y, z, middle] = placement.to;
                const auto across = [](const Point& a, const Point& b) {
                    return Point{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
                };
                const Placement directions{{across(y, z), across(z, x), across(x, y), {}}};
                cover.normals[i] = directions.Move(part.normals.PointAt(corner));
            }
            if (part.pictures.channels == 2 && corner < part.pictures.count)
            {
                const float right = part.pictures.At(corner, 0);
                const float down = part.pictures.At(corner, 1);
                cover.places[i] = {look.change[0] * right + look.change[1] * down + look.change[2],
                                   look.change[3] * right + look.change[4] * down + look.change[5]};
            }
            const bool hasColor = part.colors.channels >= 3 && corner < part.colors.count;
            for (size_t channel = 0; channel < color.size(); ++channel)
            {
                color[channel] += (hasColor ? ToScreen(part.colors.At(corner, channel)) : 1) / 3;
            }
        }
        for (size_t channel = 0; channel < color.size(); ++channel)
        {
            triangle.color[channel] = static_cast<uint8_t>(color[channel] * usual[channel] * 255 + 0.5f);
        }
        m_model.triangles.push_back(triangle);
        m_model.covers.push_back(cover);
    }

    struct Look
    {
        Material material;
        std::array<float, 3> color = {1, 1, 1};
        std::array<float, 6> change = {1, 0, 0, 0, 1, 0}; // of the places on the picture
        std::string_view set;                             // of them
    };

    Json m_root;
    std::vector<Bytes> m_buffers;
    std::list<std::vector<uint8_t>> m_data;            // which was written as text, or packed
    std::map<size_t, std::vector<uint8_t>> m_unpacked; // parts of the file
    std::map<size_t, int> m_pictures;                  // the numbers in the file, and those in the model
    std::vector<Look> m_looks;                         // of the materials
    std::vector<Placement> m_places;                   // of the nodes
    std::vector<float> m_turns;                        // and how far they are turned in addition, in radians
    Model m_model;
};

} // namespace

bool IsGltf(Bytes beginning) noexcept
{
    const std::string_view text = ToText(beginning);
    const size_t first = text.find_first_not_of(" \t\r\n");
    const auto has = [&](std::string_view name) { return text.find(name) != text.npos; };
    return text.starts_with("glTF"sv) ||
           (first != text.npos && text[first] == '{' && (has("\"asset\""sv) || has("\"accessors\""sv)));
}

Model ReadGltf(Bytes file)
{
    return GltfFile(file).Read();
}

} // namespace lc
