#include "pch.h"

#include "image/splat_file.h"
#include "common/json.h"
#include "image/half.h"
#include "image/open_picture.h"
#include "image/zip_file.h"

#include <algorithm>
#include <charconv>
#include <cmath>

#include <wincodec.h>
#include <zlib.h>
#include <zstd.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Bytes = std::vector<uint8_t>;
using Splat = Splats::Splat;

constexpr size_t kMostSplats = 12'000'000;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

template <typename Number>
Number At(std::span<const uint8_t> data, size_t place)
{
    Number number{};
    Require(place <= data.size() && sizeof(number) <= data.size() - place);
    memcpy(&number, &data[place], sizeof(number));
    return number;
}

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

uint8_t ToByte(float share) noexcept
{
    return share > 0 ? static_cast<uint8_t>(std::min(share, 1.0f) * 255 + 0.5f) : uint8_t{0};
}

// The colour from all sides is stored as the first of the spherical harmonics.
uint8_t FromHarmonic(float number) noexcept
{
    return ToByte(0.5f + 0.28209479f * number);
}

std::array<int8_t, 4> ToTurn(float x, float y, float z, float w) noexcept
{
    const float length = std::sqrt(x * x + y * y + z * z + w * w);
    if (!(length > 0) || !std::isfinite(length))
    {
        return {0, 0, 0, 127};
    }
    const auto toByte = [&](float number) { return static_cast<int8_t>(std::lround(number / length * 127)); };
    return {toByte(x), toByte(y), toByte(z), toByte(w)};
}

// Only three of the four numbers are stored, and the largest one is what is missing. The one for the angle comes first
// or last.
std::array<int8_t, 4> ToTurn(const std::array<float, 3>& numbers, size_t largest, bool isAngleFirst) noexcept
{
    std::array<float, 4> all{};
    float rest = 1;
    size_t next = 0;
    for (size_t i = 0; i < 4; ++i)
    {
        if (i != largest)
        {
            all[i] = numbers[next++];
            rest -= all[i] * all[i];
        }
    }
    all[largest] = std::sqrt(std::max(rest, 0.0f));
    return isAngleFirst ? ToTurn(all[1], all[2], all[3], all[0]) : ToTurn(all[0], all[1], all[2], all[3]);
}

Bytes Read(AVIOContext* file, int64_t place, int64_t length)
{
    const int64_t size = avio_size(file);
    Require(place >= 0 && length >= 0 && place <= size && length <= INT_MAX);
    Bytes data(static_cast<size_t>(std::min(length, size - place)));
    Require(avio_seek(file, place, SEEK_SET) >= 0);
    const int read = avio_read(file, data.data(), static_cast<int>(data.size()));
    data.resize(static_cast<size_t>(std::max(read, 0)));
    return data;
}

Bytes ReadAll(AVIOContext* file)
{
    constexpr int64_t kLargest = 512 * 1024 * 1024;
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), avio_size(file) > kLargest);
    return Read(file, 0, kLargest);
}

// --- .splat ----------------------------------------------------------------------------------------------------------

// There is nothing in front of the first one. So only the name says what it is.
Splats ReadPlain(std::span<const uint8_t> file)
{
    constexpr size_t kSize = 32;
    Require(file.size() >= kSize && file.size() / kSize <= kMostSplats);
    Splats all;
    all.splats.resize(file.size() / kSize);
    size_t strange = 0;
    for (size_t i = 0; i < all.splats.size(); ++i)
    {
        const std::span<const uint8_t> data = file.subspan(i * kSize, kSize);
        Splat& splat = all.splats[i];
        memcpy(splat.place.data(), &data[0], sizeof(splat.place));
        memcpy(splat.size.data(), &data[12], sizeof(splat.size));
        memcpy(splat.color.data(), &data[24], sizeof(splat.color));
        for (size_t j = 0; j < 4; ++j)
        {
            splat.turn[(j + 3) % 4] = static_cast<int8_t>(std::max(data[28 + j] - 128, -127));
        }
        constexpr float kFar = 1e9f;
        const auto isPlausible = [](float number) { return std::abs(number) < kFar; };
        const bool isRight = std::ranges::all_of(splat.place, isPlausible) &&
                             std::ranges::all_of(splat.size, [](float size) { return size >= 0 && size < kFar; });
        strange += isRight ? 0 : 1;
    }
    Require(strange < 1 + all.splats.size() / 20);
    return all;
}

