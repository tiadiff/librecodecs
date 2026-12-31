#include "pch.h"

#include "office/shapes.h"
#include "common/text.h"
#include "image/open_picture.h"
#include "office/metafile.h"

#include <cmath>
#include <numbers>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr float kPi = std::numbers::pi_v<float>;

struct Hue
{
    float hue = 0; // from 0 to 6
    float saturation = 0;
    float lightness = 0;
};
using Rgb = std::array<float, 3>;

Hue ToHue(const Rgb& color) noexcept
{
    const auto [least, most] = std::ranges::minmax(color);
    const float range = most - least;
    Hue hue{.lightness = (least + most) / 2};
    if (range > 0)
    {
        const auto [red, green, blue] = color;
        hue.saturation = range / (1 - std::abs(2 * hue.lightness - 1));
        hue.hue = most == red     ? std::fmod((green - blue) / range + 6, 6.0f)
                  : most == green ? (blue - red) / range + 2
                                  : (red - green) / range + 4;
    }
    return hue;
}

Rgb ToRgb(const Hue& hue) noexcept
{
    const float range = (1 - std::abs(2 * hue.lightness - 1)) * hue.saturation;
    Rgb color{};
    for (size_t channel = 0; channel < 3; ++channel)
    {
        // Every channel is strong around a hue of its own.
        const float distance = std::abs(std::fmod(hue.hue - 2 * static_cast<float>(channel) + 9, 6.0f) - 3);
        color[channel] = hue.lightness + range * (std::clamp(2 - distance, 0.0f, 1.0f) - 0.5f);
    }
    return color;
}

float ToLight(float value) noexcept
{
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

float FromLight(float light) noexcept
{
    return light <= 0.0031308f ? light * 12.92f : 1.055f * std::pow(light, 1 / 2.4f) - 0.055f;
}

uint32_t ToNumber(const Rgb& color, float opacity) noexcept
{
    const auto toByte = [](float value) {
        return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255));
    };
    return toByte(opacity) << 24 | toByte(color[0]) << 16 | toByte(color[1]) << 8 | toByte(color[2]);
}

uint32_t ColorByName(std::string_view name) noexcept
{
    constexpr std::pair<std::string_view, uint32_t> kColors[] = {
        {"black", 0x000000},     {"white", 0xffffff},      {"red", 0xff0000},         {"green", 0x008000},
        {"blue", 0x0000ff},      {"yellow", 0xffff00},     {"cyan", 0x00ffff},        {"magenta", 0xff00ff},
        {"gray", 0x808080},      {"grey", 0x808080},       {"lightGray", 0xd3d3d3},   {"ltGray", 0xd3d3d3},
        {"darkGray", 0xa9a9a9},  {"dkGray", 0xa9a9a9},     {"silver", 0xc0c0c0},      {"orange", 0xffa500},
        {"darkBlue", 0x00008b},  {"dkBlue", 0x00008b},     {"darkRed", 0x8b0000},     {"dkRed", 0x8b0000},
        {"darkGreen", 0x006400}, {"dkGreen", 0x006400},    {"lime", 0x00ff00},        {"navy", 0x000080},
        {"purple", 0x800080},    {"teal", 0x008080},       {"maroon", 0x800000},      {"olive", 0x808000},
        {"pink", 0xffc0cb},      {"brown", 0xa52a2a},      {"gold", 0xffd700},        {"lightBlue", 0xadd8e6},
        {"ltBlue", 0xadd8e6},    {"lightGreen", 0x90ee90}, {"lightYellow", 0xffffe0}, {"whiteSmoke", 0xf5f5f5},
    };
    const auto found = std::ranges::find(kColors, name, &std::pair<std::string_view, uint32_t>::first);
    return found != std::end(kColors) ? found->second | 0xff000000 : 0xff808080;
}

float Share(std::string_view text, float usual = 0) noexcept
{
    return lc::ToNumber(text, usual) / (text.ends_with('%') ? 100.0f : 100'000.0f);
}

// --- Outlines
// ----------------------------------------------------------------------------------------------------------

// A part of an ellipse, from one angle over another one, clockwise
void AddArc(Outline& outline, D2D1_POINT_2F middle, float width, float height, float begin, float sweep, bool isNew)
{
    const int parts = std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / (kPi / 2) - 0.001f)));
    const float step = sweep / static_cast<float>(parts);
    const float pull = 4.0f / 3 * std::tan(step / 4);
    const auto at = [&](float angle, float along) {
        const float x = std::cos(angle) - along * std::sin(angle);
        const float y = std::sin(angle) + along * std::cos(angle);
        return D2D1_POINT_2F{middle.x + width * x, middle.y + height * y};
    };
    const D2D1_POINT_2F first = at(begin, 0);
    if (isNew)
    {
        outline.MoveTo(first.x, first.y);
    }
    else
    {
        outline.LineTo(first.x, first.y);
    }
    for (int i = 0; i < parts; ++i)
    {
        const float from = begin + step * static_cast<float>(i);
        outline.CurveTo(at(from, pull), at(from + step, -pull), at(from + step, 0));
    }
}

