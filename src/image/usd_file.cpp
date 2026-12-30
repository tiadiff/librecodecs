#include "pch.h"

#include "image/usd_file.h"
#include "image/model_builder.h"
#include "image/open_picture.h"
#include "image/usd_layer.h"
#include "image/zip_file.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <map>
#include <numbers>

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Color = Model::Color;
using Point = Model::Point;
using Property = UsdLayer::Property;
using Thing = UsdLayer::Thing;

constexpr int kDeepest = 100;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

uint8_t ToByte(float light) noexcept
{
    // Colours are stored as the light that something reflects, and a screen wants them as eyes see them.
    const float share = light > 0 ? std::min(light, 1.0f) : 0.0f;
    const float seen = share <= 0.0031308f ? 12.92f * share : 1.055f * std::pow(share, 1 / 2.4f) - 0.055f;
    return static_cast<uint8_t>(seen * 255 + 0.5f);
}

Color ToColor(std::span<const float> light) noexcept
{
    return {ToByte(light[0]), ToByte(light[1]), ToByte(light[2])};
}

// --- Places ----------------------------------------------------------------------------------------------------------

Placement TurnBy(const Point& way, float angle) noexcept
{
    Placement placement;
    const Point axis = WithLengthOne(way);
    for (size_t i = 0; i < 3 && Dot(axis, axis) > 0; ++i)
    {
        Point unit{};
        unit[i] = 1;
        const Point side = Cross(axis, unit);
        for (size_t j = 0; j < 3; ++j)
        {
            placement.to[i][j] =
                unit[j] * std::cos(angle) + side[j] * std::sin(angle) + axis[j] * axis[i] * (1 - std::cos(angle));
        }
    }
    return placement;
}

// Written with four numbers, of which the last one belongs to the angle
Placement TurnBy(std::span<const float> numbers, float sign = 1) noexcept
{
    const Point way = {numbers[0], numbers[1], numbers[2]};
    return TurnBy(way, sign * 2 * std::atan2(std::sqrt(Dot(way, way)), numbers[3]));
}

// The way back. What is flat becomes nothing.
Placement Reverse(const Placement& placement) noexcept
{
    const auto& [x, y, z, middle] = placement.to;
    const std::array<Point, 3> across = {Cross(y, z), Cross(z, x), Cross(x, y)};
    const float volume = Dot(x, across[0]);
    Placement back{{}};
    for (size_t i = 0; i < 9 && volume != 0; ++i)
    {
        back.to[i / 3][i % 3] = across[i % 3][i / 3] / volume;
    }
    const Point moved = back.Move(middle);
    back.to[3] = {-moved[0], -moved[1], -moved[2]};
    return back;
}

// One of several, each with 16 numbers. It moves nothing if it is not there.
Placement PlacementAt(std::span<const float> numbers, size_t index) noexcept
{
    Placement placement;
    for (size_t i = 0; i < 12 && 16 * (index + 1) <= numbers.size(); ++i)
    {
        placement.to[i / 3][i % 3] = numbers[16 * index + i / 3 * 4 + i % 3];
    }
    return placement;
}

// The movements of many things, each written with ten numbers
class Movements
{
public:
    Movements(const UsdLayer& layer, const Thing& thing, const char* places, const char* turns, const char* scales)
        : m_places(layer.Numbers(thing.Find(places))), m_turns(layer.Numbers(thing.Find(turns))),
          m_scales(layer.Numbers(thing.Find(scales)))
    {
    }

    size_t Count() const noexcept { return m_places.size() / 3; }
    Placement At(size_t index) const noexcept
    {
        Placement scale;
        for (size_t axis = 0; axis < 3 && 3 * index + 3 <= m_scales.size(); ++axis)
        {
            scale.to[axis][axis] = m_scales[3 * index + axis];
        }
        const bool isTurned = 4 * index + 4 <= m_turns.size();
        const Placement turn = isTurned ? TurnBy(std::span(m_turns).subspan(4 * index, 4)) : Placement();
        Placement place;
        place.to[3] = {m_places[3 * index], m_places[3 * index + 1], m_places[3 * index + 2]};
        return scale.Then(turn).Then(place);
    }

private:
    std::vector<float> m_places;
    std::vector<float> m_turns;
    std::vector<float> m_scales;
};

// The last movement in the list comes first.
Placement ReadPlacement(const UsdLayer& layer, const Thing& thing)
{
    Placement whole;
    for (std::string name : layer.Words(thing.Find("xformOpOrder")))
    {
        const bool isBack = name.starts_with("!invert!");
        name = isBack ? name.substr(8) : name;
        const std::vector<float> n = layer.Numbers(thing.Find(name));
        const std::string_view rest = std::string_view(name).substr(std::min<size_t>(name.size(), 8)); // "xformOp:"
        const std::string_view kind = rest.substr(0, rest.find(':'));
        constexpr float kRadian = std::numbers::pi_v<float> / 180;
        const float sign = isBack ? -1.0f : 1.0f;
        Placement one;
        if (kind == "translate" && n.size() == 3)
        {
            one.to[3] = {sign * n[0], sign * n[1], sign * n[2]};
        }
        else if (kind == "scale" && n.size() == 3)
        {
            for (size_t i = 0; i < 3; ++i)
            {
                one.to[i][i] = !isBack ? n[i] : n[i] != 0 ? 1 / n[i] : 1;
            }
        }
        else if (kind == "orient" && n.size() == 4)
        {
            one = TurnBy(n, sign);
        }
        else if (kind == "transform" && n.size() == 16)
        {
            one = isBack ? Reverse(PlacementAt(n, 0)) : PlacementAt(n, 0);
        }
        else if (kind.starts_with("rotate") && !n.empty())
        {
            const std::string_view axes = kind.substr(6);
            for (size_t i = 0; i < axes.size() && i < 3; ++i)
            {
                // The angles are always in the same order, and the letters say which one comes first.
                const size_t axis = static_cast<size_t>(std::clamp(axes[isBack ? axes.size() - 1 - i : i] - 'X', 0, 2));
                const float angle = n.size() == 1 ? n[0] : axis < n.size() ? n[axis] : 0;
                Point way{};
                way[axis] = 1;
                one = one.Then(TurnBy(way, sign * kRadian * angle));
            }
        }
        whole = one.Then(whole);
    }
    return whole;
}

