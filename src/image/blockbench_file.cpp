#include "pch.h"

#include "common/json.h"
#include "common/unpack.h"
#include "image/blockbench_file.h"
#include "image/model_builder.h"
#include "image/open_picture.h"

#include <cmath>
#include <map>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Point = Model::Point;
using Spot = std::array<float, 2>; // on a picture

Point ReadPoint(const Json& numbers) noexcept
{
    const auto at = [&](size_t index) { return static_cast<float>(numbers[index].Number()); };
    return {at(0), at(1), at(2)};
}

// Turns around a point: first around the first axis, then around the second one, and then around the third one.
Placement TurnAround(const Point& middle, const Point& degrees) noexcept
{
    constexpr double kDegree = std::numbers::pi / 180;
    Placement turn;
    for (size_t axis = 0; axis < 3; ++axis)
    {
        const auto cosine = static_cast<float>(std::cos(degrees[axis] * kDegree));
        const auto sine = static_cast<float>(std::sin(degrees[axis] * kDegree));
        const size_t right = (axis + 1) % 3;
        const size_t up = (axis + 2) % 3;
        Placement one;
        one.to[right][right] = cosine;
        one.to[right][up] = sine;
        one.to[up][right] = -sine;
        one.to[up][up] = cosine;
        turn = turn.Then(one);
    }
    const Point moved = turn.Move(middle);
    turn.to[3] = {middle[0] - moved[0], middle[1] - moved[1], middle[2] - moved[2]};
    return turn;
}

class Blockbench
{
public:
    explicit Blockbench(const Json& root) : m_root(root) {}

    Model Read()
    {
        ReadPictures();
        for (const Json& group : m_root["groups"].Items())
        {
            m_groups.insert_or_assign(group["uuid"].Text(), &group);
        }
        ReadOutline(m_root["outliner"], {}, true, 0);
        for (const Json& element : m_root["elements"].Items())
        {
            AddElement(element);
        }
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_model.triangles.empty());
        m_model.up = Model::Up::Second;
        return std::move(m_model);
    }

