#include "pch.h"

#include "image/app_file.h"
#include "image/collage.h"
#include "image/open_picture.h"
#include "image/zip_file.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Bytes = std::span<const uint8_t>;

constexpr int kDeepest = 12;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

template <typename Number>
Number At(Bytes data, size_t place)
{
    Number number{};
    Require(place <= data.size() && sizeof(number) <= data.size() - place);
    memcpy(&number, &data[place], sizeof(number));
    return number;
}

Bytes Part(Bytes data, size_t begin, size_t length)
{
    Require(begin <= data.size() && length <= data.size() - begin);
    return data.subspan(begin, length);
}

// What everything in these formats begins with: what it is, how long the beginning is, and how long all of it is
struct Chunk
{
    uint16_t kind = 0;
    size_t header = 0;
    Bytes data;

    static Chunk Read(Bytes data)
    {
        Chunk chunk{.kind = At<uint16_t>(data, 0), .header = At<uint16_t>(data, 2)};
        chunk.data = Part(data, 0, At<uint32_t>(data, 4));
        Require(chunk.header >= 8 && chunk.header <= chunk.data.size());
        return chunk;
    }
};

// Calls back with all chunks one after the other.
template <typename Work>
void ForEachChunk(Bytes data, const Work& work)
{
    while (data.size() >= 8)
    {
        const Chunk chunk = Chunk::Read(data);
        work(chunk);
        data = data.subspan(chunk.data.size());
    }
}

std::vector<std::string> ReadTexts(const Chunk& chunk)
{
    constexpr uint16_t kTexts = 1;
    constexpr uint32_t kIsUtf8 = 0x100;
    Require(chunk.kind == kTexts);
    const size_t count = At<uint32_t>(chunk.data, 8);
    const bool isUtf8 = (At<uint32_t>(chunk.data, 16) & kIsUtf8) != 0;
    const size_t begin = At<uint32_t>(chunk.data, 20);
    Require(count <= chunk.data.size() / 4);
    std::vector<std::string> texts(count);
    for (size_t i = 0; i < count; ++i)
    {
        size_t place = begin + At<uint32_t>(chunk.data, chunk.header + 4 * i);
        if (isUtf8)
        {
            // How many letters there are, and how many bytes
            size_t length = 0;
            for (int j = 0; j < 2; ++j)
            {
                length = At<uint8_t>(chunk.data, place++);
                length = (length & 0x80) != 0 ? (length & 0x7f) << 8 | At<uint8_t>(chunk.data, place++) : length;
            }
            const Bytes text = Part(chunk.data, place, length);
            texts[i].assign(text.begin(), text.end());
            continue;
        }
        size_t length = At<uint16_t>(chunk.data, place);
        place += 2;
        if ((length & 0x8000) != 0)
        {
            length = (length & 0x7fff) << 16 | At<uint16_t>(chunk.data, place);
            place += 2;
        }
        const Bytes text = Part(chunk.data, place, 2 * length);
        for (size_t j = 0; j < length; ++j)
        {
            // Names of files and shapes only have simple letters.
            texts[i] += text[2 * j + 1] == 0 && text[2 * j] < 0x80 ? static_cast<char>(text[2 * j]) : '?';
        }
    }
    return texts;
}

// What something is: a number, a colour, a text, or a number under which it is in the table
struct Value
{
    enum Kind : uint8_t
    {
        None,
        Reference,
        Text = 3,
        Float,
        Length,
        Share,
        FirstNumber = 0x10,
        FirstColor = 0x1c,
        LastColor = 0x1f,
    };
    uint8_t kind = None;
    uint32_t data = 0;
    std::string text;

    bool IsColor() const noexcept { return kind >= FirstColor && kind <= LastColor; }
    float Number(float usual) const noexcept
    {
        if (kind == Float)
        {
            return std::bit_cast<float>(data);
        }
        if (kind == Length || kind == Share)
        {
            // The place of the point is written in two bits.
            constexpr std::array<float, 4> kUnits = {1.0f / 256, 1.0f / 32768, 1.0f / 8388608, 1.0f / 2147483648.0f};
            return static_cast<float>(static_cast<int32_t>(data & 0xffffff00)) * kUnits[data >> 4 & 3];
        }
        return kind >= FirstNumber && kind < FirstColor ? static_cast<float>(static_cast<int32_t>(data)) : usual;
    }
};

