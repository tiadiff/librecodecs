#include "pch.h"

#include "image/scratch_file.h"
#include "common/json.h"
#include "common/tags.h"
#include "image/collage.h"
#include "image/open_picture.h"
#include "image/zip_file.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr float kWidth = 480;
constexpr float kHeight = 360;
constexpr float kLarger = 2; // than it is in the browser

// Somebody on the stage, or what is behind all of them
struct Actor
{
    enum class Turning : uint8_t
    {
        All,
        LeftAndRight,
        None,
    };

    float x = 0; // from the middle
    float y = 0; // goes up
    float size = 1;
    float direction = 90; // Straight up is 0, and to the right is 90.
    Turning turning = Turning::None;
    std::string file;
    float middleX = 0; // of the picture, around which it turns
    float middleY = 0;
    float finer = 1; // Pictures with pixels have two of them for each one of the stage.
};

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

float ToNumber(std::string_view text) noexcept
{
    float number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return std::isfinite(number) ? number : 0;
}

// Where a drawing begins, and how wide it is on the stage. We make it larger when we draw it.
struct Frame
{
    float left = 0;
    float top = 0;
    float width = 0;

    explicit Frame(std::string_view svg)
    {
        constexpr std::string_view kBetween = " ,";
        const std::vector<std::string_view> tags = TagsOf(svg, "svg");
        const std::string_view first = tags.empty() ? std::string_view() : tags[0];
        std::string_view box = AttributeOf(first, "viewBox");
        for (float* const number : {&left, &top, &width})
        {
            *number = ToNumber(box);
            box.remove_prefix(std::min(box.find_first_of(kBetween), box.size()));
            box.remove_prefix(std::min(box.find_first_not_of(kBetween), box.size()));
        }
        const std::string_view known = AttributeOf(first, "width");
        width = known.empty() || known.ends_with('%') ? width : ToNumber(known);
    }
};

float NumberOf(const Json& number, double usual = 0) noexcept
{
    return static_cast<float>(number.Number(usual));
}

// What the third version of the program writes. Null if somebody cannot be seen.
std::optional<Actor> ReadActor(const Json& about)
{
    const bool isStage = about["isStage"].IsTrue();
    const Json& costume = about["costumes"][about["currentCostume"].Index(0)];
    if (costume.IsNothing() || (!isStage && about["visible"].Text() == "false"sv))
    {
        return std::nullopt;
    }
    Actor actor{.middleX = NumberOf(costume["rotationCenterX"]),
                .middleY = NumberOf(costume["rotationCenterY"]),
                .finer = NumberOf(costume["bitmapResolution"], 1)};
    actor.file = costume["md5ext"].Text();
    if (actor.file.empty())
    {
        actor.file = std::format("{}.{}", costume["assetId"].Text(), costume["dataFormat"].Text());
    }
    if (!isStage)
    {
        const std::string_view style = about["rotationStyle"].Text();
        actor.x = NumberOf(about["x"]);
        actor.y = NumberOf(about["y"]);
        actor.size = NumberOf(about["size"], 100) / 100;
        actor.direction = NumberOf(about["direction"], 90);
        actor.turning = style == "left-right"sv     ? Actor::Turning::LeftAndRight
                        : style == "don't rotate"sv ? Actor::Turning::None
                                                    : Actor::Turning::All;
    }
    return actor;
}

// The second version has other names for all of that, and its files only have numbers.
std::optional<Actor> ReadOldActor(const Json& about, bool isStage, const ZipFile& archive)
{
    const Json& costume = about["costumes"][about["currentCostumeIndex"].Index(0)];
    if (costume.IsNothing() || (!isStage && about["visible"].Text() == "false"sv))
    {
        return std::nullopt;
    }
    Actor actor{.middleX = NumberOf(costume["rotationCenterX"]),
                .middleY = NumberOf(costume["rotationCenterY"]),
                .finer = NumberOf(costume["bitmapResolution"], 1)};
    const std::string number = std::format("{}.", costume["baseLayerID"].Text());
    for (const ZipFile::Entry& entry : archive.Entries())
    {
        // Sounds have the same numbers.
        const bool isSound = entry.name.ends_with(".wav") || entry.name.ends_with(".mp3");
        actor.file = entry.name.starts_with(number) && !isSound ? entry.name : actor.file;
    }
    if (!isStage)
    {
        const std::string_view style = about["rotationStyle"].Text();
        actor.x = NumberOf(about["scratchX"]);
        actor.y = NumberOf(about["scratchY"]);
        actor.size = NumberOf(about["scale"], 1);
        actor.direction = NumberOf(about["direction"], 90);
        actor.turning = style == "leftRight"sv ? Actor::Turning::LeftAndRight
                        : style == "none"sv    ? Actor::Turning::None
                                               : Actor::Turning::All;
    }
    return actor;
}