// --- Files -----------------------------------------------------------------------------------------------------------

const ZipFile::Entry* FindMain(const ZipFile& archive) noexcept
{
    // The first one counts.
    const auto found = std::ranges::find_if(archive.Entries(), [](const ZipFile::Entry& entry) {
        return std::ranges::any_of(std::array{".usdc"sv, ".usda"sv, ".usd"sv, ".usdz"sv},
                                   [&](std::string_view ending) { return entry.name.ends_with(ending); });
    });
    return found != archive.Entries().end() ? &*found : nullptr;
}

// Names are written from where the other file is.
std::string Join(std::string folder, std::string_view name)
{
    while (!name.empty())
    {
        const std::string_view part = name.substr(0, name.find_first_of("/\\"));
        name.remove_prefix(std::min(part.size() + 1, name.size()));
        if (part == "..")
        {
            folder.resize(folder.empty() ? 0 : folder.find_last_of('/', folder.size() - 2) + 1);
        }
        else if (!part.empty() && part != ".")
        {
            folder += part;
            folder += name.empty() ? "" : "/";
        }
    }
    return folder;
}

// One file of the scene
struct Source
{
    const UsdLayer* layer = nullptr;
    const ZipFile* archive = nullptr; // in which it is, if there is one
    std::string folder;

    const ZipFile::Entry* Find(std::string_view name) const
    {
        if (!archive)
        {
            return nullptr;
        }
        const std::string_view file = name.substr(name.find_last_of("/\\") + 1);
        const ZipFile::Entry* entry = archive->Find(Join(folder, name));
        entry = entry ? entry : archive->Find(Join({}, name));
        entry = entry ? entry : archive->Find(file);
        return entry ? entry : archive->FindBelow(file);
    }
};

class Library
{
public:
    // Null if it is not there, or something else.
    const Source* Open(const ZipFile& archive, const ZipFile::Entry& entry)
    {
        const auto [known, isNew] = m_sources.try_emplace(&entry);
        Source& source = known->second;
        if (isNew)
        {
            const std::vector<uint8_t>& file = m_files.emplace_back(archive.Extract(entry));
            constexpr size_t kMostArchives = 100;
            if (file.size() > 4 && file[0] == 'P' && file[1] == 'K' && m_archives.size() < kMostArchives)
            {
                // Archives can be in other ones.
                const ZipFile& inner = OpenArchive(file);
                const ZipFile::Entry* const main = FindMain(inner);
                const Source* const found = main ? Open(inner, *main) : nullptr;
                source = found ? *found : Source();
            }
            else
            {
                const auto& layer = m_layers.emplace_back(UsdLayer::Open(file));
                source = {layer.get(), &archive, entry.name.substr(0, entry.name.rfind('/') + 1)};
            }
        }
        return source.layer ? &source : nullptr;
    }

private:
    struct Archive
    {
        std::unique_ptr<InputStream> input;
        std::unique_ptr<ZipFile> file;
    };

    const ZipFile& OpenArchive(const std::vector<uint8_t>& file)
    {
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(file.data(), static_cast<UINT>(file.size())));
        THROW_IF_NULL_ALLOC(stream);
        Archive& archive = m_archives.emplace_back();
        archive.input = InputStream::Create(stream.get());
        archive.file = std::make_unique<ZipFile>(archive.input->Context());
        return *archive.file;
    }

    std::list<std::vector<uint8_t>> m_files;
    std::list<Archive> m_archives;
    std::vector<std::unique_ptr<UsdLayer>> m_layers;
    std::map<const ZipFile::Entry*, Source> m_sources;
};

// --- Scene -----------------------------------------------------------------------------------------------------------

class Stage
{
public:
    Stage()
    {
        m_model.materials.push_back({});
        m_looks.push_back({});
    }