// --- .spz ------------------------------------------------------------------------------------------------------------

constexpr std::string_view kSpzMark = "NGSP";

Bytes Unzip(std::span<const uint8_t> packed)
{
    constexpr size_t kPart = 1 << 20;
    constexpr size_t kLargest = 1024 * 1024 * 1024;
    Bytes data;
    z_stream stream{};
    THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK);
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = const_cast<uint8_t*>(packed.data());
    stream.avail_in = static_cast<uInt>(packed.size());
    int result = Z_OK;
    while (result == Z_OK && data.size() < kLargest)
    {
        const size_t before = data.size();
        data.resize(before + kPart);
        stream.next_out = &data[before];
        stream.avail_out = static_cast<uInt>(kPart);
        result = inflate(&stream, Z_NO_FLUSH);
        data.resize(data.size() - stream.avail_out);
    }
    return data; // What is left of a damaged one can be enough.
}

// The same numbers of all splats are beside each other: places, opacities, colours, sizes and directions.
Splats ReadSpz(std::span<const uint8_t> file)
{
    Bytes data;
    if (!ToText(file).starts_with(kSpzMark))
    {
        data = Unzip(file);
        file = data;
    }
    Require(file.size() >= 32 && ToText(file).starts_with(kSpzMark));
    const auto version = At<uint32_t>(file, 4);
    const auto count = size_t{At<uint32_t>(file, 8)};
    const int fraction = file[13];
    Require(version >= 1 && version <= 4 && count > 0 && count <= kMostSplats && fraction < 24);
    const size_t placeSize = version == 1 ? 6 : 9;
    const size_t turnSize = version >= 3 ? 4 : 3;
    const std::array<size_t, 5> sizes = {placeSize, 1, 3, 3, turnSize};
    std::array<std::span<const uint8_t>, 5> parts;
    std::array<Bytes, 5> unpacked;
    size_t place = version < 4 ? 16 : At<uint32_t>(file, 16);
    size_t begin = place + size_t{file[15]} * 16; // of the packed parts
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const size_t size = sizes[i] * count;
        if (version < 4)
        {
            Require(place <= file.size() && size <= file.size() - place);
            parts[i] = file.subspan(place, size);
            place += size;
            continue;
        }
        const auto packed = At<uint64_t>(file, place + 16 * i);
        Require(begin <= file.size() && packed <= file.size() - begin);
        unpacked[i].resize(size);
        const size_t length = ZSTD_decompress(unpacked[i].data(), size, &file[begin], static_cast<size_t>(packed));
        Require(!ZSTD_isError(length) && length == size);
        parts[i] = unpacked[i];
        begin += static_cast<size_t>(packed);
    }
    Splats all{.isUpright = true};
    all.splats.resize(count);
    const auto& [places, opacities, colors, scales, turns] = parts;
    const float unit = 1 / static_cast<float>(1 << fraction);
    for (size_t i = 0; i < count; ++i)
    {
        Splat& splat = all.splats[i];
        for (size_t axis = 0; axis < 3; ++axis)
        {
            const uint8_t* const number = &places[(3 * i + axis) * placeSize / 3];
            // The highest of the three bytes has the sign.
            splat.place[axis] =
                version == 1 ? HalfToFloat(static_cast<uint16_t>(number[0] | number[1] << 8))
                             : static_cast<float>((number[0] | number[1] << 8 | number[2] << 16) << 8 >> 8) * unit;
            splat.size[axis] = std::exp(static_cast<float>(scales[3 * i + axis]) / 16 - 10);
            splat.color[axis] = FromHarmonic((static_cast<float>(colors[3 * i + axis]) / 255 - 0.5f) / 0.15f);
        }
        splat.color[3] = opacities[i];
        const uint8_t* const turn = &turns[i * turnSize];
        if (version < 3)
        {
            const auto toNumber = [](uint8_t byte) { return static_cast<float>(byte) / 127.5f - 1; };
            splat.turn = ToTurn({toNumber(turn[0]), toNumber(turn[1]), toNumber(turn[2])}, 3, false);
            continue;
        }
        const auto bits = At<uint32_t>(turns, i * turnSize);
        std::array<float, 3> numbers{};
        for (size_t j = 0; j < 3; ++j)
        {
            const uint32_t part = bits >> (20 - 10 * j) & 0x3ff;
            const float length = static_cast<float>(part & 0x1ff) / 511 * std::sqrt(0.5f);
            numbers[j] = (part & 0x200) != 0 ? -length : length;
        }
        splat.turn = ToTurn(numbers, bits >> 30, false);
    }
    return all;
}

