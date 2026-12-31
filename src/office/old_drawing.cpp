#include "pch.h"

#include "office/old_drawing.h"
#include "image/open_picture.h"
#include "office/bytes.h"
#include "office/format.h"
#include "office/metafile.h"
#include "office/outlines.h"

#include <cmath>
#include <numbers>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <zlib.h>

namespace lc
{
namespace
{

constexpr int kDeepest = 20;

enum Kind : uint16_t
{
    kPictures = 0xf001,
    kGroup = 0xf003,
    kShape = 0xf004,
    kPictureEntry = 0xf007,
    kGroupFrame = 0xf009,
    kShapeNumber = 0xf00a,
    kLook = 0xf00b,
    kPlaceInGroup = 0xf00f,
    kPlaceInTable = 0xf010,
    kFirstPicture = 0xf01a,
    kLastPicture = 0xf02a,
    kSecondLook = 0xf121,
    kThirdLook = 0xf122,
};

// --- Pictures -------------------------------------------------------------------------------------------------------

std::vector<uint8_t> Unpack(Bytes packed, size_t length)
{
    constexpr size_t kLargest = 64 * 1024 * 1024;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length == 0 || length > kLargest);
    std::vector<uint8_t> data(length);
    auto size = static_cast<uLongf>(length);
    const int result = uncompress(data.data(), &size, packed.data(), static_cast<uLong>(packed.size()));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, result != Z_OK && result != Z_BUF_ERROR);
    data.resize(size);
    return data;
}

template <typename Number>
void Append(std::vector<uint8_t>& data, Number number)
{
    const auto* const bytes = reinterpret_cast<const uint8_t*>(&number);
    data.insert(data.end(), bytes, bytes + sizeof(number));
}

// Old metafiles do not say what they are, because the record does.
std::vector<uint8_t> AddMetafileHeader(const std::vector<uint8_t>& drawing, uint32_t width, uint32_t height)
{
    constexpr uint32_t kUnitsPerTwip = 635;
    constexpr uint32_t kMost = 32'000;
    const uint32_t longer = std::max({width, height, 1u});
    const uint32_t shrink = std::max(kUnitsPerTwip, longer / kMost + 1);
    std::vector<uint8_t> file;
    Append(file, uint32_t{0x9ac6cdd7});
    Append(file, uint16_t{0});
    Append(file, uint32_t{0}); // it begins at 0, 0
    Append(file, static_cast<uint16_t>(std::max(width / shrink, 1u)));
    Append(file, static_cast<uint16_t>(std::max(height / shrink, 1u)));
    Append(file, uint16_t{1440});
    Append(file, uint32_t{0});
    Append(file, uint16_t{0});
    file.insert(file.end(), drawing.begin(), drawing.end());
    return file;
}

std::shared_ptr<const Picture> Open(const OldRecord& record)
{
    constexpr int kEnough = 1600;
    constexpr uint16_t kNewMetafile = 0xf01a;
    constexpr uint16_t kOldMetafile = 0xf01b;
    constexpr uint16_t kMacDrawing = 0xf01c;
    constexpr uint16_t kBitmap = 0xf01f;
    // One or two checksums are in front of it.
    const size_t checksums = (record.instance & 1) != 0 ? 32 : 16;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, record.data.size() <= checksums + 34 || record.kind == kMacDrawing);
    const Bytes data = record.data.subspan(checksums);
    if (record.kind == kNewMetafile || record.kind == kOldMetafile)
    {
        constexpr size_t kHeader = 34;
        constexpr uint8_t kIsPacked = 0;
        const Bytes content = data.subspan(kHeader);
        std::vector<uint8_t> drawing = data[32] == kIsPacked ? Unpack(content, AV_RL32(data.data()))
                                                             : std::vector<uint8_t>(content.begin(), content.end());
        drawing = record.kind == kOldMetafile ? AddMetafileHeader(drawing, AV_RL32(&data[20]), AV_RL32(&data[24]))
                                              : std::move(drawing);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !IsMetafile(drawing));
        return std::make_shared<const Picture>(DrawMetafile(drawing, kEnough));
    }
    const Bytes content = data.subspan(1);
    const std::vector<uint8_t> file =
        record.kind == kBitmap ? AddBitmapHeader(content) : std::vector<uint8_t>(content.begin(), content.end());
    return std::make_shared<const Picture>(OpenPicture(file)->Decode(kEnough));
}

std::shared_ptr<const Picture> Find(Bytes records, int depth)
{
    for (const OldRecord& record : ReadOldRecords(depth > kDeepest ? Bytes() : records))
    {
        std::shared_ptr<const Picture> found;
        if (record.kind >= kFirstPicture && record.kind <= kLastPicture)
        {
            return Open(record);
        }
        if (record.kind == kPictureEntry)
        {
            constexpr size_t kHeader = 36;
            const size_t name = record.data.size() > kHeader ? record.data[33] : 0;
            found = Find(record.data.subspan(std::min(kHeader + name, record.data.size())), depth + 1);
        }
        else if (record.isContainer)
        {
            found = Find(record.data, depth + 1);
        }
        if (found)
        {
            return found;
        }
    }
    return nullptr;
}

// --- Outlines -------------------------------------------------------------------------------------------------------