    Model Draw(const Source& source, Library& library)
    {
        m_library = &library;
        m_model.up = source.layer->IsThirdUp() ? Model::Up::Third : Model::Up::Second;
        DrawFile(source);
        for (const std::string& name : source.layer->Others())
        {
            const Source* const other = m_model.triangles.empty() ? Open(source, name) : nullptr;
            if (other)
            {
                DrawFile(*other);
            }
        }
        if (m_model.triangles.empty())
        {
            m_model.isCloud = true;
            m_model.triangles = std::move(m_cloud);
            m_model.materials.clear();
        }
        Require(!m_model.triangles.empty());
        return std::move(m_model);
    }

private:
    // How something looks. The number is that of the material in the model.
    struct Look
    {
        std::array<float, 3> color = {0.6f, 0.6f, 0.6f};
        std::array<float, 6> change = {1, 0, 0, 0, 1, 0}; // of the places on the picture
        size_t material = 0;
        bool isKnown = false;
        std::string places = "st"; // what they are called
    };
    // Something in a file whose place is known
    struct Anchor
    {
        std::string path;
        Placement placement;
    };
    // What a thing has from those in which it is
    struct Outer
    {
        const Anchor* anchor = nullptr;
        Placement placement;
        size_t look = 0;
        const Property* skeleton = nullptr;
        const Property* animation = nullptr;
    };
    // What joints do with everything around them, as seen from where the skeleton is
    struct Skeleton
    {
        std::map<std::string, size_t, std::less<>> joints; // and their numbers
        std::vector<Placement> bones;
    };
    // How much each joint counts for every point
    struct Skin
    {
        std::vector<Placement> bones;
        std::vector<int32_t> joints;
        std::vector<float> weights;
        size_t count = 0;     // of joints for a point
        bool isWhole = false; // All points have the same ones.

        Placement At(size_t point, const Placement& usual) const noexcept
        {
            Placement mixed{{}};
            float sum = 0;
            const size_t begin = isWhole ? 0 : point * count;
            for (size_t i = begin; i < begin + count && i < std::min(joints.size(), weights.size()); ++i)
            {
                const auto joint = static_cast<size_t>(joints[i]);
                if (joint < bones.size() && weights[i] > 0)
                {
                    sum += weights[i];
                    for (size_t j = 0; j < 12; ++j)
                    {
                        mixed.to[j / 3][j % 3] += weights[i] * bones[joint].to[j / 3][j % 3];
                    }
                }
            }
            for (size_t j = 0; j < 12 && sum > 0; ++j)
            {
                mixed.to[j / 3][j % 3] /= sum;
            }
            return sum > 0 ? mixed : usual;
        }
    };
    // For every corner of a face, or for every point
    struct List
    {
        std::vector<float> numbers;
        std::vector<int32_t> indexes;
        std::string_view order;
        size_t channels = 3;

        // Null if there is none.
        const float* At(size_t face, size_t corner, size_t point) const noexcept
        {
            size_t index = order == "constant"      ? 0
                           : order == "uniform"     ? face
                           : order == "faceVarying" ? corner
                                                    : point;
            if (!indexes.empty())
            {
                index = index < indexes.size() && indexes[index] >= 0 ? static_cast<size_t>(indexes[index]) : SIZE_MAX;
            }
            return index < numbers.size() / channels ? &numbers[index * channels] : nullptr;
        }
    };
    struct Mesh
    {
        std::vector<Point> points;
        std::vector<int32_t> counts; // of the corners of every face
        std::vector<int32_t> corners;
        List normals;
        std::vector<Point> roundNormals; // of all corners, with one behind every face
        List colors;
        Skin skin;
        Placement placement;
    };

    const Source* Open(const Source& from, std::string_view name)
    {
        try
        {
            // What is in an archive can be written behind its name.
            const ZipFile::Entry* const entry = from.Find(name.substr(0, name.find('[')));
            return entry ? m_library->Open(*from.archive, *entry) : nullptr;
        }
        CATCH_LOG(); // It is better to see the others.
        return nullptr;
    }

    // --- Things ------------------------------------------------------------------------------------------------------

    void DrawFile(const Source& source)
    {
        const Thing* const main = source.layer->Main().empty() ? nullptr : source.layer->Find(source.layer->Main());
        const Anchor anchor;
        for (const Thing* const thing : {main, &source.layer->Root()})
        {
            if (thing && m_model.triangles.empty())
            {
                Visit(source, *thing, {.anchor = &anchor}, 0);
            }
        }
    }

    static bool IsVisible(const UsdLayer& layer, const Thing& thing)
    {
        const auto is = [&](const char* name, std::string_view word) {
            const Property* const property = thing.Find(name);
            const std::vector<std::string> words = layer.Words(property);
            return !words.empty() && words[0] == word && !property->isFilm;
        };
        const bool isOther = thing.kind == "Material" || thing.kind == "Shader" || thing.kind == "Skeleton";
        return thing.isThere && !isOther && !is("purpose", "guide") && !is("purpose", "proxy") &&
               !is("visibility", "invisible");
    }

    void Visit(const Source& source, const Thing& thing, const Outer& outer, int depth)
    {
        if (IsVisible(*source.layer, thing))
        {
            Outer own = outer;
            own.placement = ReadPlacement(*source.layer, thing).Then(outer.placement);
            VisitAt(source, thing, own, depth);
        }
    }