// --- .ksplat ---------------------------------------------------------------------------------------------------------

constexpr size_t kKsplatHeader = 4096;
constexpr size_t kKsplatSection = 1024;

bool IsKsplat(std::span<const uint8_t> beginning, int64_t size) noexcept
{
    if (beginning.size() < 44 || size < static_cast<int64_t>(kKsplatHeader + kKsplatSection))
    {
        return false;
    }
    const auto numberAt = [&](size_t place) {
        return beginning[place] | beginning[place + 1] << 8 | beginning[place + 2] << 16 | beginning[place + 3] << 24;
    };
    const int most = numberAt(4);
    const int sections = numberAt(8);
    const int count = numberAt(16);
    return beginning[0] == 0 && beginning[1] == 1 && beginning[2] == 0 && beginning[3] == 0 && most > 0 &&
           most < 10'000 && sections <= most && sections >= 0 && count > 0 && beginning[20] <= 2 && beginning[21] == 0;
}

Splats ReadKsplat(std::span<const uint8_t> file)
{
    const auto sections = size_t{At<uint32_t>(file, 4)};
    const bool isPacked = At<uint16_t>(file, 20) > 0;
    const bool hasSmallHarmonics = At<uint16_t>(file, 20) == 2;
    size_t begin = kKsplatHeader + sections * kKsplatSection;
    Splats all;
    for (size_t section = 0; section < sections; ++section)
    {
        const std::span<const uint8_t> header =
            file.subspan(std::min(kKsplatHeader + section * kKsplatSection, file.size()));
        const auto count = size_t{At<uint32_t>(header, 0)};
        const auto most = size_t{At<uint32_t>(header, 4)};
        const auto inBucket = size_t{At<uint32_t>(header, 8)};
        const auto buckets = size_t{At<uint32_t>(header, 12)};
        const auto width = At<float>(header, 16);
        const auto bucketSize = size_t{At<uint16_t>(header, 20)};
        const auto range = At<uint32_t>(header, 24);
        const auto whole = size_t{At<uint32_t>(header, 32)};
        const auto others = size_t{At<uint32_t>(header, 36)};
        const auto degree = size_t{At<uint16_t>(header, 40)};
        Require(count <= kMostSplats && most <= kMostSplats && buckets <= kMostSplats && others <= buckets &&
                degree <= 3);
        constexpr std::array<size_t, 4> kHarmonics = {0, 9, 24, 45};
        const size_t numberSize = isPacked ? 2 : 4;
        const size_t harmonics = kHarmonics[degree] * (hasSmallHarmonics ? 1 : numberSize);
        const size_t stride = 10 * numberSize + 4 + harmonics;
        const size_t middles = begin + 4 * others;
        const size_t splats = middles + bucketSize * buckets;
        Require(splats <= file.size() && count <= (file.size() - splats) / stride &&
                all.splats.size() + count <= kMostSplats);
        const auto middle = static_cast<float>(range > 0 ? range : 32767);
        size_t next = 0;
        for (size_t bucket = 0; next < count; ++bucket)
        {
            // Those that are near each other are together, and only say where they are around the middle of all.
            Require(!isPacked || bucket < whole + others);
            const size_t size = !isPacked        ? count
                                : bucket < whole ? inBucket
                                                 : At<uint32_t>(file, begin + 4 * (bucket - whole));
            for (const size_t end = next + std::min(size, count - next); next < end; ++next)
            {
                const std::span<const uint8_t> data = file.subspan(splats + next * stride, stride);
                const auto numberAt = [&](size_t index) {
                    return isPacked ? HalfToFloat(At<uint16_t>(data, index * 2)) : At<float>(data, index * 4);
                };
                Splat splat;
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    const auto away = isPacked ? static_cast<float>(At<uint16_t>(data, axis * 2)) - middle : 0;
                    splat.place[axis] =
                        isPacked ? away * width / 2 / middle + At<float>(file, middles + bucket * bucketSize + 4 * axis)
                                 : numberAt(axis);
                    splat.size[axis] = numberAt(3 + axis);
                }
                splat.turn = ToTurn(numberAt(7), numberAt(8), numberAt(9), numberAt(6));
                memcpy(splat.color.data(), &data[10 * numberSize], sizeof(splat.color));
                all.splats.push_back(splat);
            }
        }
        begin = splats + most * stride;
    }
    return all;
}