Outline MakeEllipse(const Frame& frame)
{
    Outline outline;
    AddArc(outline, {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2}, frame.Width() / 2,
           frame.Height() / 2, 0, 2 * kPi, true);
    outline.Close();
    return outline;
}

// The corners in the order top left, top right, bottom right, bottom left
Outline MakeRounded(const Frame& frame, const std::array<float, 4>& corners)
{
    const auto [left, top, right, bottom] = frame;
    const auto [first, second, third, fourth] = corners;
    Outline outline;
    AddArc(outline, {left + first, top + first}, first, first, kPi, kPi / 2, true);
    AddArc(outline, {right - second, top + second}, second, second, -kPi / 2, kPi / 2, false);
    AddArc(outline, {right - third, bottom - third}, third, third, 0, kPi / 2, false);
    AddArc(outline, {left + fourth, bottom - fourth}, fourth, fourth, kPi / 2, kPi / 2, false);
    outline.Close();
    return outline;
}

// Points in shares of the width and height
Outline MakePolygon(const Frame& frame, std::initializer_list<D2D1_POINT_2F> points)
{
    Outline outline;
    for (const auto& [x, y] : points)
    {
        outline.LineTo(frame.left + x * frame.Width(), frame.top + y * frame.Height());
    }
    outline.Close();
    return outline;
}

Outline MakeStar(const Frame& frame, int points, float inside)
{
    Outline outline;
    for (int i = 0; i < 2 * points; ++i)
    {
        const float angle = kPi * static_cast<float>(i) / static_cast<float>(points) - kPi / 2;
        const float radius = i % 2 == 0 ? 0.5f : inside;
        outline.LineTo(frame.left + frame.Width() * (0.5f + radius * std::cos(angle)),
                       frame.top + frame.Height() * (0.5f + radius * std::sin(angle)));
    }
    outline.Close();
    return outline;
}

// What somebody says, as in a comic. The tip is so far away from the middle, in shares of the width and height.
Outline MakeBubble(std::string_view name, const Frame& frame, float x, float y)
{
    const float corner = std::min(frame.Width(), frame.Height()) * 0.16667f;
    Outline outline = name == "wedgeRectCallout"sv      ? Outline::Around(frame)
                      : name == "wedgeEllipseCallout"sv ? MakeEllipse(frame)
                                                        : MakeRounded(frame, {corner, corner, corner, corner});
    const D2D1_POINT_2F middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
    const D2D1_POINT_2F tip = {middle.x + x * frame.Width(), middle.y + y * frame.Height()};
    if (std::abs(x) <= 0.5f && std::abs(y) <= 0.5f)
    {
        return outline;
    }
    // It begins at the side that is closest to it.
    const bool isBeside = std::abs(x) > std::abs(y);
    const float half = (isBeside ? frame.Height() : frame.Width()) / 12;
    const float along = isBeside ? std::clamp(tip.y, frame.top + 2 * half + corner, frame.bottom - 2 * half - corner)
                                 : std::clamp(tip.x, frame.left + 2 * half + corner, frame.right - 2 * half - corner);
    const float edge =
        isBeside ? (x > 0 ? frame.right - 1 : frame.left + 1) : (y > 0 ? frame.bottom - 1 : frame.top + 1);
    const auto at = [&](float place) { return isBeside ? D2D1_POINT_2F{edge, place} : D2D1_POINT_2F{place, edge}; };
    outline.MoveTo(at(along - half).x, at(along - half).y);
    outline.LineTo(tip.x, tip.y);
    outline.LineTo(at(along + half).x, at(along + half).y);
    outline.Close();
    return outline;
}

