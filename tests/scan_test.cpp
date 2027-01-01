// What scanners and phones make: points, and small clouds that look like a photo from every side. The tests write the
// same scan in every format, and it has to look the same.

#include "pch.h"

#include "image/previews.h"
#include "support/made_files.h"

#include <gtest/gtest.h>
#include <zlib.h>
#include <zstd.h>

#include <array>
#include <cmath>
#include <format>
#include <functional>

namespace lctest
{
namespace
{

using namespace std::string_literals;
using Point = std::array<float, 3>;

lc::Picture Draw(const std::string& file, const wchar_t* name, int size)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), name);
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode(size);
}

// Which colours are there, whatever light falls on it. 0 if nothing is there.
uint32_t HueAt(const lc::Picture& picture, int x, int y)
{
    const uint8_t* const pixel = &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)];
    const int brightest = std::max({pixel[0], pixel[1], pixel[2]});
    uint32_t hue = 0;
    for (int channel = 0; channel < 3; ++channel)
    {
        hue |= pixel[channel] > brightest / 2 ? 0xffu << 8 * channel : 0;
    }
    return pixel[3] > 100 ? hue : 0;
}

struct Splat
{
    Point place{};
    Point size{};
    std::array<float, 4> turn = {0, 0, 0, 1}; // The number for the angle comes last.
    std::array<float, 4> color{};
};

// The second axis goes up. One is at the left, one at the right, one below and one above.
const std::vector<Splat> kScan = {
    {{-1, 0, 0}, {0.5f, 0.15f, 0.3f}, {0, 0, 0.3826834f, 0.9238795f}, {1, 0, 0, 1}},
    {{1, 0.5f, 0}, {0.2f, 0.6f, 0.2f}, {0, 0, 0, 1}, {0, 1, 0, 0.9f}},
    {{0, -0.8f, 0.6f}, {0.4f, 0.1f, 0.4f}, {0.258819f, 0, 0, 0.9659258f}, {0, 0, 1, 1}},
    {{0, 0.6f, -0.5f}, {0.3f, 0.3f, 0.3f}, {0.5f, 0.5f, 0.5f, 0.5f}, {1, 1, 0, 0.8f}},
};

// In most formats, the second axis goes down, and the third one away from whoever looks at it.
Splat UpsideDown(const Splat& splat)
{
    const auto [x, y, z] = splat.place;
    const auto [a, b, c, w] = splat.turn;
    return {{x, -y, -z}, splat.size, {w, -c, b, -a}, splat.color};
}

uint8_t ToByte(float share)
{
    return static_cast<uint8_t>(std::clamp(share, 0.0f, 1.0f) * 255 + 0.5f);
}

float ToHarmonic(float share)
{
    return (share - 0.5f) / 0.28209479f;
}

// Which of the four numbers is the largest, and the other three. It has to be above 0.
std::pair<uint32_t, std::array<float, 3>> LeaveOutLargest(const std::array<float, 4>& numbers)
{
    size_t largest = 0;
    for (size_t i = 1; i < 4; ++i)
    {
        largest = std::abs(numbers[i]) > std::abs(numbers[largest]) + 1e-6f ? i : largest;
    }
    std::array<float, 3> others{};
    for (size_t i = 0, next = 0; i < 4; ++i)
    {
        if (i != largest)
        {
            others[next++] = numbers[largest] < 0 ? -numbers[i] : numbers[i];
        }
    }
    return {static_cast<uint32_t>(largest), others};
}

std::string MakeSplat()
{
    std::string file;
    for (const Splat& each : kScan)
    {
        const auto [place, size, turn, color] = UpsideDown(each);
        file += Bytes(place) + Bytes(size);
        for (const float number : color)
        {
            file += static_cast<char>(ToByte(number));
        }
        for (const float number : {turn[3], turn[0], turn[1], turn[2]})
        {
            file += static_cast<char>(static_cast<uint8_t>(std::clamp(number * 128 + 128, 0.0f, 255.0f)));
        }
    }
    return file;
}