// --- .ply ------------------------------------------------------------------------------------------------------------

struct Element
{
    std::string_view name;
    size_t count = 0;
    size_t size = 0;                                         // of one of them, in bytes
    std::vector<std::pair<std::string_view, size_t>> places; // of all of its numbers
    bool isPlain = true;                                     // All numbers have 32 bits, and there are no lists.

    // Where a number is. The end if there is none.
    size_t Find(std::string_view number) const noexcept
    {
        const auto found = std::ranges::find(places, number, &std::pair<std::string_view, size_t>::first);
        return found != places.end() ? found->second : SIZE_MAX;
    }
    bool Has(std::initializer_list<std::string_view> numbers) const noexcept
    {
        return isPlain && std::ranges::all_of(numbers, [&](std::string_view each) { return Find(each) != SIZE_MAX; });
    }
};

std::vector<Element> ReadElements(std::string_view header)
{
    std::vector<Element> elements;
    while (!header.empty())
    {
        std::string_view line = header.substr(0, header.find('\n'));
        header.remove_prefix(std::min(line.size() + 1, header.size()));
        const auto next = [&] {
            line.remove_prefix(std::min(line.find_first_not_of(" \t\r"), line.size()));
            const std::string_view word = line.substr(0, line.find_first_of(" \t\r"));
            line.remove_prefix(word.size());
            return word;
        };
        const std::string_view kind = next();
        if (kind == "element"sv)
        {
            Element& element = elements.emplace_back();
            element.name = next();
            const std::string_view number = next();
            std::from_chars(number.data(), number.data() + number.size(), element.count);
        }
        else if (kind == "property"sv && !elements.empty())
        {
            Element& element = elements.back();
            const std::string_view type = next();
            const bool isLarge = type == "float"sv || type == "float32"sv || type == "uint"sv || type == "uint32"sv ||
                                 type == "int"sv || type == "int32"sv;
            const bool isByte = type == "uchar"sv || type == "uint8"sv || type == "char"sv || type == "int8"sv;
            element.places.emplace_back(next(), element.size);
            element.size += isLarge ? 4 : 1;
            element.isPlain = element.isPlain && (isLarge || isByte);
        }
    }
    return elements;
}

// The size of what is in front of the numbers. 0 if it is something else.
size_t FindEndOfHeader(std::string_view beginning) noexcept
{
    constexpr std::string_view kEnd = "end_header\n";
    const bool isPly = beginning.starts_with("ply"sv) && beginning.find("format binary_little_endian"sv) < 100;
    const size_t end = isPly ? beginning.find(kEnd) : beginning.npos;
    const std::string_view header = beginning.substr(0, end);
    const bool isScan = header.find("f_dc_0"sv) != header.npos || header.find("packed_position"sv) != header.npos;
    return end != beginning.npos && isScan ? end + kEnd.size() : 0;
}