// Of the drawings that have a name. The numbers change their look, in shares of the shorter side in most cases.
Outline MakeNamed(std::string_view name, const Frame& frame, const std::map<std::string_view, float>& numbers,
                  bool& isOpen)
{
    const float width = std::max(frame.Width(), 0.01f);
    const float height = std::max(frame.Height(), 0.01f);
    const float shorter = std::min(width, height);
    const auto number = [&](std::string_view key, float usual) {
        const auto found = numbers.find(key);
        return found != numbers.end() ? found->second : usual;
    };
    const auto [left, top, right, bottom] = frame;
    if (name == "ellipse"sv || name == "flowChartConnector"sv)
    {
        return MakeEllipse(frame);
    }
    if (name == "wedgeRoundRectCallout"sv || name == "wedgeRectCallout"sv || name == "wedgeEllipseCallout"sv)
    {
        return MakeBubble(name, frame, number("adj1"sv, -0.20833f), number("adj2"sv, 0.625f));
    }
    if (name == "roundRect"sv || name == "flowChartAlternateProcess"sv)
    {
        const float corner =
            shorter * std::clamp(number(name == "roundRect"sv ? "adj"sv : "none"sv, 0.16667f), 0.0f, 0.5f);
        return MakeRounded(frame, {corner, corner, corner, corner});
    }
    if (name == "flowChartTerminator"sv)
    {
        return MakeRounded(frame, {shorter / 2, shorter / 2, shorter / 2, shorter / 2});
    }
    if (name == "round1Rect"sv)
    {
        return MakeRounded(frame, {0, shorter * std::clamp(number("adj"sv, 0.16667f), 0.0f, 0.5f), 0, 0});
    }
    if (name == "round2SameRect"sv)
    {
        const float above = shorter * std::clamp(number("adj1"sv, 0.16667f), 0.0f, 0.5f);
        const float below = shorter * std::clamp(number("adj2"sv, 0), 0.0f, 0.5f);
        return MakeRounded(frame, {above, above, below, below});
    }
    if (name == "round2DiagRect"sv)
    {
        const float one = shorter * std::clamp(number("adj1"sv, 0.16667f), 0.0f, 0.5f);
        const float other = shorter * std::clamp(number("adj2"sv, 0), 0.0f, 0.5f);
        return MakeRounded(frame, {one, other, one, other});
    }
    if (name == "line"sv || name.starts_with("straightConnector"sv))
    {
        isOpen = true;
        Outline outline;
        outline.MoveTo(left, top);
        outline.LineTo(right, bottom);
        return outline;
    }
    if (name.starts_with("bentConnector"sv) || name.starts_with("curvedConnector"sv))
    {
        isOpen = true;
        const float middle = left + width * number("adj1"sv, 0.5f);
        Outline outline;
        outline.MoveTo(left, top);
        if (name.starts_with("curved"sv))
        {
            outline.CurveTo({middle, top}, {middle, bottom}, {right, bottom});
            return outline;
        }
        const bool isSimple = name == "bentConnector2"sv;
        outline.LineTo(isSimple ? right : middle, top);
        if (!isSimple)
        {
            outline.LineTo(middle, bottom);
        }
        outline.LineTo(right, bottom);
        return outline;
    }
    if (name == "arc"sv)
    {
        isOpen = true;
        constexpr float kDegrees = 100'000.0f / 60'000 * kPi / 180;
        const float begin = number("adj1"sv, 162.0f) * kDegrees;
        const float end = number("adj2"sv, 0) * kDegrees;
        Outline outline;
        AddArc(outline, {(left + right) / 2, (top + bottom) / 2}, width / 2, height / 2, begin,
               end > begin ? end - begin : end - begin + 2 * kPi, true);
        return outline;
    }
    if (name == "triangle"sv || name == "flowChartExtract"sv)
    {
        return MakePolygon(frame, {{number("adj"sv, 0.5f), 0}, {1, 1}, {0, 1}});
    }
    if (name == "flowChartMerge"sv)
    {
        return MakePolygon(frame, {{0, 0}, {1, 0}, {0.5f, 1}});
    }
    if (name == "rtTriangle"sv)
    {
        return MakePolygon(frame, {{0, 0}, {1, 1}, {0, 1}});
    }
    if (name == "diamond"sv || name == "flowChartDecision"sv)
    {
        return MakePolygon(frame, {{0.5f, 0}, {1, 0.5f}, {0.5f, 1}, {0, 0.5f}});
    }
    if (name == "parallelogram"sv || name == "flowChartInputOutput"sv)
    {
        const float lean = name == "parallelogram"sv ? std::min(number("adj"sv, 0.25f) * shorter / width, 1.0f) : 0.2f;
        return MakePolygon(frame, {{lean, 0}, {1, 0}, {1 - lean, 1}, {0, 1}});
    }
    if (name == "trapezoid"sv)
    {
        const float lean = std::min(number("adj"sv, 0.25f) * shorter / width, 0.5f);
        return MakePolygon(frame, {{lean, 0}, {1 - lean, 0}, {1, 1}, {0, 1}});
    }
    if (name == "hexagon"sv || name == "flowChartPreparation"sv)
    {
        const float lean = std::min(number("adj"sv, 0.25f) * shorter / width, 0.5f);
        return MakePolygon(frame, {{lean, 0}, {1 - lean, 0}, {1, 0.5f}, {1 - lean, 1}, {lean, 1}, {0, 0.5f}});
    }
    if (name == "octagon"sv)
    {
        const float x = std::min(number("adj"sv, 0.29289f) * shorter / width, 0.5f);
        const float y = std::min(number("adj"sv, 0.29289f) * shorter / height, 0.5f);
        return MakePolygon(frame, {{x, 0}, {1 - x, 0}, {1, y}, {1, 1 - y}, {1 - x, 1}, {x, 1}, {0, 1 - y}, {0, y}});
    }
    if (name == "pentagon"sv)
    {
        return MakePolygon(frame, {{0.5f, 0}, {1, 0.382f}, {0.809f, 1}, {0.191f, 1}, {0, 0.382f}});
    }
    if (name == "homePlate"sv || name == "chevron"sv)
    {
        const float tip = std::min(number("adj"sv, 0.5f) * shorter / width, 1.0f);
        return name == "chevron"sv
                   ? MakePolygon(frame, {{0, 0}, {1 - tip, 0}, {1, 0.5f}, {1 - tip, 1}, {0, 1}, {tip, 0.5f}})
                   : MakePolygon(frame, {{0, 0}, {1 - tip, 0}, {1, 0.5f}, {1 - tip, 1}, {0, 1}});
    }
    if (name == "rightArrow"sv || name == "leftArrow"sv || name == "leftRightArrow"sv)
    {
        const float shaft = std::clamp((1 - number("adj1"sv, 0.5f)) / 2, 0.0f, 0.5f);
        const float tip = std::min(number("adj2"sv, 0.5f) * shorter / width, 1.0f);
        const float edge = 1 - shaft;
        return name == "rightArrow"sv ? MakePolygon(frame, {{0, shaft},
                                                            {1 - tip, shaft},
                                                            {1 - tip, 0},
                                                            {1, 0.5f},
                                                            {1 - tip, 1},
                                                            {1 - tip, edge},
                                                            {0, edge}})
               : name == "leftArrow"sv
                   ? MakePolygon(frame,
                                 {{1, shaft}, {tip, shaft}, {tip, 0}, {0, 0.5f}, {tip, 1}, {tip, edge}, {1, edge}})
                   : MakePolygon(frame, {{0, 0.5f},
                                         {tip, 0},
                                         {tip, shaft},
                                         {1 - tip, shaft},
                                         {1 - tip, 0},
                                         {1, 0.5f},
                                         {1 - tip, 1},
                                         {1 - tip, edge},
                                         {tip, edge},
                                         {tip, 1}});
    }
    if (name == "downArrow"sv || name == "upArrow"sv || name == "upDownArrow"sv)
    {
        const float shaft = std::clamp((1 - number("adj1"sv, 0.5f)) / 2, 0.0f, 0.5f);
        const float tip = std::min(number("adj2"sv, 0.5f) * shorter / height, 1.0f);
        const float edge = 1 - shaft;
        return name == "downArrow"sv ? MakePolygon(frame, {{shaft, 0},
                                                           {edge, 0},
                                                           {edge, 1 - tip},
                                                           {1, 1 - tip},
                                                           {0.5f, 1},
                                                           {0, 1 - tip},
                                                           {shaft, 1 - tip}})
               : name == "upArrow"sv
                   ? MakePolygon(frame,
                                 {{0.5f, 0}, {1, tip}, {edge, tip}, {edge, 1}, {shaft, 1}, {shaft, tip}, {0, tip}})
                   : MakePolygon(frame, {{0.5f, 0},
                                         {1, tip},
                                         {edge, tip},
                                         {edge, 1 - tip},
                                         {1, 1 - tip},
                                         {0.5f, 1},
                                         {0, 1 - tip},
                                         {shaft, 1 - tip},
                                         {shaft, tip},
                                         {0, tip}});
    }
    if (name.starts_with("star"sv))
    {
        const auto points = static_cast<int>(lc::ToNumber(name.substr(4), 5));
        const float inside = number("adj"sv, points == 5 ? 0.19098f : points == 4 ? 0.125f : 0.375f);
        return MakeStar(frame, std::clamp(points, 3, 64), std::clamp(inside, 0.0f, 0.5f));
    }
    if (name == "plus"sv || name == "mathPlus"sv)
    {
        const float x = name == "plus"sv ? std::min(number("adj"sv, 0.25f) * shorter / width, 0.5f) : 0.38f;
        const float y = name == "plus"sv ? std::min(number("adj"sv, 0.25f) * shorter / height, 0.5f) : 0.38f;
        return MakePolygon(frame, {{x, 0},
                                   {1 - x, 0},
                                   {1 - x, y},
                                   {1, y},
                                   {1, 1 - y},
                                   {1 - x, 1 - y},
                                   {1 - x, 1},
                                   {x, 1},
                                   {x, 1 - y},
                                   {0, 1 - y},
                                   {0, y},
                                   {x, y}});
    }
    if (name == "donut"sv)
    {
        const float ring = shorter * std::clamp(number("adj"sv, 0.25f), 0.0f, 0.5f);
        Outline outline = MakeEllipse(frame);
        const Outline inside = MakeEllipse({left + ring, top + ring, right - ring, bottom - ring});
        outline.steps.insert(outline.steps.end(), inside.steps.begin(), inside.steps.end());
        outline.places.insert(outline.places.end(), inside.places.begin(), inside.places.end());
        return outline;
    }
    if (name == "flowChartDocument"sv)
    {
        Outline outline;
        outline.MoveTo(left, top);
        outline.LineTo(right, top);
        outline.LineTo(right, bottom - 0.2f * height);
        outline.CurveTo({left + width / 2, bottom - 0.2f * height}, {left + width / 2, bottom + 0.1f * height},
                        {left, bottom - 0.06f * height});
        outline.Close();
        return outline;
    }
    if (name == "can"sv || name == "flowChartMagneticDisk"sv)
    {
        const float lid = height * 0.12f;
        Outline outline;
        outline.MoveTo(left, top + lid);
        AddArc(outline, {(left + right) / 2, top + lid}, width / 2, lid, kPi, kPi, false);
        AddArc(outline, {(left + right) / 2, bottom - lid}, width / 2, lid, 0, kPi, false);
        outline.Close();
        return outline;
    }
    return Outline::Around(frame);
}