// An element of a text in XML that was made shorter
struct Element
{
    std::string name;
    std::map<std::string, Value, std::less<>> attributes;
    std::vector<Element> items;

    const Value& operator[](std::string_view attribute) const noexcept
    {
        static const Value kNothing;
        const auto found = attributes.find(attribute);
        return found != attributes.end() ? found->second : kNothing;
    }
    const Element* Find(std::string_view item) const noexcept
    {
        const auto found = std::ranges::find(items, item, &Element::name);
        return found != items.end() ? &*found : nullptr;
    }
};

// Some programs remove the names, but these numbers have to stay.
std::string_view NameOfAttribute(uint32_t number) noexcept
{
    constexpr std::pair<uint32_t, std::string_view> kNames[] = {
        {0x01010002, "icon"},        {0x0101052c, "roundIcon"},      {0x01010199, "drawable"},
        {0x01010119, "src"},         {0x010101a5, "color"},          {0x01010404, "fillColor"},
        {0x01010405, "pathData"},    {0x01010402, "viewportWidth"},  {0x01010403, "viewportHeight"},
        {0x01010406, "strokeColor"}, {0x01010407, "strokeWidth"},    {0x010104cc, "fillAlpha"},
        {0x010104cb, "strokeAlpha"}, {0x0101045a, "translateX"},     {0x0101045b, "translateY"},
        {0x01010324, "scaleX"},      {0x01010325, "scaleY"},         {0x01010326, "rotation"},
        {0x010101b5, "pivotX"},      {0x010101b6, "pivotY"},         {0x0101051e, "fillType"},
        {0x01010510, "startX"},      {0x01010511, "startY"},         {0x01010512, "endX"},
        {0x01010513, "endY"},        {0x0101019d, "startColor"},     {0x0101019e, "endColor"},
        {0x0101019f, "centerColor"}, {0x010101a4, "gradientRadius"}, {0x010101a2, "centerX"},
        {0x010101a3, "centerY"},     {0x010101a1, "type"},           {0x01010514, "offset"},
        {0x010101a0, "angle"},
    };
    const auto found = std::ranges::find(kNames, number, &std::pair<uint32_t, std::string_view>::first);
    return found != std::end(kNames) ? found->second : ""sv;
}

Element ReadXml(Bytes file)
{
    constexpr uint16_t kXml = 3;
    constexpr uint16_t kTexts = 1;
    constexpr uint16_t kBegin = 0x102;
    constexpr uint16_t kEnd = 0x103;
    constexpr uint16_t kNumbers = 0x180;
    const Chunk whole = Chunk::Read(file);
    Require(whole.kind == kXml || whole.kind == 0);
    std::vector<std::string> texts;
    std::vector<uint32_t> numbers; // of attributes, for the first texts
    std::vector<Element> open(1);
    const auto textAt = [&](uint32_t index) { return index < texts.size() ? texts[index] : std::string(); };
    ForEachChunk(whole.data.subspan(whole.header), [&](const Chunk& chunk) {
        if (chunk.kind == kTexts)
        {
            texts = ReadTexts(chunk);
        }
        else if (chunk.kind == kNumbers)
        {
            for (size_t place = chunk.header; place + 4 <= chunk.data.size(); place += 4)
            {
                numbers.push_back(At<uint32_t>(chunk.data, place));
            }
        }
        else if (chunk.kind == kBegin)
        {
            Require(open.size() < 100);
            const Bytes data = chunk.data.subspan(chunk.header);
            Element element{.name = textAt(At<uint32_t>(data, 4))};
            const size_t begin = At<uint16_t>(data, 8);
            const size_t size = At<uint16_t>(data, 10);
            const size_t count = At<uint16_t>(data, 12);
            for (size_t i = 0; i < count; ++i)
            {
                const Bytes attribute = Part(data, begin + i * size, 20);
                const auto index = At<uint32_t>(attribute, 4);
                const std::string_view known = index < numbers.size() ? NameOfAttribute(numbers[index]) : ""sv;
                Value value{.kind = At<uint8_t>(attribute, 15), .data = At<uint32_t>(attribute, 16)};
                value.text = value.kind == Value::Text ? textAt(value.data) : std::string();
                element.attributes.try_emplace(known.empty() ? textAt(index) : std::string(known), std::move(value));
            }
            open.push_back(std::move(element));
        }
        else if (chunk.kind == kEnd && open.size() > 1)
        {
            Element element = std::move(open.back());
            open.pop_back();
            open.back().items.push_back(std::move(element));
        }
    });
    Require(!open[0].items.empty());
    return std::move(open[0].items[0]);
}