    // The place of the thing itself is already in this one.
    void VisitAt(const Source& source, const Thing& thing, Outer own, int depth)
    {
        if (depth >= kDeepest || ++m_visits > kMostVisits)
        {
            return;
        }
        const UsdLayer& layer = *source.layer;
        const Property* const skeleton = thing.Find("skel:skeleton");
        const Property* const animation = thing.Find("skel:animationSource");
        own.look = FindLook(source, thing, own.look);
        own.skeleton = skeleton ? skeleton : own.skeleton;
        own.animation = animation ? animation : own.animation;
        if (thing.kind == "PointInstancer")
        {
            VisitCopies(source, thing, own, depth);
            return; // What is in it is not there otherwise.
        }
        if (thing.kind == "Mesh")
        {
            DrawMesh(source, thing, own);
        }
        else if (thing.kind == "Points")
        {
            DrawPoints(layer, thing, own.placement);
        }
        else if (const std::optional<Surface> solid = MakeSolid(layer, thing))
        {
            DrawSolid(layer, thing, *solid, own);
        }
        for (const UsdLayer::Reference& reference : thing.references)
        {
            const Source* const other = reference.file.empty() ? &source : Open(source, reference.file);
            const Thing* const target = !other                   ? nullptr
                                        : reference.path.empty() ? other->layer->Find(other->layer->Main())
                                                                 : other->layer->Find(reference.path);
            if (target && target != &thing)
            {
                // Where it is said here counts more than what is said there.
                const bool isMoved = thing.Find("xformOpOrder") != nullptr;
                const Placement there = isMoved ? Placement() : ReadPlacement(*other->layer, *target);
                const Anchor anchor{target->path, there.Then(own.placement)};
                VisitAt(*other, *target, {.anchor = &anchor, .placement = anchor.placement, .look = own.look},
                        depth + 1);
            }
        }
        for (const Thing& each : thing.things)
        {
            Visit(source, each, own, depth + 1);
        }
    }

    // The same things at many places
    void VisitCopies(const Source& source, const Thing& thing, const Outer& outer, int depth)
    {
        const UsdLayer& layer = *source.layer;
        const Property* const kinds = thing.Find("prototypes");
        std::vector<const Thing*> things;
        if (kinds)
        {
            things.push_back(layer.Find(kinds->target));
            std::ranges::transform(kinds->others, std::back_inserter(things),
                                   [&](const std::string& path) { return layer.Find(path); });
        }
        const std::vector<int32_t> which = layer.Integers(thing.Find("protoIndices"));
        const Movements moves(layer, thing, "positions", "orientations", "scales");
        for (size_t i = 0; i < std::min(which.size(), moves.Count()) && m_visits < kMostVisits; ++i)
        {
            const auto kind = static_cast<size_t>(which[i]);
            if (kind < things.size() && things[kind])
            {
                const Placement place = ReadPlacement(layer, *things[kind]).Then(moves.At(i)).Then(outer.placement);
                const Anchor anchor{things[kind]->path, place};
                VisitAt(source, *things[kind], {.anchor = &anchor, .placement = place, .look = outer.look}, depth + 1);
            }
        }
    }

    // --- Materials ---------------------------------------------------------------------------------------------------

    static const Thing* FindOwner(const UsdLayer& layer, const Property* property)
    {
        return property && !property->target.empty()
                   ? layer.Find(std::string_view(property->target).substr(0, property->target.find('.')))
                   : nullptr;
    }

    // A value can also be that of the material, or of a group of shaders.
    static const Property* Follow(const UsdLayer& layer, const Property* property)
    {
        for (int i = 0; property && i < 8; ++i)
        {
            const Thing* const owner = FindOwner(layer, property);
            const size_t dot = property->target.find('.');
            const Property* const next = owner && dot != property->target.npos
                                             ? owner->Find(std::string_view(property->target).substr(dot + 1))
                                             : nullptr;
            if (!next || (next->target.empty() && !next->hasValue))
            {
                break;
            }
            property = next;
        }
        return property;
    }

    // What reads a picture, even if something changes its colours behind it. Null if there is none.
    static const Thing* FindPicture(const UsdLayer& layer, const Property* property, int depth = 0)
    {
        const Thing* const owner = FindOwner(layer, Follow(layer, property));
        if (!owner || owner->Find("inputs:file"))
        {
            return owner;
        }
        constexpr int kMost = 4;
        const Thing* found = nullptr;
        for (const auto& [name, input] : owner->properties)
        {
            const bool isLink = !found && depth < kMost && name.starts_with("inputs:") && !input.target.empty();
            found = isLink ? FindPicture(layer, &input, depth + 1) : found;
        }
        return found;
    }

    size_t FindLook(const Source& source, const Thing& thing, size_t outer)
    {
        const Property* const preview = thing.Find("material:binding:preview");
        const Property* const binding = preview ? preview : thing.Find("material:binding");
        if (!binding || binding->target.empty())
        {
            return outer;
        }
        const auto [known, isNew] = m_known.try_emplace({source.layer, binding->target});
        if (isNew)
        {
            const Thing* const material = source.layer->Find(binding->target);
            if (material)
            {
                m_looks.push_back(ReadLook(source, *material));
                known->second = m_looks.size() - 1;
            }
        }
        return known->second > 0 ? known->second : outer;
    }