// A drawing that somebody has made by hand
Outline ReadOutline(const Xml& paths, const Frame& frame)
{
    Outline outline;
    for (const Xml& path : paths.Items())
    {
        const float wide = lc::ToNumber(path["w"]);
        const float high = lc::ToNumber(path["h"]);
        const float scaleX = wide > 0 ? frame.Width() / wide : FromUnits("1");
        const float scaleY = high > 0 ? frame.Height() / high : FromUnits("1");
        D2D1_POINT_2F now{};
        for (const Xml& step : path.Items())
        {
            std::vector<D2D1_POINT_2F> points;
            for (const Xml& point : step.Items())
            {
                points.push_back(
                    {frame.left + scaleX * lc::ToNumber(point["x"]), frame.top + scaleY * lc::ToNumber(point["y"])});
            }
            const std::string_view name = step.Name();
            if (name == "close"sv)
            {
                outline.Close();
            }
            else if (name == "moveTo"sv && !points.empty())
            {
                outline.MoveTo(points[0].x, points[0].y);
            }
            else if (name == "lnTo"sv && !points.empty())
            {
                outline.LineTo(points[0].x, points[0].y);
            }
            else if (name == "cubicBezTo"sv && points.size() == 3)
            {
                outline.CurveTo(points[0], points[1], points[2]);
            }
            else if (name == "quadBezTo"sv && points.size() == 2)
            {
                const auto between = [&](D2D1_POINT_2F from) {
                    return D2D1_POINT_2F{from.x + (points[0].x - from.x) * 2 / 3,
                                         from.y + (points[0].y - from.y) * 2 / 3};
                };
                outline.CurveTo(between(now), between(points[1]), points[1]);
            }
            else if (name == "arcTo"sv)
            {
                constexpr float kDegrees = kPi / 180 / 60'000;
                const float width = scaleX * lc::ToNumber(step["wR"]);
                const float height = scaleY * lc::ToNumber(step["hR"]);
                const float begin = lc::ToNumber(step["stAng"]) * kDegrees;
                const float sweep = std::clamp(lc::ToNumber(step["swAng"]) * kDegrees, -2 * kPi, 2 * kPi);
                const D2D1_POINT_2F middle = {now.x - width * std::cos(begin), now.y - height * std::sin(begin)};
                AddArc(outline, middle, width, height, begin, sweep, outline.steps.empty());
            }
            now = outline.places.empty() ? now : outline.places.back();
        }
    }
    return outline;
}

} // namespace