// Everything that has a number, for every kind of screen and language
class Table
{
public:
    struct Choice
    {
        Value value;
        int density = 0; // in points per inch. Those for all screens have the largest one.
    };

    explicit Table(Bytes file)
    {
        constexpr uint16_t kTable = 2;
        constexpr uint16_t kTexts = 1;
        constexpr uint16_t kPackage = 0x200;
        const Chunk whole = Chunk::Read(file);
        Require(whole.kind == kTable);
        ForEachChunk(whole.data.subspan(whole.header), [&](const Chunk& chunk) {
            if (chunk.kind == kTexts)
            {
                m_texts = ReadTexts(chunk);
            }
            else if (chunk.kind == kPackage)
            {
                ReadPackage(chunk);
            }
        });
    }

    const std::vector<Choice>& Find(uint32_t number) const noexcept
    {
        static const std::vector<Choice> kNothing;
        const auto found = m_choices.find(number);
        return found != m_choices.end() ? found->second : kNothing;
    }

private:
    void ReadPackage(const Chunk& package)
    {
        constexpr uint16_t kType = 0x201;
        constexpr uint32_t kMissing = UINT32_MAX;
        const auto number = At<uint32_t>(package.data, 8);
        size_t left = 5'000'000; // things that can be looked at
        ForEachChunk(package.data.subspan(package.header), [&](const Chunk& chunk) {
            if (chunk.kind != kType)
            {
                return;
            }
            const auto type = At<uint8_t>(chunk.data, 8);
            const auto flags = At<uint8_t>(chunk.data, 9);
            const auto count = size_t{At<uint32_t>(chunk.data, 12)};
            const auto begin = size_t{At<uint32_t>(chunk.data, 16)};
            const int density = At<uint32_t>(chunk.data, 20) >= 16 ? At<uint16_t>(chunk.data, 20 + 14) : 0;
            Require(count <= left);
            left -= count;
            for (size_t i = 0; i < count; ++i)
            {
                // Newer programs only list what is there, or write shorter numbers.
                const bool isSparse = (flags & 1) != 0;
                const bool isShort = (flags & 2) != 0;
                const auto listed = isShort ? uint32_t{At<uint16_t>(chunk.data, chunk.header + 2 * i)}
                                            : At<uint32_t>(chunk.data, chunk.header + 4 * i);
                const size_t index = isSparse ? listed & 0xffff : i;
                const size_t place = isSparse  ? size_t{listed >> 16} * 4
                                     : isShort ? (listed == 0xffff ? kMissing : size_t{listed} * 4)
                                               : listed;
                if (place != kMissing)
                {
                    AddChoice(number << 24 | uint32_t{type} << 16 | static_cast<uint32_t>(index), chunk.data,
                              begin + place, density);
                }
            }
        });
    }

    void AddChoice(uint32_t number, Bytes data, size_t place, int density)
    {
        constexpr int kComplex = 1;
        constexpr int kCompact = 8;
        const auto size = At<uint16_t>(data, place);
        const auto flags = At<uint16_t>(data, place + 2);
        if ((flags & kComplex) != 0 && (flags & kCompact) == 0)
        {
            return; // a style or a list
        }
        Choice choice{.density = density};
        const bool isCompact = (flags & kCompact) != 0;
        choice.value.kind = isCompact ? static_cast<uint8_t>(flags >> 8) : At<uint8_t>(data, place + size + 3);
        choice.value.data = At<uint32_t>(data, isCompact ? place + 4 : place + size + 4);
        if (choice.value.kind == Value::Text && choice.value.data < m_texts.size())
        {
            choice.value.text = m_texts[choice.value.data];
        }
        m_choices[number].push_back(std::move(choice));
    }

    std::vector<std::string> m_texts;
    std::map<uint32_t, std::vector<Choice>> m_choices;
};

// Draws what is behind a number: a picture, a colour, or a file that describes how it is put together.
class Painter
{
public:
    static constexpr int kSize = 512;

    Painter(const ZipFile& archive, const Table& table) : m_archive(archive), m_table(table) {}