// Calls back with every one of them, so that a large file does not have to be read at once.
template <typename Work>
void ForEach(AVIOContext* file, int64_t begin, const Element& element, const Work& work)
{
    constexpr size_t kTogether = 65536;
    for (size_t i = 0; i < element.count; i += kTogether)
    {
        const size_t count = std::min(kTogether, element.count - i);
        const Bytes data =
            Read(file, begin + static_cast<int64_t>(i * element.size), static_cast<int64_t>(count * element.size));
        for (size_t j = 0; j < count && (j + 1) * element.size <= data.size(); ++j)
        {
            work(i + j, std::span(data).subspan(j * element.size, element.size));
        }
    }
}

// 256 of them have the smallest and the largest numbers in common, and say what is between them with few bits.
Splats ReadPackedPly(AVIOContext* file, int64_t begin, const Element& chunks, const Element& vertices)
{
    struct Range
    {
        float least = 0;
        float most = 1;

        float At(float share) const noexcept { return least + (most - least) * share; }
    };
    using Ranges = std::array<Range, 9>; // of places, sizes and colours
    constexpr std::array<std::string_view, 9> kNames = {"x", "y", "z", "scale_x", "scale_y", "scale_z", "r", "g", "b"};
    const bool hasColors = chunks.Has({"min_r", "min_g", "min_b", "max_r", "max_g", "max_b"});
    std::vector<Ranges> ranges;
    ForEach(file, begin, chunks, [&](size_t, std::span<const uint8_t> data) {
        Ranges& all = ranges.emplace_back();
        for (size_t i = 0; i < (hasColors ? kNames.size() : 6); ++i)
        {
            all[i] = {At<float>(data, chunks.Find("min_" + std::string(kNames[i]))),
                      At<float>(data, chunks.Find("max_" + std::string(kNames[i])))};
        }
    });
    Splats all;
    all.splats.reserve(vertices.count);
    const std::array<size_t, 4> places = {vertices.Find("packed_position"), vertices.Find("packed_scale"),
                                          vertices.Find("packed_rotation"), vertices.Find("packed_color")};
    begin += static_cast<int64_t>(chunks.count * chunks.size);
    ForEach(file, begin, vertices, [&](size_t index, std::span<const uint8_t> data) {
        constexpr size_t kTogether = 256;
        Require(index / kTogether < ranges.size());
        const Ranges& range = ranges[index / kTogether];
        const auto sharesOf = [](uint32_t bits) {
            return std::array{static_cast<float>(bits >> 21) / 2047, static_cast<float>(bits >> 11 & 1023) / 1023,
                              static_cast<float>(bits & 2047) / 2047};
        };
        const auto place = sharesOf(At<uint32_t>(data, places[0]));
        const auto size = sharesOf(At<uint32_t>(data, places[1]));
        const auto turn = At<uint32_t>(data, places[2]);
        const auto color = At<uint32_t>(data, places[3]);
        Splat splat;
        std::array<float, 3> numbers{};
        for (size_t i = 0; i < 3; ++i)
        {
            splat.place[i] = range[i].At(place[i]);
            splat.size[i] = std::exp(range[3 + i].At(size[i]));
            splat.color[i] = ToByte(range[6 + i].At(static_cast<float>(color >> (24 - 8 * i) & 255) / 255));
            numbers[i] = (static_cast<float>(turn >> (20 - 10 * i) & 1023) / 1023 - 0.5f) * std::sqrt(2.0f);
        }
        splat.color[3] = static_cast<uint8_t>(color);
        splat.turn = ToTurn(numbers, turn >> 30, true);
        all.splats.push_back(splat);
    });
    return all;
}