// --- Colours and fonts
// -------------------------------------------------------------------------------------------------

Theme::Theme(Part part) : m_part(std::make_shared<const Part>(std::move(part)))
{
    for (const Xml& color : m_part->Root().Find("themeElements").Find("clrScheme").Items())
    {
        m_colors.emplace(color.Name(), ReadColor(color, *this));
    }
    for (const auto& [name, meaning] :
         {std::pair("tx1", "dk1"), std::pair("tx2", "dk2"), std::pair("bg1", "lt1"), std::pair("bg2", "lt2")})
    {
        m_names.emplace(name, meaning);
    }
}

void Theme::CallColors(const Xml& names)
{
    for (const Xml::Attribute& name : names.Attributes())
    {
        m_names.insert_or_assign(std::string(name.name), std::string(name.value));
    }
}

uint32_t Theme::ColorOf(std::string_view name) const noexcept
{
    const auto renamed = m_names.find(name);
    const auto found = m_colors.find(renamed != m_names.end() ? std::string_view(renamed->second) : name);
    return found != m_colors.end() ? found->second : name == "lt1"sv || name == "bg1"sv ? 0xffffffff : 0xff000000;
}

std::wstring Theme::Font(bool isForTitles, bool isEastern) const
{
    if (IsNothing())
    {
        return isEastern ? L"" : L"Times New Roman";
    }
    const Xml& fonts = m_part->Root().Find("themeElements").Find("fontScheme");
    return FromXml(fonts.Find(isForTitles ? "majorFont" : "minorFont").Find(isEastern ? "ea" : "latin")["typeface"]);
}