std::string MakePly()
{
    std::string file = "ply\nformat binary_little_endian 1.0\ncomment a scan\nelement vertex 4\n";
    for (const char* name : {"x", "y", "z", "nx", "f_dc_0", "f_dc_1", "f_dc_2", "f_rest_0", "opacity", "scale_0",
                             "scale_1", "scale_2", "rot_0", "rot_1", "rot_2", "rot_3"})
    {
        file += "property float "s + name + "\n";
    }
    file += "end_header\n";
    for (const Splat& each : kScan)
    {
        const auto [place, size, turn, color] = UpsideDown(each);
        const float opacity = color[3] < 1 ? std::log(color[3] / (1 - color[3])) : 20;
        file += Bytes(place) + Bytes(0.0f) + Bytes(ToHarmonic(color[0])) + Bytes(ToHarmonic(color[1])) +
                Bytes(ToHarmonic(color[2])) + Bytes(0.0f) + Bytes(opacity) + Bytes(std::log(size[0])) +
                Bytes(std::log(size[1])) + Bytes(std::log(size[2])) + Bytes(turn[3]) + Bytes(turn[0]) + Bytes(turn[1]) +
                Bytes(turn[2]);
    }
    return file;
}

std::string MakePackedPly()
{
    std::string file = "ply\nformat binary_little_endian 1.0\nelement chunk 1\n";
    for (const char* name : {"min_x", "min_y", "min_z", "max_x", "max_y", "max_z", "min_scale_x", "min_scale_y",
                             "min_scale_z", "max_scale_x", "max_scale_y", "max_scale_z"})
    {
        file += "property float "s + name + "\n";
    }
    file +=
        "element vertex 4\nproperty uint packed_position\nproperty uint packed_rotation\nproperty uint packed_scale\n"
        "property uint packed_color\nend_header\n";
    file += Bytes(Point{-2, -2, -2}) + Bytes(Point{2, 2, 2}) + Bytes(Point{-3, -3, -3}) + Bytes(Point{0, 0, 0});
    for (const Splat& each : kScan)
    {
        const auto [place, size, turn, color] = UpsideDown(each);
        const auto pack = [](float number, float least, float most, int bits) {
            const auto largest = static_cast<float>((1 << bits) - 1);
            return static_cast<uint32_t>(std::clamp((number - least) / (most - least), 0.0f, 1.0f) * largest + 0.5f);
        };
        const auto pack3 = [&](const Point& numbers, float least, float most) {
            return pack(numbers[0], least, most, 11) << 21 | pack(numbers[1], least, most, 10) << 11 |
                   pack(numbers[2], least, most, 11);
        };
        const float half = std::sqrt(0.5f);
        const auto [largest, others] = LeaveOutLargest({turn[3], turn[0], turn[1], turn[2]});
        file += Bytes(pack3(place, -2, 2));
        file += Bytes(largest << 30 | pack(others[0], -half, half, 10) << 20 | pack(others[1], -half, half, 10) << 10 |
                      pack(others[2], -half, half, 10));
        file += Bytes(pack3({std::log(size[0]), std::log(size[1]), std::log(size[2])}, -3, 0));
        file += Bytes(static_cast<uint32_t>(ToByte(color[0]) << 24 | ToByte(color[1]) << 16 | ToByte(color[2]) << 8 |
                                            ToByte(color[3])));
    }
    return file;
}