    std::unique_ptr<Collage> DrawIcon(const Value& icon)
    {
        // A finished picture is what the maker wanted, as long as it is large enough.
        constexpr int kEnough = 96;
        const std::optional<Picture> picture = FindPicture(icon, 0);
        auto collage = std::make_unique<Collage>(kSize, kSize);
        if (picture && std::max(picture->width, picture->height) >= kEnough)
        {
            AddWhole(*collage, *picture);
            return collage;
        }
        m_isFound = false;
        Draw(*collage, icon, 0);
        if (m_isFound)
        {
            return collage;
        }
        Require(picture.has_value());
        AddWhole(*collage, *picture);
        return collage;
    }

private:
    static bool IsPicture(std::string_view name) noexcept
    {
        return name.ends_with(".png") || name.ends_with(".webp") || name.ends_with(".jpg") || name.ends_with(".gif");
    }

    // In the middle, without changing its shape
    static void AddWhole(Collage& collage, const Picture& picture)
    {
        const float scale =
            static_cast<float>(kSize) / static_cast<float>(std::max({picture.width, picture.height, 1}));
        const float left = (kSize - scale * static_cast<float>(picture.width)) / 2;
        const float top = (kSize - scale * static_cast<float>(picture.height)) / 2;
        collage.Add(picture, {.xx = scale, .yy = scale, .left = left, .top = top});
    }

    // The one for the finest screens
    std::optional<Picture> FindPicture(const Value& value, int depth) const
    {
        if (depth > kDeepest)
        {
            return std::nullopt;
        }
        if (value.kind == Value::Text)
        {
            const ZipFile::Entry* const entry =
                IsPicture(value.text) || !value.text.ends_with(".xml") ? m_archive.Find(value.text) : nullptr;
            if (!entry)
            {
                return std::nullopt;
            }
            try
            {
                return OpenPicture(m_archive.Extract(*entry))->Decode(kSize);
            }
            CATCH_LOG(); // There may be others.
            return std::nullopt;
        }
        std::vector<Table::Choice> choices =
            value.kind == Value::Reference ? m_table.Find(value.data) : std::vector<Table::Choice>();
        std::ranges::stable_sort(choices, std::greater<>(), &Table::Choice::density);
        for (const Table::Choice& choice : choices)
        {
            if (std::optional<Picture> picture = FindPicture(choice.value, depth + 1))
            {
                return picture;
            }
        }
        return std::nullopt;
    }

    std::optional<Element> FindXml(const std::string& name) const
    {
        const ZipFile::Entry* const entry = name.ends_with(".xml") ? m_archive.Find(name) : nullptr;
        return entry ? std::optional(ReadXml(m_archive.Extract(*entry))) : std::nullopt;
    }

    std::optional<uint32_t> FindColor(const Value& value, int depth = 0) const
    {
        if (value.IsColor())
        {
            return value.data;
        }
        for (const Table::Choice& choice : value.kind == Value::Reference && depth < kDeepest
                                               ? m_table.Find(value.data)
                                               : std::vector<Table::Choice>())
        {
            if (const std::optional<uint32_t> color = FindColor(choice.value, depth + 1))
            {
                return color;
            }
        }
        // Some colours depend on what somebody does. The last one is for everything else.
        const std::optional<Element> list = value.kind == Value::Text ? FindXml(value.text) : std::nullopt;
        return list && list->name == "selector" && !list->items.empty() && depth < kDeepest
                   ? FindColor(list->items.back()["color"], depth + 1)
                   : std::nullopt;
    }

    void Draw(Collage& collage, const Value& value, int depth)
    {
        if (depth > kDeepest)
        {
            return;
        }
        if (const std::optional<uint32_t> color = value.IsColor() ? std::optional(value.data) : std::nullopt)
        {
            collage.Fill(*color);
            m_isFound = true;
            return;
        }
        if (value.kind == Value::Text)
        {
            const std::optional<Element> xml = FindXml(value.text);
            const std::optional<Picture> picture = xml ? std::nullopt : FindPicture(value, depth);
            if (xml)
            {
                DrawElement(collage, *xml, depth + 1);
            }
            else if (picture)
            {
                AddWhole(collage, *picture);
                m_isFound = true;
            }
            return;
        }
        // Drawings are for all screens, so they have the largest number. Others are for one of them.
        std::vector<Table::Choice> choices =
            value.kind == Value::Reference ? m_table.Find(value.data) : std::vector<Table::Choice>();
        std::ranges::stable_sort(choices, std::greater<>(), &Table::Choice::density);
        const bool wasFound = std::exchange(m_isFound, false);
        for (size_t i = 0; i < choices.size() && !m_isFound; ++i)
        {
            Draw(collage, choices[i].value, depth + 1);
        }
        m_isFound = m_isFound || wasFound;
    }