const Xml& Theme::Style(std::string_view list, size_t number) const noexcept
{
    static const Xml kNothing;
    const Xml& styles = IsNothing() ? kNothing : m_part->Root().Find("themeElements").Find("fmtScheme").Find(list);
    return number > 0 && number <= styles.Items().size() ? styles.Items()[number - 1] : kNothing;
}

float FromUnits(std::string_view text) noexcept
{
    return ToNumber(text) / 12'700;
}

// The element itself is the description. 0 if it is something else.
static uint32_t ReadColorItem(const Xml& described, const Theme& theme, uint32_t own)
{
    const std::string_view name = described.Name();
    const std::string_view value = described["val"];
    uint32_t color = 0;
    if (name == "srgbClr"sv)
    {
        color = ToColor(value);
    }
    else if (name == "schemeClr"sv)
    {
        color = value == "phClr"sv ? own : theme.ColorOf(value);
    }
    else if (name == "sysClr"sv)
    {
        color = ToColor(described["lastClr"]);
        color = color != 0 ? color : value == "window"sv ? 0xffffffff : 0xff000000;
    }
    else if (name == "prstClr"sv)
    {
        color = ColorByName(value);
    }
    else if (name == "scrgbClr"sv)
    {
        color = ToNumber(
            {FromLight(Share(described["r"])), FromLight(Share(described["g"])), FromLight(Share(described["b"]))}, 1);
    }
    else if (name == "hslClr"sv)
    {
        color = ToNumber(
            ToRgb({lc::ToNumber(described["hue"]) / 3'600'000, Share(described["sat"]), Share(described["lum"])}), 1);
    }
    else
    {
        return 0;
    }

    float opacity = static_cast<float>(color >> 24) / 255;
    Rgb rgb = {static_cast<float>(color >> 16 & 255) / 255, static_cast<float>(color >> 8 & 255) / 255,
               static_cast<float>(color & 255) / 255};
    for (const Xml& change : described.Items())
    {
        const std::string_view kind = change.Name();
        const float share = Share(change["val"]);
        Hue hue = ToHue(rgb);
        if (kind == "alpha"sv)
        {
            opacity = share;
        }
        else if (kind == "lumMod"sv || kind == "lumOff"sv || kind == "satMod"sv || kind == "satOff"sv)
        {
            float& changed = kind.starts_with("lum"sv) ? hue.lightness : hue.saturation;
            changed = std::clamp(kind.ends_with("Mod"sv) ? changed * share : changed + share, 0.0f, 1.0f);
            rgb = ToRgb(hue);
        }
        else if (kind == "tint"sv || kind == "shade"sv)
        {
            std::ranges::transform(rgb, rgb.begin(), [&](float channel) {
                return FromLight(ToLight(channel) * share + (kind == "tint"sv ? 1 - share : 0));
            });
        }
    }
    return ToNumber(rgb, opacity);
}

uint32_t ReadColor(const Xml& element, const Theme& theme, uint32_t own)
{
    for (const Xml& item : element.Items())
    {
        if (const uint32_t color = ReadColorItem(item, theme, own))
        {
            return color;
        }
    }
    return 0;
}

// --- Areas and lines
// ---------------------------------------------------------------------------------------------------

std::shared_ptr<const Picture> LoadPicture(const ZipFile& archive, const std::string& name) noexcept
{
    try
    {
        constexpr int kEnough = 1600;
        const ZipFile::Entry* const entry = name.empty() ? nullptr : archive.Find(name);
        if (!entry)
        {
            return nullptr;
        }
        const std::vector<uint8_t> file = archive.Extract(*entry);
        return std::make_shared<const Picture>(IsMetafile(file) ? DrawMetafile(file, kEnough)
                                                                : OpenPicture(file)->Decode(kEnough));
    }
    CATCH_LOG(); // The others are still there.
    return nullptr;
}