Splats ReadPlainPly(AVIOContext* file, int64_t begin, const Element& vertices)
{
    const auto find = [&](std::initializer_list<std::string_view> names) {
        std::vector<size_t> places;
        std::ranges::transform(names, std::back_inserter(places),
                               [&](std::string_view name) { return vertices.Find(name); });
        return places;
    };
    const std::vector<size_t> places = find({"x", "y", "z"});
    const std::vector<size_t> sizes = find({"scale_0", "scale_1", "scale_2"}); // Flat ones only have two.
    const std::vector<size_t> turns = find({"rot_1", "rot_2", "rot_3", "rot_0"});
    const std::vector<size_t> colors = find({"f_dc_0", "f_dc_1", "f_dc_2"});
    const size_t opacity = vertices.Find("opacity");
    Splats all;
    all.splats.reserve(vertices.count);
    ForEach(file, begin, vertices, [&](size_t, std::span<const uint8_t> data) {
        Splat splat;
        for (size_t i = 0; i < 3; ++i)
        {
            splat.place[i] = At<float>(data, places[i]);
            splat.size[i] = sizes[i] != SIZE_MAX ? std::exp(At<float>(data, sizes[i])) : 0;
            splat.color[i] = FromHarmonic(At<float>(data, colors[i]));
        }
        splat.color[3] = ToByte(1 / (1 + std::exp(-At<float>(data, opacity))));
        splat.turn = ToTurn(At<float>(data, turns[0]), At<float>(data, turns[1]), At<float>(data, turns[2]),
                            At<float>(data, turns[3]));
        all.splats.push_back(splat);
    });
    return all;
}

std::optional<Splats> ReadPly(AVIOContext* file, std::string_view beginning)
{
    const size_t end = FindEndOfHeader(beginning);
    const std::vector<Element> elements = ReadElements(beginning.substr(0, end));
    auto begin = static_cast<int64_t>(end);
    for (size_t i = 0; i < elements.size(); ++i)
    {
        const Element& element = elements[i];
        Require(element.count <= kMostSplats);
        const bool isNext = i + 1 < elements.size() && elements[i + 1].count <= kMostSplats;
        if (isNext &&
            element.Has({"min_x", "min_y", "min_z", "max_x", "max_y", "max_z", "min_scale_x", "min_scale_y",
                         "min_scale_z", "max_scale_x", "max_scale_y", "max_scale_z"}) &&
            elements[i + 1].Has({"packed_position", "packed_scale", "packed_rotation", "packed_color"}))
        {
            return ReadPackedPly(file, begin, element, elements[i + 1]);
        }
        if (element.Has({"x", "y", "z", "scale_0", "scale_1", "rot_0", "rot_1", "rot_2", "rot_3", "f_dc_0", "f_dc_1",
                         "f_dc_2", "opacity"}))
        {
            return ReadPlainPly(file, begin, element);
        }
        if (!element.isPlain)
        {
            break;
        }
        begin += static_cast<int64_t>(element.count * element.size);
    }
    return std::nullopt;
}

} // namespace

std::optional<Splats> ReadSplats(InputStream& input, const wchar_t* name)
{
    AVIOContext* const file = input.Context();
    constexpr int64_t kEnough = 16 * 1024;
    const Bytes beginning = Read(file, 0, kEnough);
    const std::string_view text = ToText(beginning);
    if (FindEndOfHeader(text) > 0)
    {
        return ReadPly(file, text);
    }
    const auto isCalled = [&](const wchar_t* ending) {
        const size_t length = name ? wcslen(name) : 0;
        const size_t size = wcslen(ending);
        return length >= size && _wcsicmp(name + length - size, ending) == 0;
    };
    const bool isZipped = text.starts_with("\x1f\x8b"sv);
    if (text.starts_with(kSpzMark) || (isZipped && isCalled(L".spz")))
    {
        return ReadSpz(ReadAll(file));
    }
    if (IsKsplat(beginning, avio_size(file)))
    {
        return ReadKsplat(ReadAll(file));
    }
    return isCalled(L".splat") ? std::optional(ReadPlain(ReadAll(file))) : std::nullopt;
}

bool HasSplats(const ZipFile& archive) noexcept
{
    return archive.Find("meta.json") && archive.Find("means_l.webp") && archive.Find("means_u.webp");
}