    // What an element leads to, or what is in it
    void DrawContent(Collage& collage, const Element& element, int depth)
    {
        for (const char* const name : {"drawable", "src"})
        {
            if (element[name].kind != Value::None)
            {
                Draw(collage, element[name], depth + 1);
                return;
            }
        }
        for (const Element& item : element.items)
        {
            DrawElement(collage, item, depth + 1);
        }
    }

    void DrawElement(Collage& collage, const Element& element, int depth)
    {
        if (depth > kDeepest)
        {
            return;
        }
        if (element.name == "adaptive-icon")
        {
            // Two layers, of which phones only show the middle, and cut the corners off.
            Collage whole(kSize, kSize);
            for (const char* const part : {"background", "foreground"})
            {
                if (const Element* const layer = element.Find(part))
                {
                    DrawContent(whole, *layer, depth);
                }
            }
            constexpr float kLarger = 108.0f / 72;
            constexpr float kOutside = (1 - kLarger) / 2 * kSize;
            constexpr float kCorner = 0.22f;
            Collage visible(kSize, kSize);
            visible.Add(whole.Decode(), {kLarger, 0, 0, kLarger, kOutside, kOutside});
            visible.Round(kCorner);
            collage.Add(visible.Decode());
        }
        else if (element.name == "vector")
        {
            const std::string svg = ToSvg(element);
            collage.Add(OpenPicture(Bytes(reinterpret_cast<const uint8_t*>(svg.data()), svg.size()))->Decode(kSize));
            m_isFound = true;
        }
        else if (element.name == "color")
        {
            Draw(collage, element["color"], depth);
        }
        else if (element.name == "shape")
        {
            const Element* const solid = element.Find("solid");
            const Element* const gradient = element.Find("gradient");
            const std::optional<uint32_t> color = solid      ? FindColor((*solid)["color"])
                                                  : gradient ? FindColor((*gradient)["startColor"])
                                                             : std::nullopt;
            if (color)
            {
                collage.Fill(*color);
                m_isFound = true;
            }
        }
        else if (element.name == "inset")
        {
            Collage inside(kSize, kSize);
            DrawContent(inside, element, depth);
            // A share of it, or a length if the whole layer has 108
            const Value& inset = element["inset"];
            const float edge = std::clamp(inset.Number(0) / (inset.kind == Value::Length ? 108.0f : 1.0f), 0.0f, 0.4f);
            collage.Add(inside.Decode(), {1 - 2 * edge, 0, 0, 1 - 2 * edge, edge * kSize, edge * kSize});
        }
        else
        {
            DrawContent(collage, element, depth); // a list of layers, or a picture
        }
    }

    // --- Drawings ----------------------------------------------------------------------------------------------------

    static std::string ToColor(uint32_t color) { return std::format("#{:06x}", color & 0xffffff); }