    // A material leads to a shader, and that one to others with pictures.
    Look ReadLook(const Source& source, const Thing& material)
    {
        const UsdLayer& layer = *source.layer;
        Look look{.isKnown = true};
        const Thing* shader = FindOwner(layer, Follow(layer, material.Find("outputs:surface")));
        for (const Thing& each : material.things)
        {
            const std::vector<std::string> kind = layer.Words(each.Find("info:id"));
            shader = !shader && !kind.empty() && kind[0] == "UsdPreviewSurface" ? &each : shader;
        }
        if (!shader)
        {
            return look;
        }
        const auto numbersOf = [&](const char* name) { return layer.Numbers(Follow(layer, shader->Find(name))); };
        const auto inputOf = [&](std::initializer_list<const char*> names) {
            const Property* found = nullptr;
            for (const char* const name : names)
            {
                found = found ? found : shader->Find(name);
            }
            return found;
        };
        Model::Material result;
        const std::vector<float> opacity = numbersOf("inputs:opacity");
        const std::vector<float> threshold = numbersOf("inputs:opacityThreshold");
        result.opacity = opacity.size() == 1 && opacity[0] > 0 ? std::min(opacity[0], 1.0f) : 1;
        result.threshold = threshold.size() == 1 && threshold[0] > 0 ? std::min(threshold[0], 1.0f) : 0;

        const Property* color = inputOf({"inputs:diffuseColor", "inputs:baseColor", "inputs:base_color"});
        const Property* const shine = shader->Find("inputs:emissiveColor");
        std::vector<float> plain = layer.Numbers(Follow(layer, color));
        const Thing* picture = FindPicture(layer, color);
        const bool isBlack = std::ranges::all_of(plain, [](float light) { return light == 0; });
        if (!picture && isBlack && shine)
        {
            // Pictures that already have light in them are not lit again.
            const std::vector<float> light = layer.Numbers(Follow(layer, shine));
            picture = FindPicture(layer, shine);
            plain = std::ranges::any_of(light, [](float each) { return each > 0; }) ? light : plain;
        }
        if (plain.size() == 3)
        {
            look.color = {plain[0], plain[1], plain[2]};
        }
        if (picture)
        {
            const std::vector<std::string> files = layer.Words(Follow(layer, picture->Find("inputs:file")));
            result.picture = files.empty() ? -1 : ReadPicture(source, files[0]);
            const bool isRead = result.picture >= 0;
            const std::vector<float> tint = layer.Numbers(picture->Find(isRead ? "inputs:scale" : "inputs:fallback"));
            look.color = isRead ? std::array<float, 3>{1, 1, 1} : look.color;
            // If it is only black because the picture is not there, it is better not to believe it.
            const bool isTinted = std::ranges::any_of(tint.begin(), tint.begin() + std::min<size_t>(tint.size(), 3),
                                                      [](float share) { return share > 0; });
            for (size_t i = 0; i < 3 && tint.size() >= 3 && isTinted; ++i)
            {
                look.color[i] = tint[i];
            }
            const auto toOutside = [&](const char* name) {
                const std::vector<std::string> words = layer.Words(picture->Find(name));
                using Outside = Model::Material::Outside;
                return words.empty() || words[0] == "repeat" ? Outside::Again
                       : words[0] == "mirror"                ? Outside::Mirrored
                                                             : Outside::Edge;
            };
            result.outside = {toOutside("inputs:wrapS"), toOutside("inputs:wrapT")};
            ReadPlaces(layer, *picture, look);
            // Pictures for colours can have an opacity that means something else.
            const bool isSheer = FindPicture(layer, shader->Find("inputs:opacity")) == picture;
            result.threshold = isSheer ? result.threshold : 1;
        }
        look.material = m_model.materials.size();
        m_model.materials.push_back(result);
        return look;
    }

    // Which places on the picture are meant, and how they are moved
    void ReadPlaces(const UsdLayer& layer, const Thing& picture, Look& look) const
    {
        const Property* link = picture.Find("inputs:st");
        for (int i = 0; link && i < 4; ++i)
        {
            const Thing* const owner = FindOwner(layer, Follow(layer, link));
            if (!owner)
            {
                break;
            }
            const std::vector<std::string> kind = layer.Words(owner->Find("info:id"));
            if (kind.empty() || kind[0] != "UsdTransform2d")
            {
                const std::vector<std::string> words = layer.Words(Follow(layer, owner->Find("inputs:varname")));
                look.places = words.empty() ? look.places : words[0];
                break;
            }
            const auto pairOf = [&](const char* name, float usual) {
                const std::vector<float> n = layer.Numbers(owner->Find(name));
                return n.size() == 2 ? std::array{n[0], n[1]} : std::array{usual, usual};
            };
            const auto scale = pairOf("inputs:scale", 1);
            const auto move = pairOf("inputs:translation", 0);
            const std::vector<float> turn = layer.Numbers(owner->Find("inputs:rotation"));
            const float angle = turn.empty() ? 0 : turn[0] * std::numbers::pi_v<float> / 180;
            look.change = {scale[0] * std::cos(angle), -scale[1] * std::sin(angle), move[0],
                           scale[0] * std::sin(angle), scale[1] * std::cos(angle),  move[1]};
            link = owner->Find("inputs:in");
        }
    }

    int ReadPicture(const Source& source, const std::string& name)
    {
        const ZipFile::Entry* const entry = source.Find(name);
        const auto [known, isNew] = m_pictures.try_emplace(entry, -1);
        constexpr size_t kMostPictures = 1000;
        if (entry && isNew && m_model.pictures.size() < kMostPictures)
        {
            // The more there are, the smaller everything is that they are on.
            const size_t count = source.archive->Entries().size();
            const int size = count > 128 ? 256 : count > 32 ? 512 : 1024;
            try
            {
                m_model.pictures.push_back(OpenPicture(source.archive->Extract(*entry))->Decode(size));
                known->second = static_cast<int>(m_model.pictures.size()) - 1;
            }
            CATCH_LOG(); // It is better to see the model without it.
        }
        return known->second;
    }

    // --- Figures -----------------------------------------------------------------------------------------------------