// The versions 1 to 3 are compressed as a whole, and every part of version 4 on its own.
std::string MakeSpz(uint32_t version)
{
    std::array<std::string, 5> parts;
    for (const Splat& splat : kScan)
    {
        for (const float number : splat.place)
        {
            const auto fixed = static_cast<int32_t>(std::lround(number * 4096));
            parts[0] += version == 1 ? Bytes(static_cast<uint16_t>(number == 0       ? 0
                                                                   : number == 1     ? 0x3c00
                                                                   : number == -1    ? 0xbc00
                                                                   : number == 0.5f  ? 0x3800
                                                                   : number == -0.5f ? 0xb800
                                                                   : number == 0.6f  ? 0x38cd
                                                                                     : 0xba66))
                                     : Bytes(fixed).substr(0, 3);
        }
        parts[1] += static_cast<char>(ToByte(splat.color[3]));
        for (size_t i = 0; i < 3; ++i)
        {
            parts[2] += static_cast<char>(ToByte(ToHarmonic(splat.color[i]) * 0.15f + 0.5f));
            parts[3] += static_cast<char>(static_cast<uint8_t>((std::log(splat.size[i]) + 10) * 16 + 0.5f));
        }
        if (version < 3)
        {
            for (size_t i = 0; i < 3; ++i)
            {
                parts[4] += static_cast<char>(static_cast<uint8_t>(splat.turn[i] * 127.5f + 127.5f + 0.5f));
            }
            continue;
        }
        const auto [largest, others] = LeaveOutLargest(splat.turn);
        uint32_t bits = largest;
        for (const float number : others)
        {
            const auto length = static_cast<uint32_t>(std::abs(number) / std::sqrt(0.5f) * 511 + 0.5f);
            bits = bits << 10 | (number < 0 ? 512u : 0u) | length;
        }
        parts[4] += Bytes(bits);
    }
    const std::string header = "NGSP" + Bytes(version) + Bytes(4u) + "\0\x0c\0"s;
    if (version < 4)
    {
        return Pack(header + "\0"s + parts[0] + parts[1] + parts[2] + parts[3] + parts[4], 16 + MAX_WBITS);
    }
    std::string table;
    std::string data;
    for (const std::string& part : parts)
    {
        std::string packed(ZSTD_compressBound(part.size()), '\0');
        packed.resize(ZSTD_compress(packed.data(), packed.size(), part.data(), part.size(), 3));
        table += Bytes(uint64_t{packed.size()}) + Bytes(uint64_t{part.size()});
        data += packed;
    }
    return header + "\x05"s + Bytes(32u) + std::string(12, '\0') + table + data;
}

// Every splat is in a part of its own when it is packed, and the first of them is for two.
std::string MakeKsplat(bool isPacked)
{
    const auto half = [](float number) {
        // Only for numbers that are not very small
        if (number == 0)
        {
            return uint16_t{0};
        }
        int exponent = 0;
        const float part = std::frexp(std::abs(number), &exponent);
        const auto rest = static_cast<uint16_t>(std::lround((part * 2 - 1) * 1024));
        return static_cast<uint16_t>((number < 0 ? 0x8000 : 0) | ((exponent + 14) << 10) + rest);
    };
    const uint32_t count = static_cast<uint32_t>(kScan.size());
    std::string header = "\0\1\0\0"s + Bytes(1u) + Bytes(1u) + Bytes(count) + Bytes(count) +
                         Bytes(static_cast<uint16_t>(isPacked ? 1 : 0));
    header.resize(4096, '\0');
    std::string section = Bytes(count) + Bytes(count) + Bytes(isPacked ? 2u : 0u) + Bytes(isPacked ? 3u : 0u) +
                          Bytes(4.0f) + Bytes(uint16_t{12}) + "\0\0"s + Bytes(32767u) + Bytes(0u) +
                          Bytes(isPacked ? 1u : 0u) + Bytes(isPacked ? 2u : 0u) + Bytes(uint16_t{0});
    section.resize(1024, '\0');
    const std::array<Point, 3> middles = {{{0, 0, 0}, {0.5f, 0.5f, -0.5f}, {-0.5f, 0, 0}}};
    std::string data = isPacked ? Bytes(1u) + Bytes(1u) + Bytes(middles) : "";
    for (size_t i = 0; i < kScan.size(); ++i)
    {
        const auto [place, size, turn, color] = UpsideDown(kScan[i]);
        const Point& middle = middles[i < 2 ? 0 : i - 1];
        for (size_t axis = 0; axis < 3; ++axis)
        {
            data += isPacked
                        ? Bytes(static_cast<uint16_t>(std::lround((place[axis] - middle[axis]) / 2 * 32767 + 32767)))
                        : Bytes(place[axis]);
        }
        for (const float number : {size[0], size[1], size[2], turn[3], turn[0], turn[1], turn[2]})
        {
            data += isPacked ? Bytes(half(number)) : Bytes(number);
        }
        for (const float number : color)
        {
            data += static_cast<char>(ToByte(number));
        }
    }
    return header + section + data;
}