// A picture with everything that has to be changed in it
static std::shared_ptr<const Picture> LoadChanged(const Xml& blip, const Artist& artist, uint32_t own = 0)
{
    std::shared_ptr<const Picture> loaded = LoadPicture(artist.archive, artist.part.FileOf(blip));
    const auto isKnown = [](const Xml& change) {
        constexpr std::string_view kNames[] = {"duotone", "grayscl", "lum", "alphaModFix", "clrChange"};
        return std::ranges::find(kNames, change.Name()) != std::end(kNames);
    };
    if (!loaded || std::ranges::none_of(blip.Items(), isKnown))
    {
        return loaded;
    }
    Picture picture = *loaded;
    if (!picture.hasAlpha)
    {
        for (size_t i = 3; i < picture.pixels.size(); i += 4)
        {
            picture.pixels[i] = 255;
        }
        picture.hasAlpha = true;
    }
    for (const Xml& change : blip.Items())
    {
        const std::string_view name = change.Name();
        const std::vector<Xml>& colors = change.Items();
        // The two colours that replace black and white
        std::array<uint32_t, 2> ends = {0xff000000, 0xffffffff};
        if (name == "duotone"sv && colors.size() >= 2)
        {
            ends = {ReadColorItem(colors[0], artist.theme, own), ReadColorItem(colors[1], artist.theme, own)};
        }
        const bool isMapped = name == "duotone"sv || name == "grayscl"sv;
        const float bright = Share(change["bright"]);
        const float contrast = 1 + Share(change["contrast"]);
        const float opacity = name == "alphaModFix"sv ? Share(change["amt"], 100'000) : 1;
        const uint32_t removed = name == "clrChange"sv ? ReadColor(change.Find("clrFrom"), artist.theme) & 0xffffff : 0;
        for (size_t i = 0; i < picture.pixels.size(); i += 4)
        {
            uint8_t* const pixel = &picture.pixels[i];
            if (isMapped)
            {
                const float light = (0.114f * pixel[0] + 0.587f * pixel[1] + 0.299f * pixel[2]) / 255;
                for (int channel = 0; channel < 3; ++channel)
                {
                    const auto first = static_cast<float>(ends[0] >> 8 * channel & 255);
                    const auto last = static_cast<float>(ends[1] >> 8 * channel & 255);
                    pixel[channel] = static_cast<uint8_t>(first + (last - first) * light + 0.5f);
                }
            }
            else if (name == "lum"sv)
            {
                for (int channel = 0; channel < 3; ++channel)
                {
                    const float value = (static_cast<float>(pixel[channel]) / 255 - 0.5f) * contrast + 0.5f + bright;
                    pixel[channel] = static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255 + 0.5f);
                }
            }
            else if (name == "clrChange"sv)
            {
                const uint32_t color =
                    pixel[0] | static_cast<uint32_t>(pixel[1]) << 8 | static_cast<uint32_t>(pixel[2]) << 16;
                pixel[3] = color == removed ? uint8_t{0} : pixel[3];
            }
            pixel[3] = static_cast<uint8_t>(static_cast<float>(pixel[3]) * std::clamp(opacity, 0.0f, 1.0f) + 0.5f);
        }
    }
    return std::make_shared<const Picture>(std::move(picture));
}

std::optional<Paint> ReadFill(const Xml& fill, const Artist& artist, uint32_t own)
{
    const std::string_view name = fill.Name();
    if (name == "noFill"sv)
    {
        return Paint();
    }
    if (name == "solidFill"sv)
    {
        return Paint{.color = ReadColor(fill, artist.theme, own)};
    }
    if (name == "pattFill"sv)
    {
        return Paint{.color = ReadColor(fill.Find("bgClr"), artist.theme, own)};
    }
    if (name == "blipFill"sv)
    {
        return Paint{.picture = LoadChanged(fill.Find("blip"), artist, own)};
    }
    if (name != "gradFill"sv)
    {
        return std::nullopt;
    }
    Paint paint;
    for (const Xml& stop : fill.Find("gsLst").Items())
    {
        paint.stops.push_back({Share(stop["pos"]), ReadColor(stop, artist.theme, own)});
    }
    const Xml& path = fill.Find("path");
    paint.angle = lc::ToNumber(fill.Find("lin")["ang"]) / 60'000;
    paint.isRound = !path.IsNothing();
    std::ranges::stable_sort(paint.stops, {}, &Paint::Stop::place);
    return paint;
}

std::optional<Paint> ReadPaint(const Xml& element, const Artist& artist, uint32_t own)
{
    for (const Xml& item : element.Items())
    {
        if (std::optional<Paint> paint = ReadFill(item, artist, own))
        {
            return paint;
        }
    }
    return std::nullopt;
}

std::optional<Paint> ReadPaintOfTheme(const Xml& reference, const Artist& artist)
{
    constexpr size_t kForPaper = 1000; // From this number on, they are for the paper.
    const auto number = static_cast<size_t>(std::max(lc::ToNumber(reference["idx"]), 0.0f));
    if (number == 0 || number == kForPaper || artist.theme.IsNothing())
    {
        return std::nullopt;
    }
    const uint32_t color = ReadColor(reference, artist.theme);
    const bool isForPaper = number > kForPaper;
    const Xml& fill =
        artist.theme.Style(isForPaper ? "bgFillStyleLst" : "fillStyleLst", isForPaper ? number - kForPaper : number);
    const std::optional<Paint> paint = ReadFill(fill, {artist.archive, artist.theme.Where(), artist.theme}, color);
    return paint ? paint : Paint{.color = color};
}