    // Where something is that is not around, but in the same file
    static Placement Locate(const UsdLayer& layer, const Anchor& anchor, std::string_view path)
    {
        Placement placement = anchor.placement;
        for (size_t end = anchor.path.size(); path.starts_with(anchor.path) && end < path.size();)
        {
            end = std::min(path.find('/', end + 1), path.size());
            const Thing* const thing = layer.Find(path.substr(0, end));
            placement = thing ? ReadPlacement(layer, *thing).Then(placement) : placement;
        }
        return placement;
    }

    const Skeleton& ReadSkeleton(const UsdLayer& layer, const Thing& thing, const Property* animated)
    {
        const Property* const own = thing.Find("skel:animationSource");
        const Thing* const animation = FindOwner(layer, own ? own : animated);
        const auto [known, isNew] = m_skeletons.try_emplace({&thing, animation});
        Skeleton& skeleton = known->second;
        if (!isNew)
        {
            return skeleton;
        }
        // What the joints do when the animation begins
        std::map<std::string, Placement, std::less<>> moves;
        if (animation)
        {
            const Movements movements(layer, *animation, "translations", "rotations", "scales");
            const std::vector<std::string> joints = layer.Words(animation->Find("joints"));
            for (size_t i = 0; i < std::min(joints.size(), movements.Count()); ++i)
            {
                moves[joints[i]] = movements.At(i);
            }
        }
        const std::vector<float> rest = layer.Numbers(thing.Find("restTransforms"));
        const std::vector<float> bind = layer.Numbers(thing.Find("bindTransforms"));
        std::vector<Placement> places;
        for (const std::string& name : layer.Words(thing.Find("joints")))
        {
            const size_t index = places.size();
            const auto move = moves.find(name);
            Placement place = move != moves.end() ? move->second : PlacementAt(rest, index);
            // Their names say to which other ones they belong, which come first.
            for (size_t end = name.rfind('/'); end != name.npos && end > 0; end = name.rfind('/', end - 1))
            {
                const auto parent = skeleton.joints.find(std::string_view(name).substr(0, end));
                if (parent != skeleton.joints.end())
                {
                    place = place.Then(places[parent->second]);
                    break;
                }
            }
            const Placement before = PlacementAt(bind, index);
            place = moves.empty() && rest.empty() ? before : place;
            skeleton.joints.try_emplace(name, index);
            skeleton.bones.push_back(Reverse(before).Then(place));
            places.push_back(place);
        }
        return skeleton;
    }

    // Nothing if it has none.
    Skin ReadSkin(const UsdLayer& layer, const Thing& mesh, const Outer& outer, size_t points)
    {
        const Property* const joints = mesh.Find("primvars:skel:jointIndices");
        const Thing* const thing = FindOwner(layer, outer.skeleton);
        Skin skin;
        if (!joints || !thing)
        {
            return skin;
        }
        skin.joints = layer.Integers(joints);
        skin.weights = layer.Numbers(mesh.Find("primvars:skel:jointWeights"));
        skin.isWhole = joints->order == "constant";
        skin.count = skin.isWhole ? skin.joints.size() : skin.joints.size() / std::max<size_t>(points, 1);
        const Skeleton& skeleton = ReadSkeleton(layer, *thing, outer.animation);
        const Placement before = PlacementAt(layer.Numbers(mesh.Find("primvars:skel:geomBindTransform")), 0);
        const Placement place = Locate(layer, *outer.anchor, thing->path);
        // The mesh can count them in another order.
        const std::vector<std::string> names = layer.Words(mesh.Find("skel:joints"));
        const size_t count = names.empty() ? skeleton.bones.size() : names.size();
        m_effort += count;
        for (size_t i = 0; i < count; ++i)
        {
            const auto found = names.empty() ? skeleton.joints.end() : skeleton.joints.find(names[i]);
            const size_t joint = names.empty() ? i : found != skeleton.joints.end() ? found->second : SIZE_MAX;
            skin.bones.push_back(joint < skeleton.bones.size() ? before.Then(skeleton.bones[joint]).Then(place)
                                                               : outer.placement);
        }
        return skin;
    }

    // --- Shapes ------------------------------------------------------------------------------------------------------

    static List ReadList(const UsdLayer& layer, const Thing& thing, const std::string& name, size_t channels)
    {
        const Property* const property = thing.Find(name);
        return {.numbers = layer.Numbers(property),
                .indexes = layer.Integers(thing.Find(name + ":indices")),
                .order = property ? property->order : std::string_view(),
                .channels = channels};
    }