// An archive with pictures, whose pixels are numbers
std::string MakeSog(int version)
{
    std::array<std::vector<uint32_t>, 5> pictures;
    const auto pixel = [](int red, int green, int blue, int opacity) {
        return static_cast<uint32_t>(opacity << 24 | red << 16 | green << 8 | blue);
    };
    for (const Splat& each : kScan)
    {
        const auto [place, size, turn, color] = UpsideDown(each);
        std::array<int, 3> places{};
        std::array<int, 3> sizes{};
        std::array<int, 3> colors{};
        for (size_t i = 0; i < 3; ++i)
        {
            const float moved = std::copysign(std::log1p(std::abs(place[i])), place[i]);
            places[i] = static_cast<int>(std::lround((moved + 1) / 2 * 65535));
            sizes[i] = static_cast<int>(std::lround((std::log(size[i]) + 3) / 3 * 255));
            colors[i] = static_cast<int>(std::lround((ToHarmonic(color[i]) + 2) / 4 * 255));
        }
        pictures[0].push_back(pixel(places[0] & 255, places[1] & 255, places[2] & 255, 255));
        pictures[1].push_back(pixel(places[0] >> 8, places[1] >> 8, places[2] >> 8, 255));
        pictures[2].push_back(pixel(sizes[0], sizes[1], sizes[2], 255));
        if (version == 3)
        {
            const float length = std::sqrt(turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2]);
            const float sign = turn[3] < 0 ? -1.0f : 1.0f;
            const float scale = length > 0 ? sign * std::atan2(length, sign * turn[3]) / 1.5707963f / length : 0;
            const auto toByte = [&](float number) { return static_cast<int>(std::lround(number * scale * 127 + 128)); };
            pictures[3].push_back(pixel(toByte(turn[0]), toByte(turn[1]), toByte(turn[2]), 255));
        }
        else
        {
            const auto [largest, others] = LeaveOutLargest({turn[3], turn[0], turn[1], turn[2]});
            const auto toByte = [](float number) {
                return static_cast<int>(std::lround((number / std::sqrt(0.5f) + 1) / 2 * 255));
            };
            pictures[3].push_back(
                pixel(toByte(others[0]), toByte(others[1]), toByte(others[2]), 252 + static_cast<int>(largest)));
        }
        const float opacity = version == 1   ? (std::log(color[3] / std::max(1 - color[3], 1e-4f)) + 10) / 20
                              : version == 3 ? std::sqrt(color[3]) * 0.8f
                                             : color[3];
        pictures[4].push_back(pixel(colors[0], colors[1], colors[2], ToByte(opacity)));
    }
    const auto table = [](float least, float most) {
        std::string numbers;
        for (int i = 0; i < 256; ++i)
        {
            numbers += std::format("{}{}", i > 0 ? "," : "", least + (most - least) * static_cast<float>(i) / 255);
        }
        return "\"codebook\":[" + numbers + "]";
    };
    const std::string about =
        version == 1
            ? R"({"means":{"shape":[4,3],"mins":[-1,-1,-1],"maxs":[1,1,1],"files":["means_l.webp","means_u.webp"]},)"
              R"("scales":{"mins":[-3,-3,-3],"maxs":[0,0,0],"files":["scales.webp"]},"quats":{"files":["quats.webp"]},)"
              R"("sh0":{"mins":[-2,-2,-2,-10],"maxs":[2,2,2,10],"files":["sh0.webp"]}})"s
            : std::format(R"({{"version":{},"count":4,"means":{{"mins":[-1,-1,-1],"maxs":[1,1,1],)"
                          R"("files":["means_l.webp","means_u.webp"]}},"scales":{{{},"files":["scales.webp"]}},)"
                          R"("quats":{{"files":["quats.webp"]}},"sh0":{{{},"files":["sh0.webp"]}}}})",
                          version, table(-3, 0), table(-2, 2));
    return MakeArchive({
        {"meta.json", about},
        {"means_l.webp", MakeSheerPng(pictures[0])},
        {"means_u.webp", MakeSheerPng(pictures[1])},
        {"scales.webp", MakeSheerPng(pictures[2])},
        {"quats.webp", MakeSheerPng(pictures[3])},
        {"sh0.webp", MakeSheerPng(pictures[4])},
    });
}