    // A colour, or a drawing of its own that goes from one to another
    std::string ToPaint(const Value& value, const Value& opacity, const char* what, std::string& definitions)
    {
        const float share = std::clamp(opacity.Number(1), 0.0f, 1.0f);
        if (const std::optional<uint32_t> color = FindColor(value))
        {
            return std::format(R"( {0}="{1}" {0}-opacity="{2}")", what, ToColor(*color),
                               share * static_cast<float>(*color >> 24) / 255);
        }
        std::optional<Element> gradient;
        if (value.kind == Value::Reference)
        {
            for (const Table::Choice& choice : m_table.Find(value.data))
            {
                gradient = gradient ? std::move(gradient) : FindXml(choice.value.text);
            }
        }
        if (!gradient || gradient->name != "gradient")
        {
            return std::format(R"( {}="none")", what);
        }
        const auto numberOf = [&](const char* name) { return (*gradient)[name].Number(0); };
        std::string stops;
        const auto add = [&](float offset, const Value& color) {
            const std::optional<uint32_t> known = FindColor(color);
            stops += known ? std::format(R"(<stop offset="{}" stop-color="{}" stop-opacity="{}"/>)", offset,
                                         ToColor(*known), static_cast<float>(*known >> 24) / 255)
                           : "";
        };
        for (const Element& item : gradient->items)
        {
            add(item["offset"].Number(0), item["color"]);
        }
        if (stops.empty())
        {
            add(0, (*gradient)["startColor"]);
            add(0.5f, (*gradient)["centerColor"]);
            add(1, (*gradient)["endColor"]);
        }
        const std::string name = std::format("paint{}", m_paints++);
        const bool isRound = (*gradient)["type"].Number(0) == 1;
        const std::string place = isRound ? std::format(R"(cx="{}" cy="{}" r="{}")", numberOf("centerX"),
                                                        numberOf("centerY"), numberOf("gradientRadius"))
                                          : std::format(R"(x1="{}" y1="{}" x2="{}" y2="{}")", numberOf("startX"),
                                                        numberOf("startY"), numberOf("endX"), numberOf("endY"));
        definitions += std::format(R"(<{0} id="{1}" gradientUnits="userSpaceOnUse" {2}>{3}</{0}>)",
                                   isRound ? "radialGradient" : "linearGradient", name, place, stops);
        return std::format(R"-( {0}="url(#{1})" {0}-opacity="{2}")-", what, name, share);
    }

    // Shapes are written in the same way as in SVG.
    std::string ToShapes(const Element& element, std::string& definitions, int depth)
    {
        std::string shapes;
        Require(depth < kDeepest);
        for (const Element& item : element.items)
        {
            if (item.name == "group")
            {
                const auto numberOf = [&](const char* name, float usual) { return item[name].Number(usual); };
                const float x = numberOf("pivotX", 0);
                const float y = numberOf("pivotY", 0);
                shapes += std::format(
                    R"-(<g transform="translate({} {}) rotate({}) scale({} {}) translate({} {})">{}</g>)-",
                    numberOf("translateX", 0) + x, numberOf("translateY", 0) + y, numberOf("rotation", 0),
                    numberOf("scaleX", 1), numberOf("scaleY", 1), -x, -y, ToShapes(item, definitions, depth + 1));
            }
            else if (item.name == "path")
            {
                const std::string_view data = FindText(item["pathData"]);
                const bool isSafe = data.find_first_of("<>\"&") == data.npos;
                shapes += isSafe ? std::format(R"(<path d="{}"{}{} stroke-width="{}"{}/>)", data,
                                               ToPaint(item["fillColor"], item["fillAlpha"], "fill", definitions),
                                               ToPaint(item["strokeColor"], item["strokeAlpha"], "stroke", definitions),
                                               item["strokeWidth"].Number(0),
                                               item["fillType"].Number(0) == 1 ? R"( fill-rule="evenodd")" : "")
                                 : "";
            }
        }
        return shapes;
    }

    // Long shapes can be in the table as well.
    std::string_view FindText(const Value& value) const noexcept
    {
        const std::vector<Table::Choice>& choices = m_table.Find(value.kind == Value::Reference ? value.data : 0);
        return value.kind == Value::Text ? std::string_view(value.text)
               : choices.empty()         ? std::string_view()
                                         : std::string_view(choices[0].value.text);
    }

    std::string ToSvg(const Element& drawing)
    {
        std::string definitions;
        const std::string shapes = ToShapes(drawing, definitions, 0);
        const float width = drawing["viewportWidth"].Number(24);
        const float height = drawing["viewportHeight"].Number(24);
        return std::format(R"(<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{1}" )"
                           R"(viewBox="0 0 {0} {1}"><defs>{2}</defs>{3}</svg>)",
                           width, height, definitions, shapes);
    }

    const ZipFile& m_archive;
    const Table& m_table;
    bool m_isFound = false; // something to see
    int m_paints = 0;
};

} // namespace

bool HasApp(const ZipFile& archive) noexcept
{
    return archive.Find("AndroidManifest.xml") && archive.Find("resources.arsc");
}

std::unique_ptr<PictureReader> OpenAppIcon(const ZipFile& archive)
{
    const ZipFile::Entry* const about = archive.Find("AndroidManifest.xml");
    const ZipFile::Entry* const list = archive.Find("resources.arsc");
    Require(about && list);
    const Element manifest = ReadXml(archive.Extract(*about));
    const Table table(archive.Extract(*list));
    const Element* const app = manifest.Find("application");
    Require(app != nullptr);
    for (const char* const name : {"icon", "roundIcon", "logo"})
    {
        if ((*app)[name].kind != Value::None)
        {
            return Painter(archive, table).DrawIcon((*app)[name]);
        }
    }
    THROW_HR(WINCODEC_ERR_BADIMAGE);
}

} // namespace lc