    void DrawMesh(const Source& source, const Thing& thing, const Outer& outer)
    {
        constexpr size_t kMostEffort = 500'000'000;
        if (m_effort > kMostEffort)
        {
            return;
        }
        const UsdLayer& layer = *source.layer;
        Mesh mesh{.placement = outer.placement};
        const std::vector<float> numbers = layer.Numbers(thing.Find("points"));
        for (size_t i = 0; i + 3 <= numbers.size(); i += 3)
        {
            mesh.points.push_back({numbers[i], numbers[i + 1], numbers[i + 2]});
        }
        mesh.counts = layer.Integers(thing.Find("faceVertexCounts"));
        mesh.corners = layer.Integers(thing.Find("faceVertexIndices"));
        m_effort += mesh.points.size() + mesh.counts.size() + mesh.corners.size();
        mesh.normals = ReadList(layer, thing, "primvars:normals", 3);
        mesh.normals = mesh.normals.numbers.empty() ? ReadList(layer, thing, "normals", 3) : std::move(mesh.normals);
        mesh.colors = ReadList(layer, thing, "primvars:displayColor", 3);
        mesh.colors.order = mesh.colors.order.empty() ? "constant"sv : mesh.colors.order;
        mesh.skin = ReadSkin(layer, thing, outer, mesh.points.size());

        // Parts of the faces can have materials of their own.
        std::vector<size_t> looks(mesh.counts.size(), FindUsualLook(layer, thing, outer.look));
        for (const Thing& part : thing.things)
        {
            const size_t own = part.kind == "GeomSubset" ? FindLook(source, part, SIZE_MAX) : SIZE_MAX;
            for (const int32_t face : own != SIZE_MAX ? layer.Integers(part.Find("indices")) : std::vector<int32_t>())
            {
                if (face >= 0 && static_cast<size_t>(face) < looks.size())
                {
                    looks[static_cast<size_t>(face)] = own;
                }
            }
        }
        // Something that programs would make finer is meant to be round.
        const std::vector<std::string> scheme = layer.Words(thing.Find("subdivisionScheme"));
        if (mesh.normals.numbers.empty() && (scheme.empty() || scheme[0] != "none"))
        {
            mesh.roundNormals = FindRoundNormals(mesh);
        }

        std::map<std::string, List> places;
        std::vector<Point> around;
        size_t begin = 0;
        for (size_t face = 0; face < mesh.counts.size(); ++face)
        {
            const auto count = static_cast<size_t>(std::max(mesh.counts[face], 0));
            if (count > mesh.corners.size() - begin)
            {
                break; // Something is missing.
            }
            const Look& look = m_looks[looks[face]];
            const auto [found, isNew] = places.try_emplace(look.places);
            if (isNew)
            {
                found->second = ReadList(layer, thing, "primvars:" + look.places, 2);
                const bool isMissing = found->second.numbers.empty();
                found->second = isMissing ? ReadList(layer, thing, "primvars:st", 2) : std::move(found->second);
            }
            around.clear();
            for (size_t i = begin; i < begin + count; ++i)
            {
                const auto point = static_cast<size_t>(mesh.corners[i]);
                around.push_back(point < mesh.points.size() ? mesh.points[point] : Point{NAN, NAN, NAN});
            }
            for (const auto& [a, b, c] : m_splitter.Split(around))
            {
                AddTriangle(mesh, found->second, look, face, {begin + a, begin + b, begin + c});
            }
            begin += count;
        }
    }

    // They are only drawn if there is nothing else.
    void DrawPoints(const UsdLayer& layer, const Thing& thing, const Placement& placement)
    {
        const std::vector<float> points = layer.Numbers(thing.Find("points"));
        const List colors = ReadList(layer, thing, "primvars:displayColor", 3);
        m_effort += points.size();
        constexpr size_t kMostPoints = 8'000'000;
        for (size_t i = 0; 3 * i + 3 <= points.size() && m_cloud.size() < kMostPoints; ++i)
        {
            const Point point = placement.Move({points[3 * i], points[3 * i + 1], points[3 * i + 2]});
            const float* const color = colors.At(0, 0, i);
            m_cloud.push_back({{point, point, point}, color ? ToColor(std::span(color, 3)) : Model::kPlastic});
        }
    }

    // Without a material, something can be sheer nevertheless.
    size_t FindUsualLook(const UsdLayer& layer, const Thing& thing, size_t outer)
    {
        const std::vector<float> opacity = layer.Numbers(thing.Find("primvars:displayOpacity"));
        if (outer != 0 || opacity.empty() || !(opacity[0] > 0 && opacity[0] < 1))
        {
            return outer;
        }
        const auto [known, isNew] = m_sheer.try_emplace(opacity[0], m_looks.size());
        if (isNew)
        {
            m_looks.push_back({.material = m_model.materials.size()});
            m_model.materials.push_back({.opacity = opacity[0]});
        }
        return known->second;
    }

    static std::vector<Point> FindRoundNormals(const Mesh& mesh)
    {
        Surface surface{.points = mesh.points, .crease = 1};
        size_t begin = 0;
        for (const int32_t number : mesh.counts)
        {
            const size_t count = std::min(static_cast<size_t>(std::max(number, 0)), mesh.corners.size() - begin);
            for (size_t i = begin; i < begin + count; ++i)
            {
                // The largest number is for the end of a face.
                surface.corners.push_back(mesh.corners[i] >= 0 ? static_cast<uint32_t>(mesh.corners[i]) : INT32_MAX);
            }
            surface.corners.push_back(Surface::kEnd);
            begin += count;
        }
        return FindNormals(surface);
    }