struct Format
{
    std::string name;
    const wchar_t* file = L"";
    std::function<std::string()> make;
};

const std::vector<Format> kFormats = {
    {"splat", L"scan.splat", MakeSplat},
    {"ply", L"scan.ply", MakePly},
    {"packed ply", L"scan.ply", MakePackedPly},
    {"spz 1", L"scan.SPZ", [] { return MakeSpz(1); }},
    {"spz 2", L"scan.spz", [] { return MakeSpz(2); }},
    {"spz 3", L"scan.spz", [] { return MakeSpz(3); }},
    {"spz 4", L"scan.spz", [] { return MakeSpz(4); }},
    {"ksplat", L"scan.ksplat", [] { return MakeKsplat(false); }},
    {"packed ksplat", L"scan.ksplat", [] { return MakeKsplat(true); }},
    {"sog 1", L"scan.sog", [] { return MakeSog(1); }},
    {"sog 2", L"scan.sog", [] { return MakeSog(2); }},
    {"sog 3", L"scan.sog", [] { return MakeSog(3); }},
};

TEST(Scan, LooksTheSameInEveryFormat)
{
    constexpr int kSize = 64;
    const lc::Picture expected = Draw(kFormats[0].make(), kFormats[0].file, kSize);
    ASSERT_EQ(expected.width, kSize);
    EXPECT_TRUE(expected.hasAlpha);
    EXPECT_EQ(HueAt(expected, 12, 23), 0xff0000u);
    EXPECT_EQ(HueAt(expected, 52, 26), 0x00ff00u);
    EXPECT_EQ(HueAt(expected, 24, 52), 0x0000ffu);
    EXPECT_EQ(HueAt(expected, 38, 10), 0xffff00u);
    EXPECT_EQ(HueAt(expected, 1, 1), 0u);
    for (const auto& [name, file, make] : kFormats)
    {
        const lc::Picture picture = Draw(make(), file, kSize);
        ASSERT_EQ(picture.pixels.size(), expected.pixels.size()) << name;
        double sum = 0;
        for (size_t i = 0; i < picture.pixels.size(); i += 4)
        {
            // What is not seen can have any colour.
            const double opacity = std::max(picture.pixels[i + 3], expected.pixels[i + 3]) / 255.0;
            for (size_t channel = 0; channel < 4; ++channel)
            {
                sum += opacity * std::abs(picture.pixels[i + channel] - expected.pixels[i + channel]);
            }
        }
        EXPECT_LT(sum / static_cast<double>(picture.pixels.size()), 2.5) << name;
    }
}

// Around a thing, there is often a whole street in the scan.
TEST(Scan, ShowsWhatIsInTheMiddle)
{
    std::string file;
    const auto add = [&](const Point& place, float size, const std::string& color) {
        file += Bytes(place) + Bytes(Point{size, size, size}) + color + "\xff\x80\x80\x80"s;
    };
    for (int i = 0; i < 1000; ++i)
    {
        add({static_cast<float>(i % 10) - 4.5f, static_cast<float>(i / 10 % 10) - 4.5f,
             static_cast<float>(i / 100) - 4.5f},
            0.5f, "\xff\0\0\xff"s);
    }
    for (int i = 0; i < 60; ++i)
    {
        const float angle = static_cast<float>(i) / 10;
        add({500 * std::cos(angle), static_cast<float>(i), 500 * std::sin(angle)}, 20, "\0\0\xff\xff"s);
    }
    const lc::Picture picture = Draw(file, L"scan.splat", 64);
    size_t red = 0;
    for (int i = 0; i < 64 * 64; ++i)
    {
        const uint32_t hue = HueAt(picture, i % 64, i / 64);
        EXPECT_NE(hue, 0x0000ffu) << i;
        red += hue == 0xff0000 ? 1 : 0;
    }
    EXPECT_GT(red, 64u * 64 / 2);
}

