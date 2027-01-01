#include "pch.h"

#include "image/brush_file.h"
#include "common/json.h"
#include "image/collage.h"
#include "image/open_picture.h"
#include "image/zip_file.h"
#include "office/bytes.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>

#include <shlwapi.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr size_t kMostPictures = 16;
constexpr uint32_t kPaper = 0xffffffff;
constexpr uint32_t kDarkPaper = 0xff2a2a2c; // on which Procreate shows its brushes, which are white

std::string_view ToText(Bytes data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// Goes through a file whose numbers begin with their largest part.
class Reader
{
public:
    explicit Reader(Bytes data, size_t place = 0) : m_data(data), m_place(place) {}

    uint8_t Byte() { return At<uint8_t>(m_data, std::exchange(m_place, m_place + 1)); }
    uint16_t Short() { return _byteswap_ushort(At<uint16_t>(m_data, std::exchange(m_place, m_place + 2))); }
    uint32_t Long() { return _byteswap_ulong(At<uint32_t>(m_data, std::exchange(m_place, m_place + 4))); }
    int Number() { return static_cast<int>(Long()); }

    float Real()
    {
        const uint32_t bits = Long();
        float number = 0;
        memcpy(&number, &bits, sizeof(number));
        return std::isfinite(number) ? number : 0;
    }

    Bytes Take(size_t length)
    {
        Require(m_place <= m_data.size() && length <= m_data.size() - m_place);
        return m_data.subspan(std::exchange(m_place, m_place + length), length);
    }

    void Skip(size_t length) { Take(length); }
    void GoTo(size_t place) noexcept { m_place = place; }
    size_t Place() const noexcept { return m_place; }
    bool Has(size_t length) const noexcept { return m_place <= m_data.size() && length <= m_data.size() - m_place; }

private:
    Bytes m_data;
    size_t m_place = 0;
};

Picture MakePicture(int width, int height)
{
    constexpr int kLongest = 16'384;
    constexpr int64_t kMostPixels = 100'000'000;
    Require(width > 0 && height > 0 && width <= kLongest && height <= kLongest &&
            int64_t{width} * height <= kMostPixels);
    Picture picture{.width = width, .height = height};
    picture.pixels.resize(size_t{4} * static_cast<size_t>(width) * static_cast<size_t>(height), 255);
    return picture;
}

// Large ones become smaller right away, so that many can be there at the same time.
Picture WithoutDetails(const Picture& picture)
{
    constexpr int kEnough = 512;
    const int scale = std::max(picture.width, picture.height) / kEnough;
    return scale > 1 ? Shrink(picture, scale) : picture;
}

// --- Photoshop ------------------------------------------------------------------------------------------------------

// Rows of bytes, each of which can be packed: a number says how many others follow, or how often the next one is there.
std::vector<uint8_t> ReadRows(Reader& reader, size_t rowSize, size_t rows, bool isPacked)
{
    constexpr size_t kLargest = 200'000'000;
    Require(rowSize > 0 && rows <= kLargest / rowSize);
    if (!isPacked)
    {
        const Bytes all = reader.Take(rowSize * rows);
        return {all.begin(), all.end()};
    }
    std::vector<size_t> lengths(rows);
    std::ranges::for_each(lengths, [&](size_t& length) { length = reader.Short(); });
    std::vector<uint8_t> values;
    values.reserve(rowSize * rows);
    for (size_t row = 0; row < rows; ++row)
    {
        const Bytes packed = reader.Take(lengths[row]);
        for (size_t place = 0; place < packed.size() && values.size() < (row + 1) * rowSize;)
        {
            const auto count = static_cast<int8_t>(packed[place++]);
            if (count >= 0)
            {
                const size_t length = std::min<size_t>(static_cast<size_t>(count) + 1, packed.size() - place);
                values.insert(values.end(), packed.begin() + static_cast<ptrdiff_t>(place),
                              packed.begin() + static_cast<ptrdiff_t>(place + length));
                place += length;
            }
            else if (count != -128 && place < packed.size())
            {
                values.insert(values.end(), static_cast<size_t>(1 - count), packed[place++]);
            }
        }
        values.resize((row + 1) * rowSize);
    }
    return values;
}

// The tip of a brush says how much ink there is.
Picture FromInk(const std::vector<uint8_t>& ink, int width, int height, size_t depth)
{
    Picture picture = MakePicture(width, height);
    for (size_t i = 0; i < picture.pixels.size() / 4; ++i)
    {
        std::fill_n(&picture.pixels[4 * i], 3, static_cast<uint8_t>(255 - ink[i * depth]));
    }
    return WithoutDetails(picture);
}

// Where it was cut out, how many bits a pixel has, and all of them
Picture ReadTip(Reader& reader)
{
    const int top = reader.Number();
    const int left = reader.Number();
    const int bottom = reader.Number();
    const int right = reader.Number();
    const size_t depth = reader.Short() / 8u;
    const bool isPacked = reader.Byte() != 0;
    constexpr int kFarthest = 1 << 20;
    Require(std::abs(top) < kFarthest && std::abs(left) < kFarthest && std::abs(bottom) < kFarthest &&
            std::abs(right) < kFarthest && (depth == 1 || depth == 2) && right > left && bottom > top);
    const auto rowSize = static_cast<size_t>(right - left) * depth;
    const std::vector<uint8_t> ink = ReadRows(reader, rowSize, static_cast<size_t>(bottom - top), isPacked);
    return FromInk(ink, right - left, bottom - top, depth);
}

// Some brushes only are a circle with a width, which is more or less hard at its edge.
Picture DrawCircle(int width, float hardness)
{
    constexpr int kSide = 256;
    const float radius = static_cast<float>(std::clamp(width, 4, kSide)) / 2;
    const float inside = radius * std::clamp(hardness, 0.0f, 0.95f);
    Picture picture = MakePicture(kSide, kSide);
    for (int i = 0; i < kSide * kSide; ++i)
    {
        const float x = static_cast<float>(i % kSide) - kSide / 2 + 0.5f;
        const float y = static_cast<float>(i / kSide) - kSide / 2 + 0.5f;
        const float share = std::clamp((radius - std::hypot(x, y)) / (radius - inside), 0.0f, 1.0f);
        std::fill_n(&picture.pixels[size_t{4} * i], 3,
                    static_cast<uint8_t>(255 * (1 - share * share * (3 - 2 * share)) + 0.5f));
    }
    return picture;
}

// Until Photoshop 6
std::vector<Picture> ReadOldBrushes(Reader& reader, int version)
{
    constexpr int kTip = 2;
    std::vector<Picture> pictures;
    const int count = reader.Short();
    for (int i = 0; i < count && pictures.size() < kMostPictures; ++i)
    {
        const int kind = reader.Short();
        const size_t length = reader.Long();
        const size_t end = reader.Place() + length;
        if (kind == kTip)
        {
            reader.Skip(6);
            reader.Skip(version == 2 ? size_t{2} * reader.Long() : 0); // its name
            reader.Skip(1 + 8);
            pictures.push_back(ReadTip(reader));
        }
        else
        {
            reader.Skip(6);
            const int width = reader.Short();
            reader.Skip(4);
            pictures.push_back(DrawCircle(width, static_cast<float>(reader.Short()) / 100));
        }
        reader.GoTo(end);
    }
    return pictures;
}

std::vector<Picture> ReadPhotoshopBrushes(Bytes file)
{
    Reader reader(file);
    const int version = reader.Short();
    if (version < 6)
    {
        return ReadOldBrushes(reader, version);
    }
    const int kind = reader.Short();
    std::vector<Picture> pictures;
    while (reader.Has(12) && pictures.empty())
    {
        const std::string_view mark = ToText(reader.Take(4));
        const std::string_view name = ToText(reader.Take(4));
        Require(mark == "8BIM"sv);
        const size_t length = reader.Long();
        const size_t end = reader.Place() + length;
        while (name == "samp"sv && reader.Place() + 4 < end && pictures.size() < kMostPictures)
        {
            const size_t size = reader.Long();
            const size_t next = reader.Place() + (size + 3) / 4 * 4;
            reader.Skip(reader.Byte()); // its name
            constexpr size_t kUnknown = 10;
            constexpr size_t kUnknownInNewer = 264;
            reader.Skip(kind == 1 ? kUnknown : kUnknownInNewer);
            pictures.push_back(ReadTip(reader));
            reader.GoTo(next);
        }
        reader.GoTo(end + (length & 1));
    }
    return pictures;
}

std::vector<Picture> ReadPhotoshopPatterns(Bytes file)
{
    constexpr int kGrey = 1;
    constexpr int kPalette = 2;
    constexpr int kColors = 3;
    Reader reader(file, 6);
    const uint32_t count = reader.Long();
    std::vector<Picture> pictures;
    for (uint32_t i = 0; i < count && pictures.size() < kMostPictures; ++i)
    {
        reader.Skip(4);
        const int kind = reader.Number();
        reader.Skip(4);
        reader.Skip(size_t{2} * reader.Long()); // its name
        reader.Skip(reader.Byte());
        const Bytes palette = kind == kPalette ? reader.Take(768) : Bytes();
        reader.Skip(kind == kPalette ? 4 : 0);
        Require(reader.Long() == 3);
        const size_t length = reader.Long();
        const size_t end = reader.Place() + length;
        const int top = reader.Number();
        const int left = reader.Number();
        const int bottom = reader.Number();
        const int right = reader.Number();
        reader.Skip(4);
        constexpr int kFarthest = 1 << 20;
        Require(top == 0 && left == 0 && bottom > 0 && right > 0 && bottom < kFarthest && right < kFarthest);
        Picture picture = MakePicture(right, bottom);
        const int channels = kind == kColors ? 3 : 1;
        for (int channel = 0; channel < channels && (kind == kGrey || kind == kPalette || kind == kColors); ++channel)
        {
            if (reader.Long() == 0)
            {
                continue;
            }
            const size_t size = reader.Long();
            const size_t next = reader.Place() + size;
            reader.Skip(4 + 16);
            const size_t depth = reader.Short() / 8u;
            const bool isPacked = reader.Byte() != 0;
            Require(depth == 1 || depth == 2);
            const std::vector<uint8_t> values =
                ReadRows(reader, static_cast<size_t>(right) * depth, static_cast<size_t>(bottom), isPacked);
            for (size_t pixel = 0; pixel < picture.pixels.size() / 4; ++pixel)
            {
                const uint8_t value = values[pixel * depth];
                uint8_t* const target = &picture.pixels[4 * pixel];
                for (size_t each = 0; each < 3; ++each)
                {
                    const bool isHere = kind != kColors || each == 2 - static_cast<size_t>(channel);
                    target[each] = !isHere ? target[each] : kind == kPalette ? palette[3 * value + 2 - each] : value;
                }
            }
            reader.GoTo(next);
        }
        pictures.push_back(WithoutDetails(picture));
        reader.GoTo(end);
    }
    return pictures;
}

// --- GIMP -----------------------------------------------------------------------------------------------------------

constexpr size_t kGimpHead = 20;

// A brush or a pattern: the length of what is in front, the version, the width, the height, and how many bytes a pixel
// has. Reads one of them, and goes behind it.
Picture ReadGimpPicture(Reader& reader, bool isBrush)
{
    const size_t begin = reader.Place();
    const size_t head = reader.Long();
    reader.Skip(4);
    const int width = reader.Number();
    const int height = reader.Number();
    const size_t depth = reader.Long();
    Require(head >= kGimpHead && head < 10'000 && depth >= 1 && depth <= 4);
    reader.GoTo(begin + head);
    Picture picture = MakePicture(width, height);
    const Bytes values = reader.Take(picture.pixels.size() / 4 * depth);
    picture.hasAlpha = depth == 2 || depth == 4;
    for (size_t i = 0; i < picture.pixels.size() / 4; ++i)
    {
        const uint8_t* const source = &values[i * depth];
        uint8_t* const target = &picture.pixels[4 * i];
        for (size_t channel = 0; channel < 3; ++channel)
        {
            const uint8_t value = depth < 3 ? source[0] : source[2 - channel];
            target[channel] = depth == 1 && isBrush ? static_cast<uint8_t>(255 - value) : value;
        }
        target[3] = picture.hasAlpha ? source[depth - 1] : uint8_t{255};
    }
    return picture;
}

// A brush that changes while somebody paints. Two lines of text are in front of all of its pictures.
std::vector<Picture> ReadPipe(Bytes file)
{
    const std::string_view text = ToText(file);
    const size_t second = text.find('\n');
    const size_t end = second == text.npos ? second : text.find('\n', second + 1);
    Require(end != text.npos);
    int count = 0;
    std::from_chars(text.data() + second + 1, text.data() + end, count);
    Reader reader(file, end + 1);
    std::vector<Picture> pictures;
    for (int i = 0; i < count && pictures.size() < kMostPictures && reader.Has(kGimpHead); ++i)
    {
        pictures.push_back(WithoutDetails(ReadGimpPicture(reader, true)));
    }
    return pictures;
}

bool IsPipe(std::string_view text) noexcept
{
    const size_t place = text.find(" ncells:"sv);
    return place != text.npos && std::ranges::count(text.substr(0, place), '\n') == 1;
}

// --- Colours --------------------------------------------------------------------------------------------------------

// Red, green and blue between 0 and 1
using Color = std::array<float, 3>;

Color FromInks(float cyan, float magenta, float yellow, float black) noexcept
{
    return {(1 - cyan) * (1 - black), (1 - magenta) * (1 - black), (1 - yellow) * (1 - black)};
}

Color FromLab(float light, float a, float b) noexcept
{
    const auto open = [](float value) {
        constexpr float kEdge = 6.0f / 29;
        return value > kEdge ? value * value * value : 3 * kEdge * kEdge * (value - 4.0f / 29);
    };
    const float middle = (light + 16) / 116;
    const float x = 0.9643f * open(middle + a / 500);
    const float y = open(middle);
    const float z = 0.8251f * open(middle - b / 200);
    const auto close = [](float value) {
        value = std::clamp(value, 0.0f, 1.0f);
        return value <= 0.0031308f ? 12.92f * value : 1.055f * std::pow(value, 1 / 2.4f) - 0.055f;
    };
    return {close(3.1339f * x - 1.6169f * y - 0.4906f * z), close(-0.9785f * x + 1.9160f * y + 0.0333f * z),
            close(0.0720f * x - 0.2290f * y + 1.4057f * z)};
}

Color FromHue(float hue, float saturation, float brightness) noexcept
{
    const auto channel = [&](float place) {
        const float around = std::fmod(place + hue * 6, 6.0f);
        return brightness * (1 - saturation * std::clamp(std::min(around, 4 - around), 0.0f, 1.0f));
    };
    return {channel(5), channel(3), channel(1)};
}

// Adobe Swatch Exchange: pieces with a kind and a length. Names are written with two bytes for each letter.
std::vector<Color> ReadSwatches(Bytes file)
{
    constexpr uint16_t kColor = 1;
    constexpr uint16_t kGroup = 0xc001;
    Reader reader(file, 12);
    std::vector<Color> colors;
    while (reader.Has(6))
    {
        const uint16_t kind = reader.Short();
        const size_t length = reader.Long();
        const size_t end = reader.Place() + length;
        if (kind == kGroup)
        {
            reader.Skip(size_t{2} * reader.Short()); // Some programs count what is in a group as a part of it.
            continue;
        }
        if (kind == kColor)
        {
            reader.Skip(size_t{2} * reader.Short());
            const char model = ToText(reader.Take(4))[0];
            const bool isGrey = model == 'G' || model == 'g';
            const float first = reader.Real();
            const float second = isGrey ? first : reader.Real();
            const float third = isGrey ? first : reader.Real();
            colors.push_back(model == 'C'   ? FromInks(first, second, third, reader.Real())
                             : model == 'L' ? FromLab(100 * first, second, third)
                                            : Color{first, second, third});
        }
        reader.GoTo(end);
    }
    return colors;
}

// Every colour of Photoshop has a kind and four numbers.
std::vector<Color> ReadPhotoshopColors(Bytes file)
{
    Reader reader(file, 2);
    const int count = reader.Short();
    std::vector<Color> colors;
    for (int i = 0; i < count; ++i)
    {
        const int kind = reader.Short();
        std::array<float, 4> numbers{};
        std::ranges::for_each(numbers, [&](float& number) { number = reader.Short(); });
        const auto& [one, two, three, four] = numbers;
        constexpr float kAll = 65'535;
        const auto toSigned = [](float number) { return (number >= 32'768 ? number - 65'536 : number) / 100; };
        switch (kind)
        {
        case 0:
            colors.push_back({one / kAll, two / kAll, three / kAll});
            break;
        case 1:
            colors.push_back(FromHue(one / kAll, two / kAll, three / kAll));
            break;
        case 2:
            colors.push_back(FromInks(1 - one / kAll, 1 - two / kAll, 1 - three / kAll, 1 - four / kAll));
            break;
        case 7:
            colors.push_back(FromLab(one / 100, toSigned(two), toSigned(three)));
            break;
        case 8:
            colors.push_back({1 - one / 10'000, 1 - one / 10'000, 1 - one / 10'000});
            break;
        default:
            break; // the numbers of a maker of colours
        }
    }
    return colors;
}

// 256 colours, and sometimes how many of them are used
std::vector<Color> ReadColorTable(Bytes file)
{
    constexpr size_t kTable = 768;
    Require(file.size() == kTable || file.size() == kTable + 4);
    const size_t count = file.size() > kTable ? Reader(file, kTable).Short() : 256;
    std::vector<Color> colors;
    for (size_t i = 0; i < (count == 0 ? 256 : std::min<size_t>(count, 256)); ++i)
    {
        colors.push_back({static_cast<float>(file[3 * i]) / 255, static_cast<float>(file[3 * i + 1]) / 255,
                          static_cast<float>(file[3 * i + 2]) / 255});
    }
    return colors;
}

// Lines with three numbers and a name, by GIMP and Inkscape
std::vector<Color> ReadPalette(Bytes file)
{
    std::vector<Color> colors;
    std::string_view text = ToText(file);
    while (!text.empty())
    {
        const std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        Color color{};
        const char* place = line.data();
        const char* const end = line.data() + line.size();
        size_t channel = 0;
        for (; channel < color.size(); ++channel)
        {
            place = std::find_if(place, end, [](char letter) { return letter != ' ' && letter != '\t'; });
            int value = 0;
            const auto [behind, error] = std::from_chars(place, end, value);
            if (error != std::errc())
            {
                break;
            }
            color[channel] = static_cast<float>(value) / 255;
            place = behind;
        }
        if (channel == color.size())
        {
            colors.push_back(color);
        }
    }
    return colors;
}

// Squares beside each other
std::unique_ptr<PictureReader> ShowColors(const std::vector<Color>& colors)
{
    constexpr size_t kMost = 1024;
    constexpr int kSide = 512;
    Require(!colors.empty());
    const int count = static_cast<int>(std::min(colors.size(), kMost));
    const int inRow = static_cast<int>(std::ceil(std::sqrt(static_cast<float>(count))));
    const int cell = kSide / inRow;
    const int rows = (count + inRow - 1) / inRow;
    Picture picture = MakePicture(inRow * cell, rows * cell);
    for (int y = 0; y < picture.height; ++y)
    {
        for (int x = 0; x < picture.width; ++x)
        {
            const int index = y / cell * inRow + x / cell;
            uint8_t* const pixel = &picture.pixels[size_t{4} * (static_cast<size_t>(y) * picture.width + x)];
            for (size_t channel = 0; channel < 3 && index < count; ++channel)
            {
                const float value = colors[static_cast<size_t>(index)][2 - channel];
                pixel[channel] = static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255 + 0.5f);
            }
        }
    }
    auto collage = std::make_unique<Collage>(picture.width, picture.height);
    collage->Add(picture);
    return collage;
}

// --- All of them ----------------------------------------------------------------------------------------------------

struct Kind
{
    bool (*isIt)(std::string_view beginning);
    std::vector<Picture> (*readPictures)(Bytes file) = nullptr;
    std::vector<Color> (*readColors)(Bytes file) = nullptr;
    const wchar_t* ending = nullptr; // of the name, if the file does not say clearly what it is
};

constexpr Kind kKinds[] = {
    {[](std::string_view text) {
         return text.size() > 8 && text.starts_with('\0') && text[1] >= 6 && text[1] <= 10 &&
                text.substr(4, 4) == "8BIM"sv;
     },
     ReadPhotoshopBrushes},
    {[](std::string_view text) { return text.starts_with("\0\1"sv) || text.starts_with("\0\2"sv); },
     ReadPhotoshopBrushes, nullptr, L".abr"},
    {[](std::string_view text) { return text.starts_with("8BPT"sv); }, ReadPhotoshopPatterns},
    {[](std::string_view text) { return text.size() > kGimpHead && text.substr(kGimpHead).starts_with("GIMP"sv); },
     [](Bytes file) {
         Reader reader(file);
         return std::vector{ReadGimpPicture(reader, true)};
     }},
    {[](std::string_view text) { return text.size() > kGimpHead && text.substr(4).starts_with("\0\0\0\1"sv); },
     [](Bytes file) {
         Reader reader(file);
         return std::vector{ReadGimpPicture(reader, true)};
     },
     nullptr, L".gbr"},
    {[](std::string_view text) { return text.size() > kGimpHead && text.substr(kGimpHead).starts_with("GPAT"sv); },
     [](Bytes file) {
         Reader reader(file);
         return std::vector{ReadGimpPicture(reader, false)};
     }},
    {IsPipe, ReadPipe},
    {[](std::string_view text) { return text.starts_with("ASEF"sv); }, nullptr, ReadSwatches},
    {[](std::string_view text) { return text.starts_with("GIMP Palette"sv); }, nullptr, ReadPalette},
    {[](std::string_view text) { return text.starts_with("\0\1"sv) || text.starts_with("\0\2"sv); }, nullptr,
     ReadPhotoshopColors, L".aco"},
    {[](std::string_view) { return true; }, nullptr, ReadColorTable, L".act"},
};

const Kind* FindKind(Bytes beginning, const wchar_t* name) noexcept
{
    const wchar_t* const ending = name ? PathFindExtensionW(name) : L"";
    const auto found = std::ranges::find_if(kKinds, [&](const Kind& kind) {
        return (!kind.ending || _wcsicmp(kind.ending, ending) == 0) && kind.isIt(ToText(beginning));
    });
    return found != std::end(kKinds) ? found : nullptr;
}

} // namespace

bool IsBrush(Bytes beginning, const wchar_t* name) noexcept
{
    return FindKind(beginning, name) != nullptr;
}

std::unique_ptr<PictureReader> OpenBrushes(const std::vector<uint8_t>& file, const wchar_t* name)
{
    const Kind* const kind = FindKind(file, name);
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, kind);
    return kind->readColors ? ShowColors(kind->readColors(file))
                            : ShowTogether(kind->readPictures(file), kMostPictures, kPaper);
}

std::unique_ptr<PictureReader> OpenBrushes(const ZipFile& archive)
{
    if (const ZipFile::Entry* const entry = archive.Find("Swatches.json"))
    {
        const std::vector<uint8_t> text = archive.Extract(*entry);
        const Json root = Json::Parse(ToText(text));
        std::vector<Color> colors;
        for (const Json& palette : root["swatches"].IsNothing() ? root.Items() : std::span(&root, 1))
        {
            for (const Json& color : palette["swatches"].Items())
            {
                if (!color["hue"].IsNothing())
                {
                    colors.push_back(FromHue(static_cast<float>(color["hue"].Number()),
                                             static_cast<float>(color["saturation"].Number()),
                                             static_cast<float>(color["brightness"].Number())));
                }
            }
        }
        return ShowColors(colors);
    }
    if (!archive.Find("brushset.plist") && !archive.Find("Brush.archive"))
    {
        return nullptr;
    }
    // Each of several brushes has a folder with a stroke. If there is only one, it also remembers how it was at first.
    const bool isOne = archive.Find("QuickLook/Thumbnail.png") != nullptr;
    std::vector<Picture> pictures;
    for (const ZipFile::Entry& entry : archive.Entries())
    {
        const bool isStroke = entry.name.ends_with("/QuickLook/Thumbnail.png"sv);
        if (isOne ? entry.name == "QuickLook/Thumbnail.png"sv : isStroke && pictures.size() < kMostPictures)
        {
            pictures.push_back(OpenPicture(archive.Extract(entry))->Decode());
        }
    }
    return ShowTogether(pictures, kMostPictures, kDarkPaper);
}

} // namespace lc