Splats ReadSplats(const ZipFile& archive)
{
    const ZipFile::Entry* const about = archive.Find("meta.json");
    Require(about != nullptr);
    const Bytes text = archive.Extract(*about);
    const Json root = Json::Parse(ToText(text));
    const size_t version = root["version"].Index(1);
    const size_t count = (version == 1 ? root["means"]["shape"][size_t{0}] : root["count"]).Index(0);
    Require(version <= 3 && count > 0 && count <= kMostSplats);
    const auto open = [&](const char* part, size_t index) {
        const std::string_view name = root[part]["files"][index].Text();
        const ZipFile::Entry* const entry = archive.Find(name);
        Require(entry != nullptr);
        Picture picture = OpenPicture(archive.Extract(*entry))->Decode();
        Require(picture.pixels.size() / 4 >= count);
        return picture;
    };
    const Picture low = open("means", 0);
    const Picture high = open("means", 1);
    const Picture sizes = open("scales", 0);
    const Picture turns = open("quats", 0);
    const Picture colors = open("sh0", 0);
    // What a byte stands for. Older files only say what the lowest and the highest one do, for every channel.
    const auto tableOf = [&](const char* part, size_t channel) {
        std::array<float, 256> table{};
        const Json& known = root[part]["codebook"];
        const auto least = static_cast<float>(root[part]["mins"][channel].Number());
        const auto most = static_cast<float>(root[part]["maxs"][channel].Number(1));
        for (size_t i = 0; i < table.size(); ++i)
        {
            table[i] = known.IsNothing() ? least + (most - least) * static_cast<float>(i) / 255
                                         : static_cast<float>(known[i].Number());
        }
        return table;
    };
    const std::array sizeTables = {tableOf("scales", 0), tableOf("scales", 1), tableOf("scales", 2)};
    const std::array colorTables = {tableOf("sh0", 0), tableOf("sh0", 1), tableOf("sh0", 2), tableOf("sh0", 3)};
    std::array<std::array<float, 2>, 3> ranges{};
    for (size_t axis = 0; axis < 3; ++axis)
    {
        ranges[axis] = {static_cast<float>(root["means"]["mins"][axis].Number()),
                        static_cast<float>(root["means"]["maxs"][axis].Number())};
    }
    Splats all;
    all.splats.resize(count);
    for (size_t i = 0; i < count; ++i)
    {
        Splat& splat = all.splats[i];
        std::array<float, 3> numbers{};
        for (size_t axis = 0; axis < 3; ++axis)
        {
            // The pixels have blue first.
            const size_t place = 4 * i + 2 - axis;
            const float share = static_cast<float>(low.pixels[place] | high.pixels[place] << 8) / 65535;
            const float number = ranges[axis][0] + (ranges[axis][1] - ranges[axis][0]) * share;
            splat.place[axis] = std::copysign(std::expm1(std::abs(number)), number);
            splat.size[axis] = std::exp(sizeTables[axis][sizes.pixels[place]]);
            splat.color[axis] = FromHarmonic(colorTables[axis][colors.pixels[place]]);
            numbers[axis] = version == 3 ? (static_cast<float>(turns.pixels[place]) - 128) / 127
                                         : (static_cast<float>(turns.pixels[place]) / 127.5f - 1) * std::sqrt(0.5f);
        }
        const auto opacity = static_cast<float>(colors.pixels[4 * i + 3]);
        splat.color[3] = version == 1   ? ToByte(1 / (1 + std::exp(-colorTables[3][colors.pixels[4 * i + 3]])))
                         : version == 2 ? colors.pixels[4 * i + 3]
                                        : ToByte(opacity * opacity / (204 * 204));
        if (version == 3)
        {
            // The length says how far it is turned around the direction.
            const auto [x, y, z] = numbers;
            const float length = std::sqrt(x * x + y * y + z * z);
            const float angle = 1.5707963f * length;
            const float scale = length > 0 ? std::sin(angle) / length : 0;
            splat.turn = ToTurn(x * scale, y * scale, z * scale, std::cos(angle));
        }
        else
        {
            splat.turn = ToTurn(numbers, std::max<size_t>(turns.pixels[4 * i + 3], 252) - 252, true);
        }
    }
    return all;
}

} // namespace lc