std::vector<Actor> ReadActors(const Json& root, const ZipFile& archive)
{
    std::vector<Actor> actors;
    const auto add = [&](std::optional<Actor> actor) {
        if (actor)
        {
            actors.push_back(std::move(*actor));
        }
    };
    if (root["targets"].IsNothing())
    {
        add(ReadOldActor(root, true, archive));
        for (const Json& child : root["children"].Items())
        {
            add(ReadOldActor(child, false, archive));
        }
        return actors;
    }
    std::vector<const Json*> order;
    std::ranges::transform(root["targets"].Items(), std::back_inserter(order), [](const Json& each) { return &each; });
    std::ranges::stable_sort(order, {}, [](const Json* each) { return (*each)["layerOrder"].Number(); });
    for (const Json* const each : order)
    {
        add(ReadActor(*each));
    }
    return actors;
}

void Draw(Collage& stage, const Actor& actor, const ZipFile& archive)
{
    const ZipFile::Entry* const entry = archive.Find(actor.file);
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, entry);
    const std::vector<uint8_t> file = archive.Extract(*entry);
    const std::unique_ptr<PictureReader> reader = OpenPicture(file);
    constexpr int kEnough = 1024;
    const Picture picture = reader->Decode(kEnough);
    const Frame frame(actor.file.ends_with(".svg") ? ToText(file) : ""sv);
    const float finer = frame.width > 0 ? 1 : std::max(actor.finer, 1.0f);
    // How many of its own points it is wide, and how many pixels one of them has here
    const float points = frame.width > 0 ? frame.width : static_cast<float>(reader->Width());
    const float pixels = static_cast<float>(picture.width) / points;
    const float scale = kLarger * actor.size / finer / pixels;
    const float turn = actor.turning == Actor::Turning::All ? actor.direction - 90 : 0;
    const float angle = turn * std::numbers::pi_v<float> / 180;
    const float side = actor.turning == Actor::Turning::LeftAndRight && actor.direction < 0 ? -1.0f : 1.0f;
    Collage::Placement to{.xx = scale * side * std::cos(angle),
                          .xy = -scale * std::sin(angle),
                          .yx = scale * side * std::sin(angle),
                          .yy = scale * std::cos(angle)};
    const float middleX = (actor.middleX - frame.left) * pixels;
    const float middleY = (actor.middleY - frame.top) * pixels;
    to.left = kLarger * (kWidth / 2 + actor.x) - to.xx * middleX - to.xy * middleY;
    to.top = kLarger * (kHeight / 2 - actor.y) - to.yx * middleX - to.yy * middleY;
    stage.Add(picture, to);
}

} // namespace

std::unique_ptr<PictureReader> OpenStage(const ZipFile& archive)
{
    const ZipFile::Entry* const about = archive.Find("project.json");
    if (!about)
    {
        return nullptr;
    }
    const std::vector<uint8_t> text = archive.Extract(*about);
    const Json root = Json::Parse(ToText(text));
    if (root["targets"].IsNothing() && root["objName"].IsNothing())
    {
        return nullptr;
    }
    constexpr size_t kMostActors = 300; // More would take long.
    const std::vector<Actor> actors = ReadActors(root, archive);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, actors.empty());
    auto stage = std::make_unique<Collage>(static_cast<int>(kLarger * kWidth), static_cast<int>(kLarger * kHeight));
    stage->Fill(0xffffffff);
    for (const Actor& actor : std::span(actors).first(std::min(actors.size(), kMostActors)))
    {
        try
        {
            Draw(*stage, actor, archive);
        }
        CATCH_LOG(); // It is better to see the others.
    }
    // Nobody has drawn anything yet, or the program draws it later.
    const std::vector<uint8_t> pixels = stage->Decode().pixels;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, std::ranges::all_of(pixels, [](uint8_t value) { return value == 255; }));
    return stage;
}

} // namespace lc