private:
    struct Skin
    {
        size_t material = 0;
        Spot size = {16, 16}; // of the picture, in the units of the places on it
    };
    struct Holder
    {
        Placement place;
        bool isSeen = true;
    };

    void ReadPictures()
    {
        // The first material is for sides without a picture.
        m_model.materials.push_back({.threshold = 1});
        const Json& resolution = m_root["resolution"];
        const Spot usual = {static_cast<float>(resolution["width"].Number(16)),
                            static_cast<float>(resolution["height"].Number(16))};
        const bool hasOwnSize =
            m_root["meta"]["model_format"].Text() == "free"sv || !m_root["textures"][size_t{0}]["uv_width"].IsNothing();
        for (const Json& texture : m_root["textures"].Items())
        {
            Skin skin{.size = usual};
            const auto own = [&](std::string_view name) { return static_cast<float>(texture[name].Number()); };
            if (hasOwnSize && own("uv_width") > 0 && own("uv_height") > 0)
            {
                skin.size = {own("uv_width"), own("uv_height")};
            }
            const std::string_view source = texture["source"].Text();
            const size_t begin = source.find(";base64,"sv);
            constexpr size_t kMostPictures = 200;
            if (begin != source.npos && m_model.pictures.size() < kMostPictures)
            {
                try
                {
                    m_model.pictures.push_back(MakeSharp(OpenPicture(FromBase64(source.substr(begin + 8)))->Decode()));
                    skin.material = m_model.materials.size();
                    m_model.materials.push_back(
                        {.picture = static_cast<int>(m_model.pictures.size()) - 1, .threshold = 0.5f});
                }
                CATCH_LOG(); // The others are still there.
            }
            m_skins.push_back(skin);
        }
    }

    // The pictures are very small, and one should see their pixels.
    static Picture MakeSharp(Picture picture)
    {
        constexpr int kEnough = 1024;
        const int longer = std::max({picture.width, picture.height, 1});
        const int scale = std::min(kEnough / longer, 8);
        if (scale < 2)
        {
            return picture;
        }
        Picture larger{.width = picture.width * scale, .height = picture.height * scale, .hasAlpha = picture.hasAlpha};
        larger.pixels.resize(size_t{4} * static_cast<size_t>(larger.width) * static_cast<size_t>(larger.height));
        for (int y = 0; y < larger.height; ++y)
        {
            for (int x = 0; x < larger.width; ++x)
            {
                const size_t from = size_t{4} * (static_cast<size_t>(y / scale) * static_cast<size_t>(picture.width) +
                                                 static_cast<size_t>(x / scale));
                const size_t to =
                    size_t{4} * (static_cast<size_t>(y) * static_cast<size_t>(larger.width) + static_cast<size_t>(x));
                std::copy_n(&picture.pixels[from], 4, &larger.pixels[to]);
            }
        }
        return larger;
    }

    // Groups in groups, which turn everything in them
    void ReadOutline(const Json& items, const Placement& around, bool isSeen, int depth)
    {
        constexpr int kDeepest = 60;
        for (const Json& item : items.Items())
        {
            const Json& children = item["children"];
            if (item["uuid"].IsNothing())
            {
                m_holders.insert_or_assign(item.Text(), Holder{around, isSeen});
                continue;
            }
            // Newer files describe them somewhere else.
            const auto described = m_groups.find(item["uuid"].Text());
            const Json& group = described != m_groups.end() ? *described->second : item;
            const bool isHidden = group["visibility"].Text() == "false"sv;
            if (depth < kDeepest)
            {
                ReadOutline(children, TurnAround(ReadPoint(group["origin"]), ReadPoint(group["rotation"])).Then(around),
                            isSeen && !isHidden, depth + 1);
            }
        }
    }

    void AddElement(const Json& element)
    {
        const auto holder = m_holders.find(element["uuid"].Text());
        const Placement around = holder != m_holders.end() ? holder->second.place : Placement();
        const bool isHidden =
            (holder != m_holders.end() && !holder->second.isSeen) || element["visibility"].Text() == "false"sv;
        if (isHidden)
        {
            return;
        }
        const std::string_view kind = element["type"].Text();
        const Point origin = ReadPoint(element["origin"]);
        const Placement turn = TurnAround(origin, ReadPoint(element["rotation"]));
        if (kind == "mesh"sv)
        {
            // Its corners are measured from its origin.
            AddMesh(element, Placement{{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, origin}}}.Then(turn).Then(around));
        }
        else if (kind.empty() || kind == "cube"sv)
        {
            AddBox(element, turn.Then(around));
        }
    }

    static Model::Color ColorOf(const Json& element) noexcept
    {
        constexpr Model::Color kMarks[] = {{162, 194, 250}, {255, 236, 140}, {250, 190, 120}, {250, 150, 150},
                                           {200, 170, 240}, {140, 180, 240}, {140, 226, 170}, {190, 236, 140},
                                           {250, 170, 214}, {200, 204, 212}};
        return kMarks[element["color"].Index(0) % std::size(kMarks)];
    }

    // The number of the picture, or nothing if this side was taken away
    std::optional<Skin> SkinOf(const Json& face) const
    {
        // If it is there, but says nothing, it was taken away.
        const Json& texture = face["texture"];
        if (texture.IsNothing() && !texture.Name().empty())
        {
            return std::nullopt;
        }
        const size_t index = texture.Index();
        return index < m_skins.size() ? m_skins[index] : Skin();
    }

    void AddBox(const Json& element, const Placement& place)
    {
        const auto more = static_cast<float>(element["inflate"].Number());
        Point from = ReadPoint(element["from"]);
        Point to = ReadPoint(element["to"]);
        for (size_t axis = 0; axis < 3; ++axis)
        {
            from[axis] -= more;
            to[axis] += more;
        }
        const auto [left, low, back] = from;
        const auto [right, high, front] = to;
        // As seen from outside, beginning at the top left corner and going around to the right
        const std::pair<std::string_view, std::array<Point, 4>> sides[] = {
            {"north", {{{right, high, back}, {left, high, back}, {left, low, back}, {right, low, back}}}},
            {"south", {{{left, high, front}, {right, high, front}, {right, low, front}, {left, low, front}}}},
            {"west", {{{left, high, back}, {left, high, front}, {left, low, front}, {left, low, back}}}},
            {"east", {{{right, high, front}, {right, high, back}, {right, low, back}, {right, low, front}}}},
            {"up", {{{left, high, back}, {right, high, back}, {right, high, front}, {left, high, front}}}},
            {"down", {{{left, low, front}, {right, low, front}, {right, low, back}, {left, low, back}}}},
        };
        const Json& faces = element["faces"];
        for (const auto& [name, corners] : sides)
        {
            const Json& face = faces[name];
            const std::optional<Skin> skin = SkinOf(face);
            if (face.IsNothing() || !skin)
            {
                continue;
            }
            const auto at = [&](size_t index) { return static_cast<float>(face["uv"][index].Number()); };
            const std::array<Spot, 4> spots = {{{at(0), at(1)}, {at(2), at(1)}, {at(2), at(3)}, {at(0), at(3)}}};
            const auto quarters = static_cast<size_t>(std::max(face["rotation"].Number(), 0.0)) / 90;
            std::array<Spot, 4> turned{};
            for (size_t i = 0; i < turned.size(); ++i)
            {
                turned[i] = spots[(i + 3 * quarters) % 4];
            }
            AddSide(corners, turned, *skin, ColorOf(element), place);
        }
    }

    void AddMesh(const Json& element, const Placement& place)
    {
        std::map<std::string_view, Point> known;
        for (const Json& corner : element["vertices"].Items())
        {
            known.insert_or_assign(corner.Name(), ReadPoint(corner));
        }
        for (const Json& face : element["faces"].Items())
        {
            const std::optional<Skin> skin = SkinOf(face);
            std::vector<Point> corners;
            std::vector<Spot> spots;
            for (const Json& name : face["vertices"].Items())
            {
                const auto found = known.find(name.Text());
                if (found != known.end())
                {
                    const Json& spot = face["uv"][name.Text()];
                    corners.push_back(found->second);
                    spots.push_back(
                        {static_cast<float>(spot[size_t{0}].Number()), static_cast<float>(spot[1].Number())});
                }
            }
            if (!skin || corners.size() < 3)
            {
                continue;
            }
            std::array<Point, 4> four = {corners[0], corners[1], corners[2], corners.back()};
            std::array<Spot, 4> on = {spots[0], spots[1], spots[2], spots.back()};
            if (corners.size() == 4)
            {
                PutInOrder(four, on);
            }
            AddSide(four, on, *skin, ColorOf(element), place);
        }
    }

    // The corners are in any order, but both ways through the middle are longest if they really go around.
    static void PutInOrder(std::array<Point, 4>& corners, std::array<Spot, 4>& spots) noexcept
    {
        const auto areaOf = [&](size_t a, size_t b, size_t c, size_t d) {
            const Point normal = Cross(Subtract(corners[c], corners[a]), Subtract(corners[d], corners[b]));
            return Dot(normal, normal);
        };
        const float usual = areaOf(0, 1, 2, 3);
        const float second = areaOf(0, 2, 1, 3);
        const float third = areaOf(0, 1, 3, 2);
        const size_t other = second > usual && second >= third ? 1 : third > usual ? 3 : 2;
        std::swap(corners[2], corners[other]);
        std::swap(spots[2], spots[other]);
    }

    void AddSide(const std::array<Point, 4>& corners, const std::array<Spot, 4>& spots, const Skin& skin,
                 const Model::Color& color, const Placement& place)
    {
        constexpr size_t kMostTriangles = 2'000'000;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_model.triangles.size() >= kMostTriangles);
        constexpr Model::Color kWhite = {255, 255, 255}; // Only the picture counts.
        for (const std::array<size_t, 3>& each : {std::array<size_t, 3>{0, 1, 2}, std::array<size_t, 3>{0, 2, 3}})
        {
            Model::Triangle triangle{.color = skin.material != 0 ? kWhite : color};
            Model::Cover cover{.material = skin.material};
            for (size_t i = 0; i < each.size(); ++i)
            {
                triangle.corners[i] = place.Move(corners[each[i]]);
                cover.places[i] = {spots[each[i]][0] / skin.size[0], spots[each[i]][1] / skin.size[1]};
            }
            const bool isFinite = std::ranges::all_of(triangle.corners, [](const Point& corner) {
                return std::ranges::all_of(corner, [](float each) { return std::abs(each) < 1e6f; });
            });
            if (isFinite)
            {
                m_model.triangles.push_back(triangle);
                m_model.covers.push_back(cover);
            }
        }
    }

    const Json& m_root;
    std::vector<Skin> m_skins; // of all pictures
    std::map<std::string_view, const Json*> m_groups;
    std::map<std::string_view, Holder> m_holders; // of the elements in groups
    Model m_model;
};

} // namespace

bool IsBlockbench(std::string_view beginning) noexcept
{
    const std::string_view text = beginning.substr(0, 4000);
    const size_t first = text.find_first_not_of(" \t\r\n");
    const auto has = [&](std::string_view name) { return text.find(name) != text.npos; };
    // Other programs put its parts in the order of their names.
    return first != text.npos && text[first] == '{' &&
           ((has("\"meta\""sv) && has("\"model_format\""sv)) ||
            (has("\"elements\""sv) && has("\"faces\""sv) && has("\"box_uv\""sv)));
}

Model ReadBlockbench(std::string_view text)
{
    const Json root = Json::Parse(text);
    return Blockbench(root).Read();
}

} // namespace lc