    void AddTriangle(const Mesh& mesh, const List& places, const Look& look, size_t face,
                     const std::array<size_t, 3>& which)
    {
        constexpr size_t kMostTriangles = 8'000'000;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_model.triangles.size() >= kMostTriangles);
        Model::Triangle triangle;
        Model::Cover cover{.material = look.material};
        std::array<float, 3> color{};
        for (size_t i = 0; i < 3; ++i)
        {
            const size_t corner = which[i];
            const auto point = static_cast<size_t>(mesh.corners[corner]);
            if (point >= mesh.points.size())
            {
                return;
            }
            const Placement placement = mesh.skin.At(point, mesh.placement);
            triangle.corners[i] = placement.Move(mesh.points[point]);
            constexpr float kFarAway = 1e12f;
            if (!std::ranges::all_of(triangle.corners[i], [](float place) { return std::abs(place) < kFarAway; }))
            {
                return;
            }
            const float* const written = mesh.normals.At(face, corner, point);
            const Point normal = written                                    ? Point{written[0], written[1], written[2]}
                                 : corner + face < mesh.roundNormals.size() ? mesh.roundNormals[corner + face]
                                                                            : Point();
            const auto& [x, y, z, middle] = placement.to;
            const Placement directions{{Cross(y, z), Cross(z, x), Cross(x, y), {}}};
            cover.normals[i] = WithLengthOne(directions.Move(normal));
            if (const float* const place = places.At(face, corner, point))
            {
                // The first row of a picture is at the top, but here it is the last one.
                const float right = look.change[0] * place[0] + look.change[1] * place[1] + look.change[2];
                const float up = look.change[3] * place[0] + look.change[4] * place[1] + look.change[5];
                cover.places[i] = {right, 1 - up};
            }
            const float* const own = look.isKnown ? nullptr : mesh.colors.At(face, corner, point);
            for (size_t channel = 0; channel < 3; ++channel)
            {
                color[channel] += (own ? own[channel] : look.color[channel]) / 3;
            }
        }
        triangle.color = ToColor(color);
        m_model.triangles.push_back(triangle);
        m_model.covers.push_back(cover);
    }

    static std::optional<Surface> MakeSolid(const UsdLayer& layer, const Thing& thing)
    {
        const auto numberOf = [&](const char* name, float usual) {
            const std::vector<float> numbers = layer.Numbers(thing.Find(name));
            return numbers.empty() ? usual : numbers[0];
        };
        const bool isCapsule = thing.kind == "Capsule";
        const float radius = numberOf("radius", isCapsule ? 0.5f : 1.0f);
        const float height = numberOf("height", isCapsule ? 1.0f : 2.0f);
        const float size = numberOf("size", 2);
        Surface solid;
        if (thing.kind == "Cube")
        {
            solid = MakeBox({size, size, size});
        }
        else if (thing.kind == "Sphere")
        {
            solid = MakeSphere(radius);
        }
        else if (thing.kind == "Cylinder" || isCapsule)
        {
            solid = MakeCone(radius, radius, isCapsule ? height + 2 * radius : height);
        }
        else if (thing.kind == "Cone")
        {
            solid = MakeCone(radius, 0, height);
        }
        else if (thing.kind == "Plane")
        {
            solid = MakeBox({numberOf("width", 2), 0, numberOf("length", 2)});
        }
        else
        {
            return std::nullopt;
        }
        // They stand along the third axis, unless something else is said.
        const std::vector<std::string> axis = layer.Words(thing.Find("axis"));
        const char up = axis.empty() || axis[0].empty() ? 'Z' : axis[0][0];
        for (Point& point : solid.points)
        {
            const auto [x, y, z] = point;
            point = up == 'Z' ? Point{x, -z, y} : up == 'X' ? Point{y, -x, z} : point;
        }
        return solid;
    }

    void DrawSolid(const UsdLayer& layer, const Thing& thing, Surface solid, const Outer& outer)
    {
        constexpr size_t kMostTriangles = 4'000'000;
        if (m_model.triangles.size() > kMostTriangles)
        {
            return; // More would not be seen.
        }
        const Look& look = m_looks[FindUsualLook(layer, thing, outer.look)];
        const std::vector<float> own = layer.Numbers(thing.Find("primvars:displayColor"));
        solid.faceColors = {own.size() >= 3 && !look.isKnown ? ToColor(own) : ToColor(look.color)};
        ModelBuilder builder;
        AddSurface(builder, solid, outer.placement);
        const Model part = std::move(builder).Finish(Model::Up::Third);
        for (size_t i = 0; i < part.triangles.size(); ++i)
        {
            m_model.triangles.push_back(part.triangles[i]);
            m_model.covers.push_back(part.covers[i]);
            m_model.covers.back().material = look.material;
        }
    }

    static constexpr int kMostVisits = 500'000;

    Library* m_library = nullptr;
    std::vector<Look> m_looks; // The first one is for things without a material.
    std::map<std::pair<const UsdLayer*, std::string>, size_t> m_known;
    std::map<float, size_t> m_sheer; // Looks without a material
    std::map<std::pair<const Thing*, const Thing*>, Skeleton> m_skeletons;
    std::map<const ZipFile::Entry*, int> m_pictures;
    FaceSplitter m_splitter;
    size_t m_effort = 0;
    int m_visits = 0;
    std::vector<Model::Triangle> m_cloud; // of points
    Model m_model;
};

} // namespace

bool IsUsd(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return text.starts_with("PXR-USDC"sv) || text.starts_with("#usda"sv);
}

bool HasUsd(const ZipFile& archive) noexcept
{
    return FindMain(archive) != nullptr;
}

Model ReadUsd(std::span<const uint8_t> file)
{
    const std::unique_ptr<UsdLayer> layer = UsdLayer::Open(file);
    Require(layer != nullptr);
    Library library;
    return Stage().Draw({.layer = layer.get()}, library);
}

Model ReadUsd(const ZipFile& archive)
{
    const ZipFile::Entry* const entry = FindMain(archive);
    Require(entry != nullptr);
    Library library;
    const Source* const source = library.Open(archive, *entry);
    Require(source != nullptr);
    return Stage().Draw(*source, library);
}

} // namespace lc