// The numbers of the shapes that newer versions call by a name
std::string_view NameOf(int kind) noexcept
{
    constexpr std::string_view kNames[] = {
        "", // drawn by hand
        "rect",
        "roundRect",
        "ellipse",
        "diamond",
        "triangle",
        "rtTriangle",
        "parallelogram",
        "trapezoid",
        "hexagon",
        "octagon",
        "plus",
        "star5",
        "rightArrow",
        "rightArrow", // a thick one
        "homePlate",
        "cube",
        "wedgeRoundRectCallout",
        "star16",
        "arc",
        "line", // 20
        "plaque",
        "can",
        "donut",
        "",
        "",
        "",
        "",
        "",
        "",
        "", // 30
        "",
        "straightConnector1",
        "bentConnector2",
        "bentConnector3",
        "bentConnector4",
        "bentConnector5",
        "curvedConnector2",
        "curvedConnector3",
        "curvedConnector4",
        "curvedConnector5", // 40
        "borderCallout1",
        "borderCallout2",
        "borderCallout3",
        "borderCallout1",
        "borderCallout2",
        "borderCallout3",
        "borderCallout1",
        "borderCallout2",
        "borderCallout3",
        "borderCallout1", // 50
        "borderCallout2",
        "borderCallout3",
        "ribbon",
        "ribbon2",
        "chevron",
        "pentagon",
        "noSmoking",
        "star8",
        "star16",
        "star32", // 60
        "wedgeRectCallout",
        "wedgeRoundRectCallout",
        "wedgeEllipseCallout",
        "wave",
        "foldedCorner",
        "leftArrow",
        "downArrow",
        "upArrow",
        "leftRightArrow",
        "upDownArrow", // 70
        "irregularSeal1",
        "irregularSeal2",
        "lightningBolt",
        "heart",
        "rect", // around a picture
        "quadArrow",
        "leftArrowCallout",
        "rightArrowCallout",
        "upArrowCallout",
        "downArrowCallout", // 80
        "leftRightArrowCallout",
        "upDownArrowCallout",
        "quadArrowCallout",
        "bevel",
        "leftBracket",
        "rightBracket",
        "leftBrace",
        "rightBrace",
        "leftUpArrow",
        "bentUpArrow", // 90
        "bentArrow",
        "star24",
        "stripedRightArrow",
        "notchedRightArrow",
        "blockArc",
        "smileyFace",
        "verticalScroll",
        "horizontalScroll",
        "circularArrow",
        "circularArrow", // 100
        "uturnArrow",
        "curvedRightArrow",
        "curvedLeftArrow",
        "curvedUpArrow",
        "curvedDownArrow",
        "cloudCallout",
        "ellipseRibbon",
        "ellipseRibbon2",
        "flowChartProcess",
        "flowChartDecision", // 110
        "flowChartInputOutput",
        "flowChartPredefinedProcess",
        "flowChartInternalStorage",
        "flowChartDocument",
        "flowChartMultidocument",
        "flowChartTerminator",
        "flowChartPreparation",
        "flowChartManualInput",
        "flowChartManualOperation",
        "flowChartConnector", // 120
        "flowChartPunchedCard",
        "flowChartPunchedTape",
        "flowChartSummingJunction",
        "flowChartOr",
        "flowChartCollate",
        "flowChartSort",
        "flowChartExtract",
        "flowChartMerge",
        "flowChartOfflineStorage",
        "flowChartOnlineStorage", // 130
        "flowChartMagneticTape",
        "flowChartMagneticDisk",
        "flowChartMagneticDrum",
        "flowChartDisplay",
        "flowChartDelay",
    };
    constexpr std::pair<int, std::string_view> kOthers[] = {
        {176, "flowChartAlternateProcess"},
        {177, "flowChartOffpageConnector"},
        {182, "quadArrow"},
        {183, "sun"},
        {184, "moon"},
        {185, "bracketPair"},
        {186, "bracePair"},
        {187, "star4"},
        {188, "doubleWave"},
    };
    const auto other = std::ranges::find(kOthers, kind, &std::pair<int, std::string_view>::first);
    // Buttons, which begin at 189, and fields for letters are rectangles.
    return other != std::end(kOthers)                    ? other->second
           : kind >= 0 && kind < std::ssize(kNames)      ? kNames[kind]
           : kind >= 178 && kind <= 181                  ? std::string_view("borderCallout1")
           : (kind >= 189 && kind <= 200) || kind == 202 ? std::string_view("rect")
                                                         : std::string_view();
}

constexpr bool IsWordArt(int kind) noexcept
{
    return (kind >= 24 && kind <= 31) || (kind >= 136 && kind <= 175);
}