std::optional<Pen> ReadPen(const Xml& line, const Artist& artist, uint32_t own)
{
    if (line.IsNothing())
    {
        return std::nullopt;
    }
    const std::optional<Paint> paint = ReadPaint(line, artist, own);
    if (!paint && line["w"].empty())
    {
        return std::nullopt;
    }
    const std::string_view dashes = line.Find("prstDash")["val"];
    const auto isArrow = [&](const char* name) {
        const std::string_view kind = line.Find(name)["type"];
        return !kind.empty() && kind != "none"sv;
    };
    constexpr float kUsual = 0.75f;
    const uint32_t color = !paint ? own : paint->stops.empty() ? paint->color : paint->stops[0].color;
    return Pen{.color = color,
               .width = line["w"].empty() ? kUsual : FromUnits(line["w"]),
               .dashes = dashes.empty() || dashes == "solid"sv ? Pen::Dashes::None
                         : dashes.find("ot"sv) != dashes.npos && dashes.find("ash"sv) == dashes.npos
                             ? Pen::Dashes::Dots
                             : Pen::Dashes::Dashes,
               .hasFirstArrow = isArrow("headEnd"),
               .hasLastArrow = isArrow("tailEnd")};
}

Shape ReadShape(const Xml& properties, const Xml& style, const Artist& artist, const Frame& frame)
{
    Shape shape;
    const Xml& named = properties.Find("prstGeom");
    const Xml& drawn = properties.Find("custGeom");
    if (!drawn.IsNothing())
    {
        shape.outline = ReadOutline(drawn.Find("pathLst"), frame);
    }
    else
    {
        std::map<std::string_view, float> numbers;
        for (const Xml& number : named.Find("avLst").Items())
        {
            const std::string_view formula = number["fmla"];
            numbers[number["name"]] =
                Share(formula.substr(std::min(formula.find_first_of("-0123456789"), formula.size())));
        }
        shape.outline = MakeNamed(named["prst"], frame, numbers, shape.isOpen);
    }

    // What the shape does not say itself is written in its style, and the theme knows what that means.
    const auto numberOf = [&](const Xml& reference) {
        return static_cast<size_t>(std::max(lc::ToNumber(reference["idx"]), 0.0f));
    };
    const Xml& line = style.Find("lnRef");
    std::optional<Paint> paint = ReadPaint(properties, artist);
    paint = paint ? paint : ReadPaintOfTheme(style.Find("fillRef"), artist);
    shape.paint = shape.isOpen ? Paint() : paint.value_or(Paint());
    std::optional<Pen> usual;
    if (numberOf(line) > 0)
    {
        const uint32_t color = ReadColor(line, artist.theme);
        usual = ReadPen(artist.theme.Style("lnStyleLst", numberOf(line)), artist, color);
        usual = usual ? usual : Pen{.color = color, .width = 0.75f};
    }
    std::optional<Pen> pen = ReadPen(properties.Find("ln"), artist, usual ? usual->color : 0);
    if (pen && usual && properties.Find("ln")["w"].empty())
    {
        pen->width = usual->width;
    }
    shape.pen = pen ? *pen : usual.value_or(Pen());
    return shape;
}

// --- Pictures
// ------------------------------------------------------------------------------------------------------------

void DrawPicture(PrintedPage& page, const Xml& picture, const Artist& artist, const Frame& frame)
{
    const Xml& fill = picture.Find("blipFill");
    const Xml& properties = picture.Find("spPr");
    const Xml& cut = fill.Find("srcRect");
    const Frame part = {Share(cut["l"]), Share(cut["t"]), 1 - Share(cut["r"]), 1 - Share(cut["b"])};
    const std::shared_ptr<const Picture> pixels = LoadChanged(fill.Find("blip"), artist);
    Shape shape = ReadShape(properties, picture.Find("style"), artist, frame);
    page.Fill(shape.outline, shape.paint, frame);
    const std::string_view name = properties.Find("prstGeom")["prst"];
    const bool isWhole = part.Width() > 0 && part.Height() > 0;
    if (pixels && !name.empty() && name != "rect"sv && cut.Attributes().empty())
    {
        page.Fill(shape.outline, Paint{.picture = pixels}, frame);
    }
    else if (pixels)
    {
        page.DrawPicture(pixels, frame, isWhole ? part : Frame{0, 0, 1, 1});
    }
    page.Draw(std::move(shape.outline), shape.pen);
}

PrintedPage::Matrix TurnAround(const Xml& place, const Frame& frame, const PrintedPage::Matrix& outside)
{
    const D2D1_POINT_2F middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
    const auto isOn = [&](const char* name) { return place[name] == "1"sv || place[name] == "true"sv; };
    const float x = isOn("flipH") ? -1.0f : 1.0f;
    const float y = isOn("flipV") ? -1.0f : 1.0f;
    return D2D1::Matrix3x2F::Scale(x, y, middle) * D2D1::Matrix3x2F::Rotation(ToNumber(place["rot"]) / 60'000, middle) *
           *D2D1::Matrix3x2F::ReinterpretBaseType(&outside);
}

} // namespace lc