// Two red points and a blue one, far away from where a map begins
std::string MakeLas(int minor, int format, const std::array<uint8_t, 2>& classes)
{
    constexpr std::array<uint16_t, 11> kSizes = {20, 28, 26, 34, 57, 63, 30, 36, 38, 59, 67};
    constexpr std::array<size_t, 11> kColors = {0, 0, 20, 28, 0, 28, 0, 30, 30, 0, 30};
    const auto index = static_cast<size_t>(format);
    const size_t headerSize = minor == 4 ? 375 : 227;
    std::string header = "LASF";
    header.resize(headerSize, '\0');
    const auto put = [&](size_t place, const std::string& bytes) { header.replace(place, bytes.size(), bytes); };
    put(24, "\1"s + static_cast<char>(minor));
    put(94, Bytes(static_cast<uint16_t>(headerSize)) + Bytes(static_cast<uint32_t>(headerSize + 10)));
    put(104, std::string(1, static_cast<char>(format)) + Bytes(kSizes[index]) + Bytes(minor == 4 ? 0u : 3u));
    put(131, Bytes(std::array{0.01, 0.01, 0.01, 500'000.0, 4'600'000.0, 100.0}));
    if (minor == 4)
    {
        put(247, Bytes(uint64_t{3}));
    }
    std::string file = header + "0123456789";
    for (int i = 0; i < 3; ++i)
    {
        std::string point = Bytes(std::array{i == 2 ? 100 : -100, 0, 0});
        point.resize(kSizes[index], '\0');
        point[format < 6 ? 15 : 16] = static_cast<char>(classes[i == 2 ? 1 : 0]);
        if (kColors[index] > 0)
        {
            const std::array<uint16_t, 3> color = {static_cast<uint16_t>(i == 2 ? 0 : 0xff00), 0,
                                                   static_cast<uint16_t>(i == 2 ? 0xff00 : 0)};
            point.replace(kColors[index], 6, Bytes(color));
        }
        file += point;
    }
    return file;
}

std::string MakePcd(const std::string& kind, const std::string& names = "x y z rgb _")
{
    const std::array<std::array<float, 3>, 3> places = {{{-1, 0, 0}, {-1, 0, 0}, {1, 0, 0}}};
    const std::array<uint32_t, 3> colors = {0xff0000, 0xff0000, 0x0000ff};
    std::string file = "# .PCD v0.7 - Point Cloud Data file format\nVERSION 0.7\nFIELDS " + names +
                       "\nSIZE 4 4 4 4 1\nTYPE F F F U U\nCOUNT 1 1 1 1 2\nWIDTH 3\nHEIGHT 1\n"
                       "VIEWPOINT 0 0 0 1 0 0 0\nPOINTS 3\nDATA " +
                       kind + "\n";
    std::string columns;
    for (size_t i = 0; i < places.size(); ++i)
    {
        file += kind == "ascii" ? std::format("{} {} {} {} 7 7\n", places[i][0], places[i][1], places[i][2], colors[i])
                : kind == "binary" ? Bytes(places[i]) + Bytes(colors[i]) + "\7\7"s
                                   : "";
        for (size_t axis = 0; axis < 3; ++axis)
        {
            columns.resize(3 * 18, '\7');
            columns.replace(12 * axis + 4 * i, 4, Bytes(places[i][axis]));
        }
        columns.replace(36 + 4 * i, 4, Bytes(colors[i]));
    }
    if (kind == "binary_compressed")
    {
        // The first number again, then the others as they are, and the end again from the one before it
        const std::string packed = "\3"s + columns.substr(0, 4) + "\x40\3"s + "\x1f"s + columns.substr(8, 32) +
                                   "\x07"s + columns.substr(40, 8) + "\0\7\x60\0"s;
        file += Bytes(static_cast<uint32_t>(packed.size())) + Bytes(static_cast<uint32_t>(columns.size())) + packed;
    }
    return file;
}

const std::vector<Format> kClouds = {
    {"las 1.2", L"cloud.las", [] { return MakeLas(2, 2, {0, 0}); }},
    {"las 1.3", L"cloud.las", [] { return MakeLas(3, 3, {0, 0}); }},
    {"las 1.4", L"cloud.las", [] { return MakeLas(4, 7, {0, 0}); }},
    {"pcd as a text", L"cloud.pcd", [] { return MakePcd("ascii"); }},
    {"pcd", L"cloud.pcd", [] { return MakePcd("binary"); }},
    {"pcd with large letters", L"cloud.pcd", [] { return MakePcd("binary", "X Y Z RGB Other"); }},
    {"packed pcd", L"cloud.pcd", [] { return MakePcd("binary_compressed"); }},
    {"xyz", L"cloud.xyz", [] { return "-1 0 0 255 0 0\r\n-1 0 0 255 0 0\r\n1 0 0 0 0 255\r\n"s; }},
    {"pts", L"cloud.pts", [] { return "3\n-1 0 0 7 255 0 0\n-1 0 0 7 255 0 0\n1 0 0 7 0 0 255\n"s; }},
    {"xyz with commas", L"cloud.xyz", [] { return "x,y,z,r,g,b\n-1,0,0,255,0,0\n-1,0,0,255,0,0\n1,0,0,0,0,255\n"s; }},
};

TEST(Scan, ShowsPointsOfEveryFormat)
{
    for (const auto& [name, file, make] : kClouds)
    {
        const lc::Picture picture = Draw(make(), file, 256);
        EXPECT_EQ(HueAt(picture, 8, 88), 0xff0000u) << name;
        EXPECT_EQ(HueAt(picture, 248, 167), 0x0000ffu) << name;
        EXPECT_EQ(HueAt(picture, 128, 128), 0u) << name;
    }
    // Without colours, it helps if somebody has said what they are: buildings, and water.
    for (const auto& [minor, format] : {std::pair(2, 0), std::pair(2, 1), std::pair(4, 6)})
    {
        const lc::Picture picture = Draw(MakeLas(minor, format, {6, 9}), L"cloud.las", 256);
        const auto pixelAt = [&](int x, int y) { return &picture.pixels[size_t{4} * (size_t{256} * y + x)]; };
        EXPECT_GT(pixelAt(8, 88)[2], pixelAt(8, 88)[0]) << format;
        EXPECT_GT(pixelAt(248, 167)[0], pixelAt(248, 167)[2]) << format;
    }
    // Others use the same name for lists of anything.
    for (const std::string& file : {"1 2\n3 4\n5 6\n7 8\n"s, "a b c\nd e f\n"s, ""s})
    {
        EXPECT_EQ(lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), L"other.xyz"), nullptr) << file;
    }
}

// Nobody should get into trouble because a file ends too early, or says something that cannot be.
TEST(Scan, MayBeDamaged)
{
    std::vector<Format> formats = kFormats;
    formats.insert(formats.end(), kClouds.begin(), kClouds.end());
    for (const auto& [name, file, make] : formats)
    {
        const auto isHarmless = [&](const std::string& data) {
            try
            {
                const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(data).get()), file);
                return !reader || !reader->Decode(16).pixels.empty();
            }
            catch (const wil::ResultException&)
            {
                return true;
            }
        };
        const std::string whole = make();
        for (size_t length = 0; length < whole.size(); length += 1 + whole.size() / 200)
        {
            EXPECT_TRUE(isHarmless(whole.substr(0, length))) << name << " with " << length;
            std::string changed = whole;
            changed[length] = static_cast<char>(changed[length] ^ 0x55);
            EXPECT_TRUE(isHarmless(changed)) << name << " with another " << length;
        }
    }
    // Letters are plausible numbers, but nobody has scanned this.
    std::string text;
    while (text.size() < 640)
    {
        text += "0.123 4.56 7.89\n1.5 2.5 3.5\n";
    }
    EXPECT_ANY_THROW(lc::OpenPreview(*lc::InputStream::Create(ToStream(text).get()), L"numbers.splat"));
}

} // namespace
} // namespace lctest