// Newer versions measure most numbers in shares of the shorter side. The old ones are places in a square with sides of
// 21600, which is stretched.
std::map<std::string_view, float> ReadNumbers(const OldShape& shape, std::string_view name, const Frame& frame)
{
    const float width = std::max(frame.Width(), 0.01f);
    const float height = std::max(frame.Height(), 0.01f);
    const float x = width / std::min(width, height);
    const float y = height / std::min(width, height);
    const auto at = [&](int which, float usual) {
        const auto found = shape.values.find(OldShape::kFirstNumber + which);
        const float place =
            found != shape.values.end() ? static_cast<float>(static_cast<int32_t>(found->second)) : usual;
        return place / 21'600;
    };
    if (name == "parallelogram" || name == "trapezoid" || name == "hexagon")
    {
        return {{"adj", at(0, 5400) * x}};
    }
    if (name == "homePlate" || name == "chevron")
    {
        return {{"adj", (1 - at(0, 16'200)) * x}};
    }
    if (name == "can" || name == "leftBracket" || name == "rightBracket")
    {
        return {{"adj", at(0, name == "can" ? 5400.0f : 1800.0f) * y}};
    }
    if (name == "leftBrace" || name == "rightBrace")
    {
        return {{"adj1", at(0, 1800) * y}, {"adj2", at(1, 10'800)}};
    }
    if (name == "foldedCorner")
    {
        return {{"adj", 1 - at(0, 18'900)}};
    }
    if (name == "rightArrow" || name == "notchedRightArrow" || name == "stripedRightArrow")
    {
        return {{"adj1", 1 - 2 * at(1, 5400)}, {"adj2", (1 - at(0, 16'200)) * x}};
    }
    if (name == "leftArrow" || name == "leftRightArrow")
    {
        return {{"adj1", 1 - 2 * at(1, 5400)}, {"adj2", at(0, name == "leftArrow" ? 5400.0f : 4320.0f) * x}};
    }
    if (name == "downArrow")
    {
        return {{"adj1", 1 - 2 * at(1, 5400)}, {"adj2", (1 - at(0, 16'200)) * y}};
    }
    if (name == "upArrow")
    {
        return {{"adj1", 1 - 2 * at(1, 5400)}, {"adj2", at(0, 5400) * y}};
    }
    if (name == "upDownArrow")
    {
        return {{"adj1", 1 - 2 * at(0, 5400)}, {"adj2", at(1, 4320) * y}};
    }
    if (name == "quadArrow")
    {
        return {{"adj1", 1 - 2 * at(1, 8640)}, {"adj2", 0.5f - at(0, 6480)}, {"adj3", at(2, 4320)}};
    }
    if (name == "rightArrowCallout" || name == "leftArrowCallout")
    {
        const bool isRight = name == "rightArrowCallout";
        const float box = at(0, isRight ? 14'400.0f : 7200.0f);
        const float tip = at(2, isRight ? 18'000.0f : 3600.0f);
        return {{"adj1", (1 - 2 * at(3, 8100)) * y},
                {"adj2", (0.5f - at(1, 5400)) * y},
                {"adj3", (isRight ? 1 - tip : tip) * x},
                {"adj4", isRight ? box : 1 - box}};
    }
    if (name == "downArrowCallout" || name == "upArrowCallout")
    {
        const bool isDown = name == "downArrowCallout";
        const float box = at(0, isDown ? 14'400.0f : 7200.0f);
        const float tip = at(2, isDown ? 18'000.0f : 3600.0f);
        return {{"adj1", (1 - 2 * at(3, 8100)) * x},
                {"adj2", (0.5f - at(1, 5400)) * x},
                {"adj3", (isDown ? 1 - tip : tip) * y},
                {"adj4", isDown ? box : 1 - box}};
    }
    if (name == "bentUpArrow")
    {
        const float head = at(0, 9257);
        return {{"adj1", 2 * (at(1, 18'514) - (1 + head) / 2) * x},
                {"adj2", (1 - head) / 2 * x},
                {"adj3", at(2, 7200) * y}};
    }
    if (name.starts_with("star") && name != "star5")
    {
        return {{"adj", 0.5f - at(0, name == "star4" ? 8100.0f : name == "star8" ? 2538.0f : 2700.0f)}};
    }
    if (name.starts_with("wedge") || name == "cloudCallout")
    {
        // The place of the tip, measured from the middle
        return {{"adj1", at(0, 1350) - 0.5f}, {"adj2", at(1, 25'920) - 0.5f}};
    }
    if (name.starts_with("borderCallout"))
    {
        // The line is written from its end.
        static constexpr std::string_view kKeys[] = {"adj1", "adj2", "adj3", "adj4", "adj5", "adj6", "adj7", "adj8"};
        const int points = name.back() - '0' + 1;
        std::map<std::string_view, float> numbers;
        for (int i = 0; i < points; ++i)
        {
            const int place = 2 * (points - 1 - i);
            const bool isFirst = i == 0;
            numbers[kKeys[2 * i]] = at(place + 1, isFirst ? 4050.0f : 24'300.0f);
            numbers[kKeys[2 * i + 1]] = at(place, isFirst ? -1800.0f : -8280.0f);
        }
        return numbers;
    }
    if (name == "blockArc")
    {
        // An angle, whose other end is as far from the top, and the radius inside
        const auto given = shape.values.find(OldShape::kFirstNumber);
        const float angle =
            given != shape.values.end() ? static_cast<float>(static_cast<int32_t>(given->second)) / 65'536 : 180.0f;
        constexpr float kUnits = 60'000.0f / 100'000;
        return {{"adj1", angle * kUnits}, {"adj2", (180 - angle) * kUnits}, {"adj3", 0.5f - at(1, 5400)}};
    }
    std::map<std::string_view, float> numbers;
    static constexpr std::string_view kKeys[] = {"adj1", "adj2", "adj3"};
    for (int i = 0; i < 3; ++i)
    {
        if (shape.values.contains(OldShape::kFirstNumber + i))
        {
            numbers[kKeys[i]] = at(i, 0);
        }
    }
    if (const auto first = numbers.find("adj1"); first != numbers.end())
    {
        numbers["adj"] = first->second;
    }
    return numbers;
}

// Lists begin with the number of their entries, and say how long each of them is.
struct OldList
{
    // The shape has to stay.
    OldList(const OldShape& shape, int value)
    {
        constexpr size_t kHeader = 6;
        const auto found = shape.lists.find(value);
        const Bytes list = found != shape.lists.end() ? Bytes(found->second) : Bytes();
        if (list.size() > kHeader)
        {
            // Places are two numbers with 2 bytes instead of 4 if they are short.
            const uint16_t size = AV_RL16(&list[4]);
            each = size == 0xfff0 ? 4 : size;
            entries = list.subspan(kHeader);
            count = each > 0 ? std::min<size_t>(AV_RL16(list.data()), entries.size() / each) : 0;
        }
    }

    Bytes entries;
    size_t each = 0;
    size_t count = 0;
};

// What somebody has drawn by hand
Outline ReadDrawnOutline(const OldShape& shape, const Frame& frame)
{
    const auto placeOf = [&](int which, uint32_t usual) {
        return static_cast<float>(static_cast<int32_t>(shape.Get(OldShape::kSpaceLeft + which, usual)));
    };
    const Frame space = {placeOf(0, 0), placeOf(1, 0), placeOf(2, 21'600), placeOf(3, 21'600)};
    const float scaleX = space.Width() != 0 ? frame.Width() / space.Width() : 0;
    const float scaleY = space.Height() != 0 ? frame.Height() / space.Height() : 0;

    const OldList places(shape, OldShape::kPlaces);
    std::vector<D2D1_POINT_2F> points;
    for (size_t i = 0; i < places.count && (places.each == 4 || places.each == 8); ++i)
    {
        const uint8_t* const at = &places.entries[i * places.each];
        const bool isShort = places.each == 4;
        const auto x =
            static_cast<float>(isShort ? int{static_cast<int16_t>(AV_RL16(at))} : static_cast<int32_t>(AV_RL32(at)));
        const auto y = static_cast<float>(isShort ? int{static_cast<int16_t>(AV_RL16(at + 2))}
                                                  : static_cast<int32_t>(AV_RL32(at + 4)));
        points.push_back({frame.left + (x - space.left) * scaleX, frame.top + (y - space.top) * scaleY});
    }

    Outline outline;
    size_t next = 0;
    const auto move = [&] {
        if (next < points.size())
        {
            outline.MoveTo(points[next].x, points[next].y);
            ++next;
        }
    };
    const auto go = [&](size_t count, bool isCurve) {
        for (size_t i = 0; i < count && next + (isCurve ? 3 : 1) <= points.size(); ++i)
        {
            if (isCurve)
            {
                outline.CurveTo(points[next], points[next + 1], points[next + 2]);
            }
            else
            {
                outline.LineTo(points[next].x, points[next].y);
            }
            next += isCurve ? 3 : 1;
        }
    };
    const OldList steps(shape, OldShape::kSteps);
    if (steps.count == 0 || steps.each != 2)
    {
        const uint32_t kind = shape.Get(OldShape::kPathKind, 1);
        move();
        go(points.size(), kind == 2 || kind == 3);
        if (kind == 1 || kind == 3)
        {
            outline.Close();
        }
        return outline;
    }
    for (size_t i = 0; i < steps.count; ++i)
    {
        const uint16_t step = AV_RL16(&steps.entries[2 * i]);
        const size_t count = std::max(step & 0x1fff, 1);
        switch (step >> 13)
        {
        case 0:
            go(count, false);
            break;
        case 1:
            go(count, true);
            break;
        case 2:
            move();
            break;
        case 3:
            outline.Close();
            break;
        default: // the end of a part, or how somebody edits it
            break;
        }
    }
    return outline;
}

// A part of a circle around one of the corners of the frame
Outline ReadArc(const OldShape& shape, const Frame& frame)
{
    const auto numberOf = [&](int value, float usual) {
        const auto found = shape.values.find(value);
        return found != shape.values.end() ? static_cast<float>(static_cast<int32_t>(found->second)) : usual;
    };
    const float left = numberOf(OldShape::kSpaceLeft, 0);
    const float top = numberOf(OldShape::kSpaceLeft + 1, 0);
    const float scaleX = frame.Width() / std::max(numberOf(OldShape::kSpaceLeft + 2, 21'600) - left, 1.0f);
    const float scaleY = frame.Height() / std::max(numberOf(OldShape::kSpaceLeft + 3, 21'600) - top, 1.0f);
    constexpr float kPi = std::numbers::pi_v<float>;
    constexpr float kDegrees = kPi / 180 / 65'536;
    const float begin = std::remainder(numberOf(OldShape::kFirstNumber, -90.0f * 65'536) * kDegrees, 2 * kPi);
    const float end = std::remainder(numberOf(OldShape::kFirstNumber + 1, 0) * kDegrees, 2 * kPi);
    const D2D1_POINT_2F middle = {frame.left + (numberOf(OldShape::kFirstNumber + 2, 0) - left) * scaleX,
                                  frame.top + (numberOf(OldShape::kFirstNumber + 3, 21'600) - top) * scaleY};
    Outline outline;
    AddArc(outline, middle, 21'600 * scaleX, 21'600 * scaleY, begin, end > begin ? end - begin : end - begin + 2 * kPi,
           true);
    return outline;
}

struct OldOutline
{
    Outline outline;
    bool isOpen = false;
};

OldOutline ReadOutline(const OldShape& shape, const Frame& frame)
{
    if (shape.lists.contains(OldShape::kPlaces))
    {
        OldOutline drawn{ReadDrawnOutline(shape, frame)};
        drawn.isOpen = !shape.IsOn(OldShape::kFillSwitches, 0x10, true);
        return drawn;
    }
    const std::string_view name = NameOf(shape.kind);
    if (name.empty())
    {
        return {};
    }
    if (name == "arc")
    {
        return {ReadArc(shape, frame), true};
    }
    NamedOutline named = MakeNamedOutline(name, frame, ReadNumbers(shape, name, frame));
    if (name == "trapezoid")
    {
        // The old one stands on its short side.
        for (D2D1_POINT_2F& place : named.outline.places)
        {
            place.y = frame.top + frame.bottom - place.y;
        }
    }
    return {std::move(named.outline), named.isOpen};
}

// A colour that was made from another one of the shape
uint32_t ChangeColor(uint32_t color, uint32_t change) noexcept
{
    const uint32_t how = change >> 8 & 15;
    const auto amount = static_cast<int>(change >> 16 & 255);
    uint32_t changed = 0xff000000;
    for (const int shift : {0, 8, 16})
    {
        const auto value = static_cast<int>(color >> shift & 255);
        const int result = how == 1   ? value * amount / 255
                           : how == 2 ? 255 - (255 - value) * amount / 255
                           : how == 3 ? value + amount
                           : how == 4 ? value - amount
                           : how == 5 ? amount - value
                           : how == 6 ? (value < amount ? 0 : 255)
                                      : value;
        const int inverted = (change & 0x2000) != 0 ? 255 - result : result;
        changed |= static_cast<uint32_t>(std::clamp(inverted, 0, 255)) << shift;
    }
    return changed;
}

// The last value in each group has several of them.
constexpr bool IsSwitches(int value) noexcept
{
    return (value & 0x3f) == 0x3f;
}

uint32_t WithOpacity(uint32_t color, float opacity) noexcept
{
    return (color & 0xffffff) | static_cast<uint32_t>(std::lround(std::clamp(opacity, 0.0f, 1.0f) * 255)) << 24;
}

void MirrorStops(std::vector<Paint::Stop>& stops)
{
    std::ranges::reverse(stops);
    for (Paint::Stop& stop : stops)
    {
        stop.place = 1 - stop.place;
    }
}

// WordArt is as large as its frame.
void DrawWords(PrintedPage& page, const OldShape& shape, const Frame& frame, const OldArtist& artist)
{
    const auto textOf = [&](int value) {
        std::wstring text;
        const auto found = shape.lists.find(value);
        for (size_t i = 0; found != shape.lists.end() && i + 2 <= found->second.size(); i += 2)
        {
            const auto letter = static_cast<wchar_t>(AV_RL16(&found->second[i]));
            if (letter == 0)
            {
                break;
            }
            text += letter == L'\r' || letter == L'\v' ? L'\n' : letter;
        }
        return text;
    };
    const std::wstring text = textOf(OldShape::kWords);
    if (text.empty() || !artist.typesetter)
    {
        return;
    }
    const std::wstring font = textOf(OldShape::kWordsFont);
    const Paint paint = ReadOldPaint(shape, artist);
    const uint32_t color = !paint.stops.empty()     ? MixInk(paint.stops.front().color, paint.stops.back().color, 0.5f)
                           : paint.color >> 24 != 0 ? paint.color
                                                    : ReadOldColor(shape, OldShape::kLineColor, 0xff000000, artist);
    const Letters letters = {.font = font.empty() ? L"Arial" : font,
                             .size = 36,
                             .color = color,
                             .isBold = shape.IsOn(OldShape::kWordsSwitches, 0x20, false),
                             .isItalic = shape.IsOn(OldShape::kWordsSwitches, 0x10, false)};
    artist.typesetter->DrawStretched(page, text, letters, frame);
}

} // namespace

std::vector<OldRecord> ReadOldRecords(std::span<const uint8_t> records)
{
    constexpr size_t kHeader = 8;
    std::vector<OldRecord> read;
    while (records.size() >= kHeader)
    {
        const uint16_t about = AV_RL16(records.data());
        const size_t length = AV_RL32(&records[4]);
        read.push_back({.instance = about >> 4,
                        .kind = AV_RL16(&records[2]),
                        .isContainer = (about & 15) == 15,
                        .data = records.subspan(kHeader, std::min(length, records.size() - kHeader))});
        records = records.subspan(std::min(kHeader + length, records.size()));
    }
    return read;
}

OldRecord FindOldRecord(std::span<const uint8_t> records, uint16_t kind)
{
    const std::vector<OldRecord> all = ReadOldRecords(records);
    const auto found = std::ranges::find(all, kind, &OldRecord::kind);
    return found != all.end() ? *found : OldRecord();
}

std::shared_ptr<const Picture> FindOldPicture(std::span<const uint8_t> records) noexcept
{
    try
    {
        constexpr int kEnough = 1600;
        if (IsMetafile(records))
        {
            return std::make_shared<const Picture>(DrawMetafile(records, kEnough));
        }
        // Some have the name of a file in front of them.
        const bool isRecord = records.size() > 8 && records[3] == 0xf0;
        const size_t name = isRecord || records.empty() ? 0 : size_t{records[0]} + 1;
        return Find(records.subspan(std::min(name, records.size())), 0);
    }
    CATCH_LOG(); // Everything else can still be seen.
    return nullptr;
}

std::vector<uint8_t> AddBitmapHeader(std::span<const uint8_t> bitmap)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, bitmap.size() < sizeof(BITMAPINFOHEADER));
    BITMAPINFOHEADER about{};
    memcpy(&about, bitmap.data(), sizeof(about));
    const DWORD colors = about.biClrUsed != 0 ? about.biClrUsed : about.biBitCount <= 8 ? 1u << about.biBitCount : 0u;
    std::vector<uint8_t> file = {'B', 'M'};
    Append(file, static_cast<uint32_t>(14 + bitmap.size()));
    Append(file, uint32_t{0});
    Append(file, static_cast<uint32_t>(14 + about.biSize + 4 * std::min(colors, DWORD{256})));
    file.insert(file.end(), bitmap.begin(), bitmap.end());
    return file;
}

uint32_t OldShape::Get(int value, uint32_t usual) const
{
    const auto found = values.find(value);
    return found != values.end() ? found->second : usual;
}

float OldShape::Share(int value, float usual) const
{
    const auto found = values.find(value);
    return found != values.end() ? static_cast<float>(static_cast<int32_t>(found->second)) / 65'536 : usual;
}

bool OldShape::IsOn(int switches, uint32_t bit, bool usual) const
{
    const uint32_t value = Get(switches);
    return (value & bit << 16) != 0 ? (value & bit) != 0 : usual;
}

Sides<float> OldShape::Margins() const
{
    const auto lengthOf = [&](int which, uint32_t usual) {
        return std::clamp(static_cast<float>(Get(kMarginLeft + which, usual)) / 12'700, 0.0f, 500.0f);
    };
    return {lengthOf(0, 114'300), lengthOf(1, 0), lengthOf(2, 114'300), lengthOf(3, 0)};
}

void OldShape::TakeFrom(const OldShape& other)
{
    for (const auto& [value, number] : other.values)
    {
        const auto [own, isNew] = values.try_emplace(value, number);
        if (!isNew && IsSwitches(value))
        {
            const uint32_t given = own->second >> 16;
            const uint32_t added = number >> 16 & ~given;
            own->second = (given | added) << 16 | (own->second & given) | (number & added);
        }
    }
    lists.insert(other.lists.begin(), other.lists.end());
}

OldShape ReadOldShape(std::span<const uint8_t> records)
{
    constexpr size_t kEntry = 6;
    OldShape shape;
    for (const OldRecord& record : ReadOldRecords(records))
    {
        if (record.kind == kShapeNumber && record.data.size() >= 8)
        {
            const uint32_t flags = AV_RL32(&record.data[4]);
            shape.kind = record.instance;
            shape.isMirrored = (flags & 0x40) != 0;
            shape.isUpsideDown = (flags & 0x80) != 0;
        }
        if (record.kind != kLook && record.kind != kSecondLook && record.kind != kThirdLook)
        {
            continue;
        }
        // Lists are behind all numbers.
        const auto count = std::min(static_cast<size_t>(record.instance), record.data.size() / kEntry);
        Bytes rest = record.data.subspan(kEntry * count);
        for (size_t i = 0; i < count; ++i)
        {
            const uint16_t about = AV_RL16(&record.data[kEntry * i]);
            const int value = about & 0x3fff;
            const uint32_t number = AV_RL32(&record.data[kEntry * i + 2]);
            // Newer versions have added more switches to the same value.
            const uint32_t given = IsSwitches(value) ? (number >> 16) * 0x10001 : UINT32_MAX;
            shape.values[value] = (shape.Get(value) & ~given) | (number & given);
            if ((about & 0x8000) == 0)
            {
                continue;
            }
            // Some do not count what is in front of the first entry.
            constexpr size_t kHeader = 6;
            size_t length = number;
            const bool isList =
                value == OldShape::kPlaces || value == OldShape::kSteps || value == OldShape::kFillColors;
            if (isList && rest.size() >= kHeader)
            {
                const uint16_t size = AV_RL16(&rest[4]);
                const size_t all = size_t{AV_RL16(rest.data())} * (size == 0xfff0 ? 4 : size);
                length += all == length ? kHeader : 0;
            }
            length = std::min(length, rest.size());
            shape.lists[value].assign(rest.begin(), rest.begin() + static_cast<ptrdiff_t>(length));
            rest = rest.subspan(length);
        }
    }
    return shape;
}

uint32_t ReadOldColor(const OldShape& shape, int value, uint32_t usual, const OldArtist& artist)
{
    const auto found = shape.values.find(value);
    if (found == shape.values.end())
    {
        return usual;
    }
    const uint32_t color = found->second;
    const uint32_t flags = color >> 24;
    constexpr uint32_t kFromList = 0x09;
    constexpr uint32_t kFromSystem = 0x10;
    if ((flags & kFromSystem) != 0)
    {
        // Some are those of the shape itself, but darker or lighter.
        const uint32_t which = color & 255;
        const int other = which == 0xf0 || which == 0xf4 || which == 0xf7 ? OldShape::kFillColor
                          : which == 0xf1 || which == 0xf2                ? OldShape::kLineColor
                          : which == 0xf5                                 ? OldShape::kFillOther
                                                                          : value;
        const bool isOwn = other != value && (shape.Get(other) >> 24 & kFromSystem) == 0;
        constexpr uint32_t kWindow = 5;
        constexpr uint32_t kLetters = 8;
        const uint32_t system = which == kWindow ? 0xffffffff : which == kLetters ? 0xff000000 : 0xffc0c0c0;
        const uint32_t usualOther = other == OldShape::kLineColor ? 0xff000000 : 0xffffffff;
        return ChangeColor(isOwn ? ReadOldColor(shape, other, usualOther, artist) : system, color);
    }
    if ((flags & kFromList) != 0)
    {
        const uint32_t known = artist.colorOf ? artist.colorOf(color & 0xffff) : 0;
        return known != 0 ? known : usual;
    }
    return 0xff000000 | (color & 255) << 16 | (color & 0xff00) | (color >> 16 & 255);
}

Paint ReadOldPaint(const OldShape& shape, const OldArtist& artist)
{
    constexpr uint32_t kWhite = 0xffffffff;
    enum FillKind : uint32_t
    {
        kPlain,
        kPattern,
        kTexture,
        kWholePicture,
        kShade,
        kShadeCenter,
        kShadeShape,
        kShadeScale,
        kShadeTitle,
        kBackground,
    };
    constexpr uint32_t kIsFilled = 0x10;
    const uint32_t kind = shape.Get(OldShape::kFillKind, kPlain);
    if (!shape.IsOn(OldShape::kFillSwitches, kIsFilled, true) || kind == kBackground)
    {
        return {};
    }
    const float opacity = shape.Share(OldShape::kFillOpacity, 1);
    const uint32_t color = WithOpacity(ReadOldColor(shape, OldShape::kFillColor, kWhite, artist), opacity);
    const uint32_t other = WithOpacity(ReadOldColor(shape, OldShape::kFillOther, kWhite, artist), opacity);
    if (kind == kPattern)
    {
        return {.color = MixInk(color, other, 0.5f)};
    }
    if (kind == kTexture || kind == kWholePicture)
    {
        constexpr float kPixel = 0.75f; // a 96th of an inch
        Paint paint{.picture = artist.pictureOf ? artist.pictureOf(shape.Get(OldShape::kFillPicture)) : nullptr,
                    .tile = kind == kTexture ? kPixel : 0};
        return paint.picture ? paint : Paint{.color = color};
    }
    if (kind < kShade || kind > kShadeTitle)
    {
        return {.color = color};
    }

    // At an angle of 0, it goes up.
    Paint paint{.angle = -90 - shape.Share(OldShape::kFillAngle, 0),
                .isRound = kind == kShadeCenter || kind == kShadeShape};
    std::vector<Paint::Stop> colors = {{0, color}, {1, other}};
    if (const OldList list(shape, OldShape::kFillColors); list.each == 8 && list.count > 1)
    {
        colors.clear();
        for (size_t i = 0; i < list.count; ++i)
        {
            const uint8_t* const at = &list.entries[8 * i];
            const OldShape single{.values = {{OldShape::kFillColor, AV_RL32(at)}}};
            const uint32_t each = ReadOldColor(single, OldShape::kFillColor, kWhite, artist);
            const float place = static_cast<float>(static_cast<int32_t>(AV_RL32(at + 4))) / 65'536;
            colors.push_back({std::clamp(place, 0.0f, 1.0f), WithOpacity(each, opacity)});
        }
        std::ranges::stable_sort(colors, {}, &Paint::Stop::place);
    }
    // The last colour can be anywhere between both ends, with all the others on both sides of it.
    const int focus = std::clamp(static_cast<int32_t>(shape.Get(OldShape::kFillFocus)), -100, 100);
    const float middle = 1 - static_cast<float>(std::abs(focus)) / 100;
    if (focus < 0)
    {
        MirrorStops(colors);
    }
    for (const Paint::Stop& stop : middle > 0 ? colors : std::vector<Paint::Stop>())
    {
        paint.stops.push_back({stop.place * middle, stop.color});
    }
    MirrorStops(colors);
    for (const Paint::Stop& stop : middle < 1 ? colors : std::vector<Paint::Stop>())
    {
        paint.stops.push_back({middle + stop.place * (1 - middle), stop.color});
    }
    if (paint.isRound)
    {
        MirrorStops(paint.stops); // It begins in the middle.
    }
    return paint;
}

void DrawOldShape(PrintedPage& page, const OldShape& shape, const Frame& place, const OldArtist& artist)
{
    constexpr uint32_t kIsHidden = 2;
    constexpr uint32_t kIsDrawn = 8;
    constexpr int kPictureFrame = 75;
    if (shape.IsOn(OldShape::kGroupSwitches, kIsHidden, false))
    {
        return;
    }
    const auto outside = page.Turned();
    const Frame frame = TurnLikeOldShape(page, shape, place, false);
    if (IsWordArt(shape.kind))
    {
        DrawWords(page, shape, frame, artist);
        page.Turn(outside);
        return;
    }
    const uint32_t number = shape.Get(OldShape::kPicture);
    const std::shared_ptr<const Picture> picture = number > 0 && artist.pictureOf ? artist.pictureOf(number) : nullptr;
    const bool isPicture = picture || shape.kind == kPictureFrame;
    const OldOutline drawn = ReadOutline(shape, frame);
    if (!drawn.isOpen && (!isPicture || shape.values.contains(OldShape::kFillColor)))
    {
        constexpr uint32_t kIsFilled = 0x10;
        const bool isFilled = shape.IsOn(OldShape::kFillSwitches, kIsFilled, !isPicture);
        page.Fill(drawn.outline, isFilled ? ReadOldPaint(shape, artist) : Paint(), frame);
    }
    if (picture)
    {
        const auto crop = [&](int which) {
            return std::clamp(shape.Share(OldShape::kCropTop + which, 0), 0.0f, 0.95f);
        };
        const Frame part = {crop(2), crop(0), std::max(1 - crop(3), crop(2) + 0.01f),
                            std::max(1 - crop(1), crop(0) + 0.01f)};
        page.DrawPicture(picture, frame, part);
    }
    if (shape.IsOn(OldShape::kLineSwitches, kIsDrawn, !isPicture))
    {
        const uint32_t dashes = shape.Get(OldShape::kLineDashes);
        page.Draw(drawn.outline, {.color = WithOpacity(ReadOldColor(shape, OldShape::kLineColor, 0xff000000, artist),
                                                       shape.Share(OldShape::kLineOpacity, 1)),
                                  .width = std::clamp(
                                      static_cast<float>(shape.Get(OldShape::kLineWidth, 9525)) / 12'700, 0.0f, 100.0f),
                                  .dashes = dashes == 0                  ? Pen::Dashes::None
                                            : dashes == 2 || dashes == 5 ? Pen::Dashes::Dots
                                                                         : Pen::Dashes::Dashes,
                                  .hasFirstArrow = drawn.isOpen && shape.Get(OldShape::kLineBegin) != 0,
                                  .hasLastArrow = drawn.isOpen && shape.Get(OldShape::kLineEnd) != 0});
    }
    page.Turn(outside);
}

Frame TurnLikeOldShape(PrintedPage& page, const OldShape& shape, const Frame& place, bool isForLetters)
{
    // The frame of something that lies on its side is that of what can be seen.
    const D2D1_POINT_2F middle = {(place.left + place.right) / 2, (place.top + place.bottom) / 2};
    const float angle = shape.Share(OldShape::kTurn, 0);
    const float rest = std::fmod(std::fmod(angle, 180.0f) + 180, 180.0f);
    const bool isLying = rest >= 45 && rest < 135;
    const float width = isLying ? place.Height() : place.Width();
    const float height = isLying ? place.Width() : place.Height();
    const auto outside = page.Turned();
    const bool isInMirror = outside._11 * outside._22 < outside._12 * outside._21; // the group around it
    const float x = (isForLetters ? isInMirror : shape.isMirrored) ? -1.0f : 1.0f;
    const float y = shape.isUpsideDown && !isForLetters ? -1.0f : 1.0f;
    const float more = shape.isUpsideDown && isForLetters ? 180.0f : 0.0f;
    page.Turn(D2D1::Matrix3x2F::Scale(x, y, middle) * D2D1::Matrix3x2F::Rotation(angle + more, middle) *
              *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
    return {middle.x - width / 2, middle.y - height / 2, middle.x + width / 2, middle.y + height / 2};
}

std::pair<Frame, Side> FindOldText(const OldShape& shape, const Frame& frame)
{
    // The space around it is written in units of which a point has 12700.
    const auto space = [&](int which, uint32_t usual) {
        return static_cast<float>(static_cast<int32_t>(shape.Get(OldShape::kTextLeft + which, usual))) / 12'700;
    };
    const std::string_view name = NameOf(shape.kind);
    const Frame inside = name.empty() ? frame : MakeNamedOutline(name, frame, ReadNumbers(shape, name, frame)).text;
    const uint32_t side = shape.Get(OldShape::kTextSide) % 3;
    return {{inside.left + space(0, 91'440), inside.top + space(1, 45'720), inside.right - space(2, 91'440),
             inside.bottom - space(3, 45'720)},
            side == 1   ? Side::Middle
            : side == 2 ? Side::Right
                        : Side::Left};
}

OldDrawings::OldDrawings(OldArtist artist, WriteText writeText, Complete complete)
    : m_artist(std::move(artist)), m_writeText(std::move(writeText)), m_complete(std::move(complete))
{
}

void OldDrawings::AddDocument(std::span<const uint8_t> records)
{
    // The first record is about all of them, and in front of each of the others there is a byte.
    constexpr size_t kHeader = 8;
    if (records.size() < kHeader)
    {
        return;
    }
    const size_t length = kHeader + std::min<size_t>(AV_RL32(&records[4]), records.size() - kHeader);
    Collect(records.first(length), 0);
    records = records.subspan(length);
    while (records.size() > kHeader + 1)
    {
        records = records.subspan(1);
        const size_t next = kHeader + std::min<size_t>(AV_RL32(&records[4]), records.size() - kHeader);
        Collect(records.first(next), 0);
        records = records.subspan(next);
    }
}

void OldDrawings::Collect(std::span<const uint8_t> records, int depth)
{
    const auto numberOf = [](Bytes shape) {
        const OldRecord about = FindOldRecord(shape, kShapeNumber);
        return about.data.size() >= 4 ? AV_RL32(about.data.data()) : 0;
    };
    for (const OldRecord& record : ReadOldRecords(depth > kDeepest ? Bytes() : records))
    {
        if (record.kind == kPictureEntry)
        {
            // It is behind a name, or somewhere else in the file.
            constexpr size_t kHeader = 36;
            const bool isWhole = record.data.size() >= kHeader;
            const size_t begin = isWhole ? kHeader + record.data[33] : 0;
            const size_t place = isWhole ? AV_RL32(&record.data[28]) : SIZE_MAX;
            m_pictures.push_back(isWhole && begin < record.data.size() ? record.data.subspan(begin)
                                 : place < m_file.size()               ? m_file.subspan(place)
                                                                       : Bytes());
        }
        else if (record.kind == kShape)
        {
            const uint32_t number = numberOf(record.data);
            m_shapes[number] = record.data;
            if (const OldRecord place = FindOldRecord(record.data, kPlaceInTable); !place.data.empty())
            {
                m_places.emplace_back(number, place.data);
            }
        }
        else if (record.kind == kGroup)
        {
            // The first shape in a group stands for all of them.
            m_groups[numberOf(FindOldRecord(record.data, kShape).data)] = record.data;
        }
        if (record.isContainer)
        {
            Collect(record.data, depth + 1);
        }
    }
}

std::shared_ptr<const Picture> OldDrawings::PictureOf(uint32_t number) const
{
    return number > 0 && number <= m_pictures.size() && !m_pictures[number - 1].empty()
               ? FindOldPicture(m_pictures[number - 1])
               : nullptr;
}

OldArtist OldDrawings::Artist() const
{
    OldArtist artist = m_artist;
    artist.pictureOf = [this](uint32_t number) { return PictureOf(number); };
    return artist;
}

OldShape OldDrawings::Read(uint32_t shape) const
{
    const auto found = m_shapes.find(shape);
    return found != m_shapes.end() ? ReadOldShape(found->second) : OldShape();
}

void OldDrawings::Draw(PrintedPage& page, uint32_t shape, const Frame& frame) const
{
    if (const auto group = m_groups.find(shape); group != m_groups.end())
    {
        DrawGroup(page, group->second, frame);
    }
    else if (const auto single = m_shapes.find(shape); single != m_shapes.end())
    {
        DrawShape(page, single->second, frame);
    }
}

void OldDrawings::DrawGroup(PrintedPage& page, std::span<const uint8_t> records, const Frame& whole, int depth) const
{
    // What is in a group has places of its own, which have to be translated.
    const auto readFrame = [](const OldRecord& record) {
        const auto number = [&](size_t place) {
            return static_cast<float>(static_cast<int32_t>(AV_RL32(&record.data[place])));
        };
        return record.data.size() >= 16 ? std::optional(Frame{number(0), number(4), number(8), number(12)})
                                        : std::nullopt;
    };
    const Bytes group = FindOldRecord(records, kShape).data;
    const std::optional<Frame> inside = readFrame(FindOldRecord(group, kGroupFrame));
    if (!inside || !(inside->Width() > 0 && inside->Height() > 0) || depth > kDeepest)
    {
        return;
    }
    const auto outside = page.Turned();
    const Frame frame = TurnLikeOldShape(page, ReadOldShape(group), whole, false);
    const float x = frame.Width() / inside->Width();
    const float y = frame.Height() / inside->Height();
    for (const OldRecord& record : ReadOldRecords(records))
    {
        const bool isGroup = record.kind == kGroup;
        const Bytes about = isGroup ? FindOldRecord(record.data, kShape).data : record.data;
        const std::optional<Frame> own =
            isGroup || record.kind == kShape ? readFrame(FindOldRecord(about, kPlaceInGroup)) : std::nullopt;
        if (!own)
        {
            continue;
        }
        const Frame place = {frame.left + (own->left - inside->left) * x, frame.top + (own->top - inside->top) * y,
                             frame.left + (own->right - inside->left) * x, frame.top + (own->bottom - inside->top) * y};
        if (isGroup)
        {
            DrawGroup(page, record.data, place, depth + 1);
        }
        else
        {
            DrawShape(page, record.data, place);
        }
    }
    page.Turn(outside);
}

void OldDrawings::DrawShape(PrintedPage& page, std::span<const uint8_t> records, const Frame& frame) const
{
    OldShape shape = ReadOldShape(records);
    if (m_complete)
    {
        m_complete(shape, records);
    }
    DrawOldShape(page, shape, frame, Artist());
    if (m_writeText && !IsWordArt(shape.kind))
    {
        m_writeText(page, shape, records, frame);
    }
}

} // namespace lc
