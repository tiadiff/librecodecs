// Files for machines that sew, print, mill or cut something. The tests make them: two patches in every format of
// embroidery machines, and the same shapes in different words for those that get a text.

#include "pch.h"

#include "image/drawing.h"
#include "image/open_picture.h"
#include "image/previews.h"
#include "support/made_files.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <random>

namespace lctest
{
namespace
{

using namespace std::string_literals;

lc::Picture Draw(const std::string& file, const wchar_t* name, int size = 256)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), name);
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode(size);
}

bool IsRefused(const std::string& file, const wchar_t* name)
{
    try
    {
        Draw(file, name);
        return false;
    }
    catch (const wil::ResultException&)
    {
        return true;
    }
}

using Color = std::array<int, 3>; // red, green and blue

// x and y go from 0 to 1, to the right and down.
Color ColorAt(const lc::Picture& picture, double x, double y)
{
    const auto column = static_cast<size_t>(x * picture.width);
    const auto row = static_cast<size_t>(y * picture.height);
    const uint8_t* const pixel = &picture.pixels[4 * (row * picture.width + column)];
    return {pixel[2], pixel[1], pixel[0]};
}

// Is there something at this place, or beside it?
bool HasLineAt(const lc::Picture& picture, double x, double y)
{
    for (const int row : {-1, 0, 1})
    {
        for (const int column : {-1, 0, 1})
        {
            const Color color = ColorAt(picture, x + static_cast<double>(column) / picture.width,
                                        y + static_cast<double>(row) / picture.height);
            if (std::ranges::min(color) < 200)
            {
                return true;
            }
        }
    }
    return false;
}

// Threads shine, and models have a light. So only the relation between the three counts.
bool IsLike(const Color& actual, uint32_t expected)
{
    const Color wanted = {static_cast<int>(expected >> 16), static_cast<int>(expected >> 8 & 0xff),
                          static_cast<int>(expected & 0xff)};
    const double bright = std::ranges::max(actual) / static_cast<double>(std::ranges::max(wanted));
    constexpr double kTolerance = 14;
    for (size_t i = 0; i < 3; ++i)
    {
        if (std::abs(actual[i] - bright * wanted[i]) > kTolerance)
        {
            return false;
        }
    }
    return bright > 0.4;
}

// The same for places that are not known exactly
bool HasColorNear(const lc::Picture& picture, double x, double y, uint32_t expected)
{
    constexpr int kDistance = 8; // in pixels
    for (int row = -kDistance; row <= kDistance; ++row)
    {
        for (int column = -kDistance; column <= kDistance; ++column)
        {
            const double nextX = x + static_cast<double>(column) / picture.width;
            const double nextY = y + static_cast<double>(row) / picture.height;
            if (nextX >= 0 && nextX < 1 && nextY >= 0 && nextY < 1 && IsLike(ColorAt(picture, nextX, nextY), expected))
            {
                return true;
            }
        }
    }
    return false;
}

// The names of the files only have plain letters.
std::string ToString(const wchar_t* name)
{
    std::string text;
    for (; *name != 0; ++name)
    {
        text += static_cast<char>(*name);
    }
    return text;
}

std::string ToHex(const Color& color)
{
    return std::format("{:02x}{:02x}{:02x}", color[0], color[1], color[2]);
}

constexpr uint32_t kPaper = 0xffffff;

// --- Embroidery -----------------------------------------------------------------------------------------------------

enum class Do
{
    Stitch,
    Jump,
    Change,
    End,
};

// In tenths of a millimetre, to the right and up
struct Step
{
    int x = 0;
    int y = 0;
    Do order = Do::Stitch;
};

// A square, and another one of half the size in another colour, which is to the right of its upper half.
std::vector<Step> MakePatches()
{
    std::vector<Step> steps = {{0, 0, Do::Stitch}};
    const auto fill = [&](int side) {
        constexpr int kRow = 4;
        for (int y = 0; y < side; y += 2 * kRow)
        {
            steps.insert(steps.end(), {{side, 0}, {0, kRow}, {-side, 0}, {0, kRow}});
        }
    };
    fill(96);
    steps.push_back({0, 0, Do::Change});
    steps.insert(steps.end(), {{70, 0, Do::Jump}, {74, -48, Do::Jump}, {0, 0, Do::Stitch}});
    fill(48);
    steps.push_back({0, 0, Do::End});
    return steps;
}

void ExpectPatches(const std::string& file, const wchar_t* name, uint32_t first, uint32_t second)
{
    const lc::Picture picture = Draw(file, name);
    ASSERT_EQ(picture.width, 256);
    ASSERT_NEAR(picture.height, 128, 2);
    const std::string where = ToString(name) + " ";
    EXPECT_TRUE(IsLike(ColorAt(picture, 0.25, 0.5), first)) << where << ToHex(ColorAt(picture, 0.25, 0.5));
    EXPECT_TRUE(IsLike(ColorAt(picture, 0.85, 0.25), second)) << where << ToHex(ColorAt(picture, 0.85, 0.25));
    EXPECT_TRUE(IsLike(ColorAt(picture, 0.85, 0.75), kPaper)) << where << ToHex(ColorAt(picture, 0.85, 0.75));
    EXPECT_TRUE(IsLike(ColorAt(picture, 0.62, 0.25), kPaper)) << where << ToHex(ColorAt(picture, 0.62, 0.25));
}

template <typename Number>
std::string BigBytes(Number number)
{
    const std::string bytes = Bytes(number);
    return {bytes.rbegin(), bytes.rend()};
}

std::string Byte(int number)
{
    return std::string(1, static_cast<char>(number));
}

// Every length consists of 1, 3, 9, 27 and 81, each of them once, in one of both directions.
std::string EncodeTajima(const std::vector<Step>& steps)
{
    std::string file = "LA:patches         \rST:      1\r";
    file.resize(512, ' ');
    for (const Step& step : steps)
    {
        uint32_t bits = step.order == Do::End      ? 0xf3
                        : step.order == Do::Change ? 0xc3
                        : step.order == Do::Jump   ? 0x83
                                                   : 0x03;
        const auto add = [&](int length, const std::array<int, 5>& places, int other) {
            int value = 81;
            for (size_t i = places.size(); i > 0; --i, value /= 3)
            {
                const int most = value / 2; // what the smaller ones can still do
                const int part = length > most ? 1 : length < -most ? -1 : 0;
                bits |= part == 0 ? 0 : 1u << (places[i - 1] + (part < 0 ? other : 0));
                length -= part * value;
            }
            EXPECT_EQ(length, 0);
        };
        add(step.x, {16, 8, 18, 10, 2}, 1);
        add(step.y, {23, 15, 21, 13, 5}, -1);
        file += Byte(bits >> 16) + Byte(bits >> 8) + Byte(bits);
    }
    return file;
}

// One byte says what to do, and in which directions the lengths in the two others go.
std::string EncodeLarge(const std::vector<Step>& steps, bool isOrderLast, int left, int down,
                        const std::function<int(Do, int)>& toOrder)
{
    std::string file;
    int thread = 0;
    for (const Step& step : steps)
    {
        thread += step.order == Do::Change ? 1 : 0;
        const int order = toOrder(step.order, thread) | (step.x < 0 ? left : 0) | (step.y < 0 ? down : 0);
        const std::string x = Byte(std::abs(step.x));
        const std::string y = Byte(std::abs(step.y));
        file += isOrderLast ? y + x + Byte(order) : Byte(order) + y + x;
    }
    return file;
}

// Two bytes, or a sign, what to do, and two bytes
std::string EncodePairs(const std::vector<Step>& steps, const std::function<int(Do)>& toOrder)
{
    std::string file;
    for (const Step& step : steps)
    {
        file += step.order == Do::Stitch ? "" : "\x80"s + Byte(toOrder(step.order));
        file += Byte(step.x) + Byte(step.y);
    }
    return file;
}

constexpr uint32_t kUsualFirst = 0x1d4e9e; // if nobody knows the colours
constexpr uint32_t kUsualSecond = 0xc8102e;

TEST(Embroidery, OfLargeMachines)
{
    const std::vector<Step> steps = MakePatches();
    ExpectPatches(EncodeTajima(steps), L"patches.dst", kUsualFirst, kUsualSecond);

    std::string header = "LA:patches";
    header.resize(512, ' ');
    const std::string barudan = EncodeLarge(steps, false, 0x20, 0x40, [](Do order, int thread) {
        return order == Do::End ? 0xf8 : order == Do::Change ? 0xe9 + thread : order == Do::Jump ? 0x81 : 0x80;
    });
    ExpectPatches(header + barudan, L"patches.dsb", kUsualFirst, kUsualSecond);
    const std::string zsk = EncodeLarge(steps, true, 0x40, 0x20, [](Do order, int thread) {
        return order == Do::End ? 0x9f : order == Do::Change ? 0x83 + 2 * thread : order == Do::Jump ? 0x81 : 0x80;
    });
    // Everything behind the last stitch is something else, so it has to end there.
    ExpectPatches(header + zsk.substr(0, zsk.size() - 3), L"patches.dsz", kUsualFirst, kUsualSecond);
    const std::string newBarudan = EncodeLarge(steps, false, 0x20, 0x40, [](Do order, int thread) {
        return order == Do::End ? 0xf8 : order == Do::Change ? 0x89 + thread : order == Do::Jump ? 0x81 : 0x80;
    });
    ExpectPatches(std::string(256, '0') + newBarudan, L"patches.u01", kUsualFirst, kUsualSecond);
    ExpectPatches(header + newBarudan, L"patches.dsb", kUsualFirst, kUsualSecond);
    const std::string toyota = EncodeLarge(steps, false, 0x20, 0x40, [](Do order, int) {
        return order == Do::End ? 0x87 : order == Do::Change ? 0x85 : order == Do::Jump ? 0x90 : 0x80;
    });
    ExpectPatches(toyota, L"patches.10o", kUsualFirst, kUsualSecond);

    // The needle has to be lowered before it goes on.
    std::string industry(512, '\0');
    for (const Step& step : steps)
    {
        const int signs = (step.x < 0 ? 0x40 : 0) | (step.y < 0 ? 0x20 : 0);
        const std::string way = Byte(std::abs(step.y)) + Byte(std::abs(step.x));
        industry += step.order == Do::End      ? "\0\0\x08"s
                    : step.order == Do::Change ? "\0\0\x0c"s
                    : step.x == 74             ? way + Byte(signs) + "\0\0\x17"s
                                               : way + Byte(signs);
    }
    ExpectPatches(industry, L"patches.ksm", kUsualFirst, kUsualSecond);
}

TEST(Embroidery, OfMachinesForTheHome)
{
    const std::vector<Step> steps = MakePatches();
    constexpr uint32_t kRed = 0xc02020;
    constexpr uint32_t kGreen = 0x20a040;

    // The end of a file for Bernina is where nothing comes any more.
    const std::string melco =
        EncodePairs({steps.begin(), steps.end() - 1}, [](Do order) { return order == Do::Change ? 1 : 4; });
    ExpectPatches(melco, L"patches.EXP", kUsualFirst, kUsualSecond);
    EXPECT_TRUE(IsRefused("\x64\x86"s + melco, L"library.exp")) << "for a linker";
    EXPECT_TRUE(IsRefused("Something that somebody has exported, which is a text", L"report.exp"));

    const std::string janome = EncodePairs(steps, [](Do order) {
        return order == Do::End ? 0x10 : order == Do::Change ? 1 : 2;
    });
    std::string jef = Bytes(0x74u + 8) + Bytes(0x14u) + "20261230120000\0\0"s + Bytes(2u);
    jef.resize(0x74, '\0');
    ExpectPatches(jef + Bytes(10u) + Bytes(12u) + janome, L"patches.jef", 0xff0000, 0x0b2f84);
    std::string sew = Bytes(uint16_t{2}) + Bytes(uint16_t{10}) + Bytes(uint16_t{12});
    sew.resize(0x1d78, '\0');
    ExpectPatches(sew + janome, L"patches.sew", 0xff0000, 0x0000f0);

    std::string singer(0x100, '\0');
    singer[0x27] = 2;
    for (const Step& step : steps)
    {
        singer += step.order == Do::Stitch   ? ""s
                  : step.order == Do::Change ? "\x7f\x08"s
                  : step.order == Do::Jump   ? "\x7f\x01"s
                                             : "\x7f\x7f"s;
        singer += Byte(step.x) + Byte(step.y);
    }
    ExpectPatches(singer + "\0\0"s + BigBytes(kRed) + BigBytes(kGreen), L"patches.xxx", kRed, kGreen);

    // Places instead of ways, in another unit
    std::string pfaff = "2\x03"s + Bytes(uint16_t{2}) + BigBytes(kRed << 8) + BigBytes(kGreen << 8) + "\0\0"s;
    std::array<int, 2> place{};
    for (const Step& step : steps)
    {
        place = {place[0] + step.x, place[1] + step.y};
        const auto encode = [](int number) { return "\0"s + Bytes(number * 3 / 5).substr(0, 3); };
        pfaff += encode(place[0]) + encode(place[1]) +
                 Byte(step.order == Do::Change ? 1
                      : step.order == Do::Jump ? 4
                      : step.order == Do::End  ? 0x10
                                               : 0);
    }
    ExpectPatches(pfaff, L"patches.pcs", kRed, kGreen);
}

// Most kinds have no beginning of their own. Only their name says what they are, and others use that as well: the
// descriptions of the formats for buildings end with .exp, and AutoCAD stores lists of drawings with .dst.
TEST(Embroidery, IsNotEverythingWithItsName)
{
    std::string text = "\xef\xbb\xbf";
    std::string wide = "\xff\xfe";
    std::mt19937 random(20261231);
    std::string numbers;
    std::string program = "MZ";
    while (text.size() < 9000)
    {
        text += "TYPE Quantit\xc3\xa0 = REAL;\r\n\tWHERE Positive : SELF > 0;\r\nEND_TYPE;\r\n";
        for (const char letter : "Export, 12 names\r\n"s)
        {
            wide += letter + "\0"s;
        }
    }
    while (numbers.size() < 20'000)
    {
        numbers += Byte(static_cast<int>(random() & 0xff));
        program += random() % 3 == 0 ? Byte(static_cast<int>(random() & 0xff)) : Byte(0);
    }
    for (const wchar_t* const name : {L"a.dst", L"a.dsb", L"a.dsz", L"a.u01", L"a.10o", L"a.ksm", L"a.hus", L"a.jef",
                                      L"a.sew", L"a.exp", L"a.xxx", L"a.pcs", L"a.shv"})
    {
        EXPECT_TRUE(IsRefused(text, name)) << ToString(name);
        EXPECT_TRUE(IsRefused(wide, name)) << ToString(name);
        EXPECT_TRUE(IsRefused(numbers, name)) << ToString(name);
        EXPECT_TRUE(IsRefused(program, name)) << ToString(name);
    }
}

// Three numbers for a stitch, or five if it is long. The colours can be numbers, or be chosen by somebody.
std::string EncodeBrother(const std::vector<Step>& steps, const std::array<int, 2>& threads)
{
    std::string section = "LA:patches";
    section.resize(48, ' ');
    section += Byte(1) + Byte(threads[0]) + Byte(threads[1]);
    section.resize(528, ' ');
    for (const Step& step : steps)
    {
        if (step.order == Do::End)
        {
            section += "\xff\0"s;
        }
        else if (step.order == Do::Change)
        {
            section += "\xfe\xb0\x02"s;
        }
        else
        {
            for (const int length : {step.x, -step.y}) // Down is more.
            {
                const bool isLong = length < -64 || length > 63 || step.order == Do::Jump;
                const int number = (length & 0xfff) | 0x8000 | (step.order == Do::Jump ? 0x2000 : 0);
                section += isLong ? Byte(number >> 8) + Byte(number) : Byte(length & 0x7f);
            }
        }
    }
    return section;
}

TEST(Embroidery, OfBrother)
{
    const std::string section = EncodeBrother(MakePatches(), {5, 37});
    constexpr uint32_t kRed = 0xed171f;
    constexpr uint32_t kGreen = 0x66ba49;
    ExpectPatches("#PEC0001" + section, L"patches.pec", kRed, kGreen);
    ExpectPatches("#PES0001" + Bytes(20u) + "somethin" + section, L"patches.pes", kRed, kGreen);

    struct Version
    {
        const char* name;
        std::vector<size_t> gaps; // before the hoop, the picture, and the fills
    };
    for (const Version& version : std::vector<Version>{{"0050", {24, 24}},
                                                       {"0060", {36, 24}},
                                                       {"0080", {38, 26}},
                                                       {"0090", {14, 30, 34}},
                                                       {"0100", {14, 38, 34}}})
    {
        std::string header = std::string(4, '\0') + "\4name" + std::string(4, '\0');
        for (size_t i = 0; i < version.gaps.size(); ++i)
        {
            header += std::string(version.gaps[i], '\0') + (i + 1 < version.gaps.size() ? "\3abc" : "");
        }
        header += std::string(6, '\0') + Bytes(uint16_t{2});
        for (const char* color : {"\xc0\x20\x20", "\x20\x40\xb0"})
        {
            header += "\2"
                      "17"s +
                      color + std::string(5, '\0') + "\3red\0\5chart"s;
        }
        ExpectPatches("#PES"s + version.name + Bytes(static_cast<uint32_t>(12 + header.size())) + header + section,
                      L"patches.pes", 0xc02020, 0x2040b0);
    }
}

TEST(Embroidery, OfHusqvarnaViking)
{
    const std::vector<Step> steps = MakePatches();
    constexpr uint32_t kRed = 0xc02020;
    constexpr uint32_t kGreen = 0x20a040;
    const auto text = [](const std::string& content) {
        return BigBytes(static_cast<uint16_t>(content.size())) + content;
    };
    std::array<int, 2> place{};
    std::array<std::string, 2> parts;
    std::array<std::array<int, 2>, 2> begins{};
    size_t part = 0;
    for (const Step& step : steps)
    {
        place = {place[0] + step.x, place[1] + step.y};
        if (step.order == Do::Change)
        {
            ++part;
        }
        else if (step.order == Do::Jump)
        {
            begins[part] = place;
        }
        else if (step.order == Do::Stitch)
        {
            parts[part] += Byte(step.x) + Byte(-step.y);
        }
    }
    std::string vp3 = "%vsm%\0"s + text("Produced by a test") + std::string(7, '\0') + text("") +
                      std::string(40 + 27, '\0') + text("") + std::string(24, '\0') + text("") + BigBytes(uint16_t{2});
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const std::string block = BigBytes(100 * begins[i][0]) + BigBytes(100 * begins[i][1]) + "\1\0"s +
                                  BigBytes((i == 0 ? kRed : kGreen) << 8).substr(0, 3) + "\0\0\0"s + "\5\x28"s +
                                  text("1") + text("red") + text("somebody") + std::string(18, '\0') + parts[i];
        vp3 += "\0\5\0"s + BigBytes(static_cast<uint32_t>(block.size())) + block;
    }
    ExpectPatches(vp3, L"patches.vp3", kRed, kGreen);
    ExpectPatches(vp3.substr(0, vp3.size() - 4), L"patches.vp3", kRed, kGreen); // Some of it is missing.

    // The machine counts the stitches to know when it needs another thread.
    std::string designer(0x56, 'x');
    designer += "\3abc\2\3"s + std::string(4 + 4, '\0') + "\2"s + std::string(18, '\0');
    std::string stitches;
    std::array<uint32_t, 2> counts{};
    part = 0;
    for (const Step& step : steps)
    {
        part += step.order == Do::Change ? 1 : 0;
        if (step.order == Do::Jump)
        {
            stitches += "\x80\1"s + BigBytes(static_cast<int16_t>(step.x)) + BigBytes(static_cast<int16_t>(-step.y)) +
                        "\x80\2"s;
            counts[part] += 4;
        }
        else if (step.order == Do::Stitch)
        {
            stitches += Byte(step.x) + Byte(-step.y);
            ++counts[part];
        }
    }
    designer += BigBytes(counts[0]) + "\3"s + std::string(9, '\0') + BigBytes(counts[1]) + "\2"s +
                std::string(7, '\0') + stitches;
    ExpectPatches(designer, L"patches.shv", 0xff0000, 0x33cc66);
}

// Every byte becomes nine bits, and what repeats is there only once.
std::string PackStitches(const std::string& data)
{
    std::string bits;
    const auto add = [&](size_t number, int count) {
        for (int i = count - 1; i >= 0; --i)
        {
            bits += (number >> i & 1) != 0 ? '1' : '0';
        }
    };
    add(0xffff, 16); // that many signs until there are other codes
    add(0, 5);       // All codes
    add(9 + 2, 5);   // are nine bits long,
    add(511, 9);     // and there are 511 of them.
    add(0, 5);       // All distances
    add(0, 5);       // are 1.
    for (size_t i = 0; i < data.size();)
    {
        size_t same = 0;
        while (i > 0 && i + same < data.size() && data[i + same] == data[i - 1] && same < 200)
        {
            ++same;
        }
        add(same >= 3 ? 256 + same - 3 : static_cast<uint8_t>(data[i]), 9);
        i += same >= 3 ? same : 1;
    }
    add(510, 9); // the end
    std::string packed;
    for (size_t i = 0; i < bits.size(); i += 8)
    {
        packed += Byte(std::stoi((bits.substr(i, 8) + "0000000").substr(0, 8), nullptr, 2));
    }
    return packed;
}

TEST(Embroidery, IsUnpacked)
{
    const std::vector<Step> steps = MakePatches();
    std::string orders;
    std::string right;
    std::string up;
    for (const Step& step : steps)
    {
        orders += step.order == Do::End      ? "\x90"
                  : step.order == Do::Change ? "\x84"
                  : step.order == Do::Jump   ? "\x81"
                                             : "\x80";
        right += Byte(step.x);
        up += Byte(step.y);
    }
    const std::array<std::string, 3> parts = {PackStitches(orders), PackStitches(right), PackStitches(up)};
    const auto makeFile = [&](const std::string& beginning, const std::string& colors) {
        const auto begin = static_cast<uint32_t>(42 + colors.size());
        const auto second = static_cast<uint32_t>(begin + parts[0].size());
        const auto third = static_cast<uint32_t>(second + parts[1].size());
        return beginning + Bytes(static_cast<uint32_t>(steps.size())) + Bytes(2u) + std::string(8, '\0') +
               Bytes(begin) + Bytes(second) + Bytes(third) + std::string(10, '\0') + colors + parts[0] + parts[1] +
               parts[2];
    };
    for (const std::string& beginning : {"\x5b\xaf\xc8\0"s, "\x5d\xfc\xc8\0"s})
    {
        ExpectPatches(makeFile(beginning, Bytes(uint16_t{3}) + Bytes(uint16_t{2})), L"patches.hus", 0xff0000, 0x00c600);
    }
    // The colours are mixed with a table, and with what comes before.
    const std::array<uint8_t, 8> secret = {0x2e, 0x82, 0xe4, 0x6f, 0x38, 0xa9, 0xdc, 0xc6};
    const std::array<uint8_t, 8> colors = {0xc0, 0x20, 0x20, 0, 0x20, 0xa0, 0x40, 0};
    std::string mixed;
    for (size_t i = 0; i < colors.size(); ++i)
    {
        mixed += Byte(colors[i] ^ secret[i] ^ (i > 0 ? static_cast<uint8_t>(mixed[i - 1]) : 0));
    }
    ExpectPatches(makeFile("\x5d\xfc\x90\x01"s, std::string(4, '\0') + mixed), L"patches.vip", 0xc02020, 0x20a040);
}

TEST(Embroidery, HasDarkClothBehindWhiteThreads)
{
    std::string white = "2\x03"s + Bytes(uint16_t{1}) + "\xff\xff\xff\0\0\0"s;
    for (int i = 0; i < 30; ++i)
    {
        const int x = i % 2 == 0 ? 0 : 60;
        white += "\0"s + Bytes(x).substr(0, 3) + "\0"s + Bytes(2 * i).substr(0, 3) + "\0"s;
    }
    const Color cloth = ColorAt(Draw(white, L"white.pcs"), 0.01, 0.01);
    EXPECT_LT(std::ranges::max(cloth), 100);
}

// --- Texts for machines ---------------------------------------------------------------------------------------------

// How much of the picture is covered
double Covered(const lc::Picture& picture)
{
    size_t count = 0;
    for (size_t i = 0; i < picture.pixels.size(); i += 4)
    {
        const bool isPaper = std::min({picture.pixels[i], picture.pixels[i + 1], picture.pixels[i + 2]}) > 250;
        count += picture.pixels[i + 3] > 128 && !isPaper ? 1 : 0;
    }
    return 4.0 * static_cast<double>(count) / static_cast<double>(picture.pixels.size());
}

// A tower with walls, made layer after layer
std::string MakeTower(bool isRelative, double scale = 1)
{
    std::string text;
    double fed = 0;
    const auto print = [&](double x, double y, double length) {
        fed = isRelative ? length : fed + length;
        text += std::format("G1 X{:.4f} Y{:.4f} E{:.4f}\n", scale * x, scale * y, scale * fed);
    };
    for (int layer = 1; layer <= 60; ++layer)
    {
        text += std::format("G1 E{:.4f}\nG0 X{:.4f} Y{:.4f} Z{:.4f}\nG1 E{:.4f}\n", scale * (isRelative ? -1 : fed - 1),
                            scale * 100, scale * 100, scale * 0.4 * layer, scale * (isRelative ? 1 : fed));
        print(120, 100, 1);
        print(120, 120, 1);
        print(100, 120, 1);
        print(100, 100, 1);
    }
    return text;
}

TEST(ToolPath, IsWhatAPrinterMakes)
{
    const std::string clean = "G28\nG1 Z0.3\nG92 E0\nG1 X1 Y190 E15 F1500\nG1 X2 Y5 E30\nG92 E0\nM205 X8 Y8\n";
    const lc::Picture picture = Draw("; a slicer\nG21\nG90\nM82\n" + clean + MakeTower(false), L"tower.gcode");
    EXPECT_EQ(picture.width, 256);
    EXPECT_TRUE(picture.hasAlpha);
    EXPECT_EQ(picture.pixels[3], 0); // Nothing is in the corner.
    EXPECT_GT(Covered(picture), 0.4) << "The line that cleans the nozzle is a part of the picture.";
    EXPECT_TRUE(IsLike(ColorAt(picture, 0.7, 0.6), 0x8eaacc)) << ToHex(ColorAt(picture, 0.7, 0.6));

    // The same in other words
    const std::string inches = "G20\nG90\nM83\n" + MakeTower(true, 1 / 25.4);
    const std::string remarks = "M83\n;TYPE:Custom\nG1 X1 Y190 Z0.3 E15\nG1 X2 Y5 E15\n;TYPE:External perimeter\n" +
                                MakeTower(true) + ";TYPE:Skirt/Brim\nG1 X300 Y300 E9\n";
    for (const std::string& text : {inches, remarks, "N1 " + MakeTower(false) + "M117 Done X1 Y2\n"})
    {
        const lc::Picture same = Draw(text, L"tower.gcode");
        EXPECT_NEAR(Covered(same), Covered(picture), 0.01) << text.substr(0, 40);
    }
    const std::string colored = MakeTower(false) + "; filament_colour = #C02020;#20A040\n";
    EXPECT_TRUE(IsLike(ColorAt(Draw(colored, L"tower.gcode"), 0.7, 0.6), 0xcb4747)); // not that dark
}

TEST(ToolPath, IsWhatAMillCuts)
{
    // The middle of the picture is empty, although the machine goes across it.
    const auto expectSquare = [](const std::string& text, const wchar_t* name) {
        const lc::Picture picture = Draw(text, name);
        EXPECT_EQ(picture.width, picture.height) << text;
        EXPECT_FALSE(HasLineAt(picture, 0.5, 0.5)) << text;
        EXPECT_TRUE(HasLineAt(picture, 0.04, 0.5)) << text;
        EXPECT_TRUE(HasLineAt(picture, 0.5, 0.96)) << text;
        EXPECT_LT(Covered(picture), 0.05) << text;
    };
    expectSquare(
        "%\nO1 (a square)\nG21 G90 G17\nG0 Z5\nG0 X10 Y10\nG1 Z-1 F100\nX60\nY60\nX10\nY10\nG0 Z5\nG0 X60 Y60\n",
        L"square.nc");
    expectSquare("g91 g21\ng0 z5\ng0x10y10\ng1z-6\nx+50\ny50\nx-50\ny-50\ng0z6\ng0x50y50\n", L"square.ngc");
    expectSquare("G1 X60 Y60 Z5\nG1 Z-1\nG1 X60 Y10\nG1 X10 Y10\nG1 X10 Y60\nG1 X60 Y60\nG1 Z5\nG1 X10 Y10\n",
                 L"square.tap");
    expectSquare("M4 S0\nG1 X50 Y50 S0\nG1 X50 Y0 S800\nG1 X0 Y0\nG1 X0 Y50\nG1 X50 Y50\nG1 X0 Y0 S0\n",
                 L"laser.gcode");
    expectSquare("M5\nG1 X50 Y50\nM3\nG1 X50 Y0\nG1 X0 Y0\nG1 X0 Y50\nG1 X50 Y50\nM5\nG1 X0 Y0\n", L"plasma.cnc");
    expectSquare("#<deep> = 3\nG0 Z5\nG0 X9 Y9\nG1 Z#<deep>\nX59\nY59\nX9\nY9\nG0 Z5\nG0 X59 Y59\n", L"square.ngc");
    EXPECT_TRUE(IsRefused("Dear reader,\n\nthis is a letter.\n", L"letter.nc"));
    EXPECT_TRUE(IsRefused("CDF\1\0\0\0\0"s, L"weather.nc"));
}

TEST(ToolPath, GoesAroundCircles)
{
    const std::vector<std::string> circles = {
        "G0 X10 Y0\nG3 X10 Y0 I-10 J0\n",
        "G0 X10 Y0\nG2 X10 Y0 I-10 J0\n",
        "G0 X10 Y0\nG3 X-10 Y0 R10\nG3 X10 Y0 R10\n",
        "G0 X10 Y0\nG3 X0 Y-10 R-10\nG3 X10 Y0 R10\n",
        "G90.1\nG0 X10 Y0\nG3 X10 Y0 I0 J0\n",
    };
    for (const std::string& text : circles)
    {
        const lc::Picture picture = Draw(text, L"circle.nc");
        EXPECT_NEAR(picture.width, picture.height, 2) << text;
        EXPECT_TRUE(HasLineAt(picture, 0.5, 0.04)) << text;
        EXPECT_TRUE(HasLineAt(picture, 0.96, 0.5)) << text;
        EXPECT_TRUE(HasLineAt(picture, 0.5 - 0.325, 0.5 + 0.325)) << text;
        EXPECT_FALSE(HasLineAt(picture, 0.1, 0.1)) << text;
    }
}

TEST(ToolPath, IsAPhotoForALaser)
{
    std::string text = "G21\nM4 S0\n";
    for (int row = 0; row < 200; ++row)
    {
        text += std::format("G0 X0 Y{:.1f}\nG1 X10 S900\nG1 X20 S300\nG1 X30 S0\n", 0.1 * row);
    }
    const lc::Picture picture = Draw(text, L"photo.gcode");
    const int dark = ColorAt(picture, 0.3, 0.5)[1];
    const int bright = ColorAt(picture, 0.7, 0.5)[1];
    EXPECT_LT(dark, 60);
    EXPECT_NEAR(bright, 168, 30);
}

TEST(ToolPath, IsTheShapeOfALathe)
{
    // Along the axis to the right, and the distance from it up
    const lc::Picture picture = Draw("G0 X20 Z0\nG1 Z-10\nG1 X40\nG1 Z-60\nG0 X50\n", L"axle.nc");
    EXPECT_GT(picture.width, 2 * picture.height);
    EXPECT_TRUE(HasLineAt(picture, 0.4, 0.04));
    EXPECT_TRUE(HasLineAt(picture, 0.9, 0.96));
}

TEST(ToolPath, HasHoles)
{
    std::string holes = "G0 Z5\n";
    std::string cycle = "G98 G81 X10 Y10 Z-3 R2\nX90\nY90\nX10\nG80\n";
    for (const auto& [x, y] : {std::pair{10, 10}, std::pair{90, 10}, std::pair{90, 90}, std::pair{10, 90}})
    {
        holes += std::format("G0 X{} Y{}\nG1 Z-3\nG0 Z5\n", x, y);
    }
    for (const std::string& text : {holes, cycle})
    {
        const lc::Picture picture = Draw(text, L"holes.tap");
        EXPECT_TRUE(HasLineAt(picture, 0.04, 0.04)) << text;
        EXPECT_TRUE(HasLineAt(picture, 0.96, 0.96)) << text;
        EXPECT_LT(Covered(picture), 0.02) << text;
    }
    EXPECT_TRUE(IsRefused("G0 X10 Y10\nG1 Z-3\nG0 Z5\n", L"hole.tap"));
}

// --- Pictures for the display of a printer --------------------------------------------------------------------------

uint32_t FirstPixel(const std::string& file, const wchar_t* name)
{
    const Color color = ColorAt(Draw(file, name), 0, 0);
    return static_cast<uint32_t>(color[0] << 16 | color[1] << 8 | color[2]);
}

TEST(PrinterPreview, IsInPackedInstructions)
{
    const auto makeBlock = [](int kind, const std::string& parameters, const std::string& data) {
        return Bytes(static_cast<uint16_t>(kind)) + Bytes(uint16_t{0}) + Bytes(static_cast<uint32_t>(data.size())) +
               parameters + data;
    };
    const auto size = [](int format, int width, int height) {
        return Bytes(static_cast<uint16_t>(format)) + Bytes(static_cast<uint16_t>(width)) +
               Bytes(static_cast<uint16_t>(height));
    };
    const std::string packed = "\3\0\1\0"s + Bytes(100u) + Bytes(5u) + "\0\0"s + "12345";
    for (const std::string& sum : {""s, "\1\2\3\4"s})
    {
        const std::string file = "GCDE"s + Bytes(1u) + Bytes(static_cast<uint16_t>(sum.empty() ? 0 : 1)) +
                                 makeBlock(0, "\0\0"s, "Producer=a slicer") + sum + packed + sum +
                                 makeBlock(5, size(0, 16, 16), MakePng(0x0000ff)) + sum +
                                 makeBlock(5, size(0, 300, 200), MakePng(0xff0000)) + sum +
                                 makeBlock(5, size(2, 640, 480), "qoif") + sum;
        EXPECT_EQ(FirstPixel(file, L"tower.bgcode"), 0xff0000u);
    }
}

TEST(PrinterPreview, IsInLayersOfResin)
{
    constexpr uint16_t kRed = 0xf800;
    constexpr uint16_t kBlue = 0x001f;

    std::string chitu = "\x86\0\xfd\x12"s + std::string(0x3c - 4, '\0') + Bytes(0x50u);
    chitu.resize(0x50, '\0');
    chitu += Bytes(4u) + Bytes(2u) + Bytes(0x70u) + Bytes(6u);
    chitu.resize(0x70, '\0');
    chitu += Bytes(static_cast<uint16_t>(kRed | 0x20)) + Bytes(uint16_t{0x3006}) + Bytes(kBlue);
    const lc::Picture picture = Draw(chitu + "\0\0"s, L"tower.ctb");
    EXPECT_EQ(picture.width, 4);
    EXPECT_EQ(picture.height, 2);
    EXPECT_EQ(ColorAt(picture, 0.6, 0.9), (Color{255, 0, 0}));
    EXPECT_EQ(ColorAt(picture, 0.9, 0.9), (Color{0, 0, 255}));

    std::string elegoo = "V3.0\7\0\0\0DLP\0"s;
    elegoo.resize(194, ' ');
    elegoo += std::string(size_t{2} * 116 * 116, '\0') + "\r\n";
    for (int i = 0; i < 290 * 290; ++i)
    {
        elegoo += BigBytes(kRed);
    }
    EXPECT_EQ(FirstPixel(elegoo, L"tower.goo"), 0xff0000u);

    const std::string anycubic = "ANYCUBIC\0\0\0\0"s + std::string(60, '\1') + "PREVIEW\0\0\0\0\0"s + Bytes(20u) +
                                 Bytes(1u) + "x\0\0\0"s + Bytes(2u) + Bytes(kBlue) + Bytes(kRed);
    EXPECT_EQ(FirstPixel(anycubic, L"tower.pwmx"), 0x0000ffu);
}

TEST(PrinterPreview, IsInProjectsForALaser)
{
    const std::string picture = EncodeBase64(MakePng(0xff0000));
    EXPECT_EQ(FirstPixel("<?xml version=\"1.0\"?>\n<LightBurnProject AppVersion=\"1.7\">\n<Thumbnail Source=\"" +
                             picture + "\"/>\n</LightBurnProject>",
                         L"sign.lbrn2"),
              0xff0000u);
}

// Drawings are written in the same language as many other files.
TEST(PrinterPreview, IsNoDrawing)
{
    const auto isDrawing = [](const std::string& text) {
        const lc::PictureFormat* format = lc::FindPictureFormat(*lc::InputStream::Create(ToStream(text).get()));
        return format && format->codec == AV_CODEC_ID_SVG;
    };
    EXPECT_TRUE(isDrawing("<svg xmlns=\"http://www.w3.org/2000/svg\"/>"));
    EXPECT_TRUE(isDrawing("<?xml version=\"1.0\"?><!-- <a> --><!DOCTYPE svg [<!ENTITY a \"b\">]>\n<svg:svg/>"));
    EXPECT_TRUE(isDrawing("<?xml version=\"1.0\"?><!-- " + std::string(5000, '-')));
    EXPECT_FALSE(isDrawing("<?xml version=\"1.0\"?><!-- <svg> --><LightBurnProject>"));
    EXPECT_FALSE(isDrawing("<?xml version=\"1.0\"?>\n<gpx version=\"1.1\"><svg>"));
    // An ordinary text can begin with the same remark.
    EXPECT_TRUE(isDrawing("<!-- a licence -->\n<!-- a program -->\n<svg/>"));
    EXPECT_TRUE(isDrawing("<!-- a licence -->\n"));
    EXPECT_FALSE(isDrawing("<!-- a licence -->\n\n# A title\n\nand a text\n"));
}

// --- Maps -----------------------------------------------------------------------------------------------------------

// Around a square, and a bit more
TEST(Track, IsDrawnOnAMap)
{
    const std::vector<std::array<double, 2>> places = {{7.0, 45.0}, {7.02, 45.0}, {7.02, 45.014}, {7.0, 45.014}};
    std::string gpx = "<?xml version=\"1.0\"?>\n<gpx version=\"1.1\"><trk><name>&lt;walk&gt;</name><trkseg>";
    std::string tcx = "<?xml version=\"1.0\"?>\n<TrainingCenterDatabase><Activities><Activity Sport=\"Biking\"><Track>";
    std::string line;
    std::string kmlTrack = "<kml xmlns:gx=\"http://www.google.com/kml/ext/2.2\"><gx:Track>";
    std::string igc = "AXXX a glider\r\n";
    const auto toUnits = [](double degrees) { return static_cast<int32_t>(std::lround(degrees / 180 * 2147483648.0)); };
    std::string fitRecords;
    std::string bigFitRecords;
    for (const auto& [east, north] : places)
    {
        gpx += std::format("<trkpt lon='{}' lat=\"{}\"><ele>200</ele></trkpt>", east, north);
        tcx += std::format("<Trackpoint><Position><LatitudeDegrees>{}</LatitudeDegrees><LongitudeDegrees>{}"
                           "</LongitudeDegrees></Position></Trackpoint>",
                           north, east);
        line += std::format("{},{},200\n ", east, north);
        kmlTrack += std::format("<gx:coord>{} {} 200</gx:coord>", east, north);
        igc += std::format("B110135{:02}{:05}N{:03}{:05}EA0058700558\r\n", static_cast<int>(north),
                           std::lround(60'000 * (north - std::floor(north))), static_cast<int>(east),
                           std::lround(60'000 * (east - std::floor(east))));
        fitRecords += "\3"s + Bytes(1000u) + Bytes(toUnits(north)) + Bytes(toUnits(east));
        bigFitRecords += "\3"s + BigBytes(1000u) + BigBytes(toUnits(north)) + BigBytes(toUnits(east));
    }
    const std::string kml = "<?xml version=\"1.0\"?><kml><Placemark><LineString><coordinates>" + line;
    const auto makeFit = [](const std::string& definition, const std::string& records) {
        const std::string data = definition + "\3"s + records.substr(1, 4) + std::string(8, '\x7f') + records;
        return "\x0e\x10\x64\0"s + Bytes(static_cast<uint32_t>(data.size())) + ".FIT\0\0"s + data + "\0\0"s;
    };
    // The time, and then the place
    const std::string fields = "\3\xfd\4\x86\0\4\x85\1\4\x85"s;
    for (const auto& [name, file] : std::vector<std::pair<const wchar_t*, std::string>>{
             {L"walk.gpx", gpx + "</trkseg></trk></gpx>"},
             {L"walk.tcx", tcx + "</Track></Activity></Activities></TrainingCenterDatabase>"},
             {L"walk.kml", kml + "</coordinates></LineString></Placemark></kml>"},
             {L"walk.kml", kmlTrack + "</gx:Track></kml>"},
             {L"walk.kmz", MakeArchive({{"doc.kml", kml + "</coordinates></LineString></Placemark></kml>"}})},
             {L"flight.igc", igc},
             {L"walk.fit", makeFit("\x43\0\0\x14\0"s + fields, fitRecords)},
             {L"walk.fit", makeFit("\x43\0\1\0\x14"s + fields, bigFitRecords)}})
    {
        const lc::Picture picture = Draw(file, name);
        const std::string where = ToString(name);
        constexpr uint32_t kWay = 0xe44e26;
        constexpr uint32_t kBegin = 0x1e9646;
        constexpr uint32_t kEnd = 0x282830;
        EXPECT_NEAR(picture.width, picture.height, 12) << where;
        EXPECT_TRUE(HasColorNear(picture, 0.5, 0.95, kWay)) << where;
        EXPECT_TRUE(HasColorNear(picture, 0.95, 0.5, kWay)) << where;
        EXPECT_TRUE(HasColorNear(picture, 0.5, 0.05, kWay)) << where;
        EXPECT_FALSE(HasColorNear(picture, 0.05, 0.5, kWay)) << where << "nobody has been there";
        EXPECT_TRUE(HasColorNear(picture, 0.05, 0.95, kBegin)) << where;
        EXPECT_TRUE(HasColorNear(picture, 0.05, 0.05, kEnd)) << where;
    }
    EXPECT_TRUE(IsRefused("<gpx><wpt lat=\"45\" lon=\"7\"/></gpx>", L"place.gpx"));
    EXPECT_TRUE(IsRefused("<kml><NetworkLink/></kml>", L"link.kml"));
}

TEST(Track, HasAreasAndPlaces)
{
    const lc::Picture area =
        Draw("<kml><Polygon><outerBoundaryIs><LinearRing><coordinates>7,45 7.1,45 7.1,45.07 7,45.07 "
             "7,45</coordinates></LinearRing></outerBoundaryIs></Polygon></kml>",
             L"field.kml");
    const Color middle = ColorAt(area, 0.5, 0.5);
    EXPECT_GT(middle[1], middle[0] + 8);
    EXPECT_GT(middle[1], middle[2] + 8);
    // Where the date changes, the way is short.
    const lc::Picture pacific = Draw("<gpx><rte><rtept lat=\"-17\" lon=\"179.5\"/><rtept lat=\"-17.5\" lon=\"-179.5\"/>"
                                     "<rtept lat=\"-18\" lon=\"179.5\"/></rte></gpx>",
                                     L"ship.gpx");
    EXPECT_NEAR(pacific.width, pacific.height, 24);
    const lc::Picture places =
        Draw("<gpx><wpt lat=\"45\" lon=\"7\"/><wpt lat=\"45.1\" lon=\"7.1\"/></gpx>", L"places.gpx");
    EXPECT_TRUE(HasColorNear(places, 0.06, 0.94, 0x1862b2));
}

// --- Numbers that are none ------------------------------------------------------------------------------------------

// Some programs write "nan" if they could not calculate something, and in a damaged file there can be anything.
TEST(Drawing, LeavesOutWhatIsNowhere)
{
    constexpr double kInfinite = std::numeric_limits<double>::infinity();
    const auto draw = [](const std::vector<lc::Drawing::Place>& strange, double width) {
        std::vector<lc::Drawing::Place> line = {{0, 0}, {10, 0}, {10, 10}, {0, 10}, {0, 0}};
        line.insert(line.begin() + 2, strange.begin(), strange.end());
        // An area with a hole in it
        std::vector<lc::Drawing::Place> area = {{2, 2}, {8, 2}, {8, 8}, {2, 8}};
        area.insert(area.end(), strange.begin(), strange.end());
        const size_t end = area.size();
        area.insert(area.end(), {{4, 4}, {6, 4}, {6, 6}, {4, 6}});
        lc::Drawing drawing;
        drawing.strokes = {{.places = line, .color = {200, 0, 0}, .width = width},
                           {.places = area, .color = {0, 0, 200}, .isArea = true, .ends = {end, area.size()}},
                           {.places = strange}};
        return lc::DrawingReader(std::move(drawing)).Decode(200);
    };
    const lc::Picture usual = draw({}, 0);
    EXPECT_TRUE(IsLike(ColorAt(usual, 0.3, 0.5), 0x0000c8));
    EXPECT_EQ(ColorAt(usual, 0.5, 0.5), (Color{255, 255, 255}));
    for (const double strange : {std::numeric_limits<double>::quiet_NaN(), kInfinite, -kInfinite, 1e308, -1e300})
    {
        EXPECT_EQ(draw({{strange, 5}, {5, -strange}}, 0).pixels, usual.pixels) << strange;
        EXPECT_EQ(draw({}, strange).pixels, usual.pixels) << strange;
    }
    EXPECT_NO_THROW(draw({{1e14, -1e14}}, 1e14)) << "far away, but somewhere";
}

TEST(ToolPath, NumbersMayBeNone)
{
    for (const char* const strange : {"Xnan", "Y-1e308\nY1e308", "X4294967295", "Xinf Ynan", "Znan", "Fnan"})
    {
        EXPECT_NO_THROW(Draw("(a square)\nG90\nG0 X0 Y0 Z0\nG1 X10 Z-1\n"s + strange + "\nY10\nX0\nY0\nM30\n", L"a.nc"))
            << strange;
        // Somebody may refuse this one, but nothing else may happen.
        IsRefused("G90\nG28\nG1 X10 Y0 E1\n"s + strange + " E2\nG1 X10 Y10 E3\nG1 X0 Y0 E4\n", L"a.gcode");
    }
}

// --- Plotters -------------------------------------------------------------------------------------------------------

TEST(Plot, IsDrawnWithPens)
{
    // A square in red, and nothing where the pen is up. The same in many ways.
    const std::string square = "PU10,10;PD1010,10,1010,1010,10,1010,10,10;PU;";
    for (const std::string& text :
         {"IN;SP2;PU10,10;PD1010,10,1010,1010,10,1010,10,10;PU1010,1010;"s,
          "\x1b.(;\x1b%0BIN;DF;SP2;PA10,10;PD;PR1000,0;PR0,1000;PR-1000,0;PR0,-1000;PU;PA500,500;"s,
          "IN SP2 PU10 10 PD1010 10 PD1010 1010 PD10 1010 PD10 10 PU LBa text; PD0,0\3;PU500 500"s,
          "IN;SP2;PU10,10;ea1010,1010;PU;"s,
          // 10 and 1000 to the right or up, as six or five bits in every letter
          "\x1b%0BBPINSP2PE<=\xd3\xd3O\xde\xbf\xbfO\xdeP\xde\xbf\xbfP\xde;PU500,500"s,
          "BPINSP2PE7<=ssO]`__O]`P]`__P]`;PU"s, "\3IN;SP2;" + square, "IN;SP2;DT@;LBPD0,0;@" + square,
          "IN;SP2;LBthe end is missing\r\n" + square, "IN;SP2;CO PD0,0 is a remark;CO\"PD0,0; as well\";" + square,
          "IN;SP2;" + square + "PG;PD5000,5000;", // on the second sheet
          // Printers have colours instead of pens.
          "\x1b%-1BBPINNP8;" + "PC3,1,2,3;"s + std::string(2000, '\n') + "PC5,205,30,30;SP5;" + square,
          // They also get what is not for a plotter, for example photos.
          "\x1b%-12345X@PJL SET PAPERLENGTH = 11907\n@PJL ENTER LANGUAGE = HPGL2\n\x1b%1B" +
              "BP5,1,1,\"PD0,0;\"INSP2PU10,10\x1b%1A\x1b*v6W\0\3PD0,0;\x1b%1BPA"s + square +
              "\x1b%-12345X@PJL EOJ PD0,0;",
          "\x1b%-12345X@PJL ENTER LANGUAGE=HPGL2\nIN;SP2;" + square,
          // The steps are longer, and those up go down.
          "IN;IP0,8000,8000,0;SC0,100,0,100;SP2;PU10,10;PD90,10,90,90,10,90,10,10;PU50,50;"s,
          "IN;PS4000,2000;SC0,40,0,20;SP2;PU10,5;PD15,5,15,10,10,10,10,5;PU;"s,
          "IN;IP0,0,4000,2000;SC0,1,0,1,1;SP2;PU0,0;PD1,0,1,1,0,1,0,0;PU;"s,
          "IN;SC5,2,7,2,2;SP2;PU10,10;PD110,10,110,110,10,110,10,10;PU;"s})
    {
        const lc::Picture picture = Draw(text, L"square.plt", 1024);
        EXPECT_EQ(picture.width, picture.height) << text;
        EXPECT_TRUE(HasColorNear(picture, 0.04, 0.5, 0xcd1e1e)) << text;
        EXPECT_TRUE(HasColorNear(picture, 0.5, 0.96, 0xcd1e1e)) << text;
        EXPECT_FALSE(HasLineAt(picture, 0.5, 0.5)) << text;
        EXPECT_LT(Covered(picture), 0.05) << text;
    }
    const lc::Picture round = Draw("IN;SP1;PU500,500;CI300;PU500,500;PM0;CI100;PM2;FP;", L"round.hpgl");
    EXPECT_TRUE(HasLineAt(round, 0.5, 0.04));
    EXPECT_TRUE(HasLineAt(round, 0.5, 0.5));
    EXPECT_FALSE(HasLineAt(round, 0.5, 0.2));
    // The paper lies differently, so that everything can be written from left to right. This is how somebody reads it.
    for (const std::string& turn : {"RO90;"s, "RO180;"s, ""s})
    {
        const lc::Picture turned = Draw(
            "IN;" + turn + "SP1;PU0,0;PD2000,0,2000,1000,0,1000,0,0;SP2;PU500,100;PD1500,100;", L"turned.plt", 1024);
        EXPECT_GT(turned.width, turned.height) << turn;
        EXPECT_TRUE(HasColorNear(turned, 0.5, 0.87, 0xcd1e1e)) << turn;
    }
    EXPECT_NO_THROW(Draw("IN;SP-nan;" + square, L"none.plt"));
    EXPECT_TRUE(IsRefused("Include the plot of today, please.", L"letter.plt"));
    EXPECT_TRUE(IsRefused("\x1b%-12345X@PJL ENTER LANGUAGE = PCL\nPD10,10,20,20;", L"letter.plt"));
}

// Instruments draw a curve in the steps of their screen, and a mark on it in those of the plotter.
TEST(Plot, HasStepsOfItsOwn)
{
    const std::string frame = "SP1;PU0,0;PD100,0,100,100,0,100,0,0;";
    const lc::Picture marked = Draw("IN;IP0,0,8000,4000;SC0,100,0,100;" + frame + "PU50,50;SC;SP2;PR;PD800,0;PU;PA;" +
                                        "IP0,0,1000,1000;SC0,1,0,1;SP3;PU0,0;PD1,1;PU;",
                                    L"curve.plt", 1024);
    EXPECT_NEAR(marked.width, 2 * marked.height, 2);
    EXPECT_TRUE(HasColorNear(marked, 0.55, 0.5, 0xcd1e1e)) << "The pen stays where it is.";
    EXPECT_FALSE(HasLineAt(marked, 0.4, 0.5));
    EXPECT_FALSE(HasLineAt(marked, 0.7, 0.5));
    EXPECT_TRUE(HasColorNear(marked, 0.04 + 0.92 / 16, 0.96 - 0.92 / 8, 0x148c32));
    // Programs for construction begin at the upper left corner.
    const lc::Picture down = Draw("IN;PS5000,5000;IP0,0,1000,-1000;IR0,100;SC0,10,0,10;" +
                                      "SP1;PU0,0;PD40,0;SP2;PU0,0;PD0,40;PU;SP3;PU10,40;PD40,40;"s,
                                  L"down.plt", 1024);
    EXPECT_TRUE(HasColorNear(down, 0.6, 0.04, 0x141414));
    EXPECT_TRUE(HasColorNear(down, 0.6, 0.96, 0x148c32));
    // Nothing may go wrong if somebody has forgotten how long a step is.
    EXPECT_NO_THROW(Draw("IN;IP;SC0,0,0,0;IP0,0,0,0;SC1,1;" + frame, L"zero.plt"));
}

TEST(Plot, HasAreas)
{
    const auto draw = [](const std::string& before, const std::string& after) {
        return Draw("IN;SP1;PU0,0;PD1000,0,1000,1000,0,1000,0,0;" + before +
                        "PU200,200;PM0;PD800,200,800,800,200,800;" + after,
                    L"area.plt", 1024);
    };
    constexpr double kLeft = 0.04 + 0.92 * 0.2;
    constexpr uint32_t kRed = 0xcd1e1e;
    const lc::Picture full = draw("SP2;", "PM2;FP;");
    EXPECT_TRUE(IsLike(ColorAt(full, 0.5, 0.5), kRed));
    const lc::Picture edges = draw("SP2;", "PM2;EP;");
    EXPECT_FALSE(HasLineAt(edges, 0.5, 0.5));
    EXPECT_TRUE(HasColorNear(edges, kLeft, 0.5, kRed));
    EXPECT_TRUE(HasColorNear(edges, 1 - kLeft, 0.5, kRed));
    const lc::Picture open = draw("SP2;", "PU;PM2;EP;");
    EXPECT_FALSE(HasLineAt(open, kLeft, 0.5)) << "The pen was up on the way back.";
    EXPECT_TRUE(HasColorNear(open, 1 - kLeft, 0.5, kRed));
    EXPECT_FALSE(HasLineAt(draw("SP2;", "PM2;"), 1 - kLeft, 0.5)) << "Nobody has asked to draw it.";
    const lc::Picture light = draw("SP2;FT10,50;", "PM2;FP;");
    EXPECT_NEAR(ColorAt(light, 0.5, 0.5)[2], (255 + 0x1e) / 2, 3);
    const lc::Picture covered = draw("PC4,255,255,255;PU0,500;PD1000,500;SP4;", "PM2;FP;");
    EXPECT_TRUE(HasLineAt(covered, 0.1, 0.5));
    EXPECT_FALSE(HasLineAt(covered, 0.5, 0.5)) << "It is on top of what was there before.";
    // The next part begins with the first place behind it.
    const lc::Picture parts = draw("SP2;", "PM1;PD400,400,600,400,600,600,400,600;PM2;FP;");
    EXPECT_TRUE(IsLike(ColorAt(parts, 0.5, 0.7), kRed));
    EXPECT_FALSE(HasLineAt(parts, 0.5, 0.5));
}

TEST(Plot, HasCurves)
{
    const auto draw = [](const std::string& curve) {
        return Draw("IN;SP1;PU100,100;PD;" + curve + "PU;", L"curve.plt", 1024);
    };
    const lc::Picture half = draw("AT600,600,1100,100;");
    EXPECT_NEAR(half.width, 2 * half.height, 4);
    EXPECT_TRUE(HasLineAt(half, 0.5, 0.04));
    EXPECT_FALSE(HasLineAt(half, 0.5, 0.9));
    EXPECT_EQ(half.pixels, draw("RT500,500,1000,0;").pixels);
    const lc::Picture below = draw("AT600,-400,1100,100;");
    EXPECT_TRUE(HasLineAt(below, 0.5, 0.96));
    const lc::Picture curve = draw("BZ100,1100,1100,1100,1100,100;");
    EXPECT_NEAR(3 * curve.width, 4 * curve.height, 8);
    EXPECT_TRUE(HasLineAt(curve, 0.5, 0.04));
    EXPECT_EQ(curve.pixels, draw("BR0,1000,1000,1000,1000,0;").pixels);
    EXPECT_NO_THROW(draw("AT200,200,300,300;AT300,300,300,300;"));
}

// --- Figures for games ----------------------------------------------------------------------------------------------

std::string MakeSprite(int width, int height, int depth, const std::vector<std::pair<int, std::string>>& pieces)
{
    std::string frame;
    for (const auto& [kind, content] : pieces)
    {
        frame += Bytes(static_cast<uint32_t>(content.size() + 6)) + Bytes(static_cast<uint16_t>(kind)) + content;
    }
    frame = Bytes(static_cast<uint32_t>(frame.size() + 16)) + "\xfa\xf1"s + Bytes(uint16_t{1}) + std::string(8, '\0') +
            frame;
    std::string header = Bytes(static_cast<uint32_t>(frame.size() + 128)) + "\xe0\xa5"s + Bytes(uint16_t{1}) +
                         Bytes(static_cast<uint16_t>(width)) + Bytes(static_cast<uint16_t>(height)) +
                         Bytes(static_cast<uint16_t>(depth));
    header.resize(128, '\0');
    return header + frame;
}

std::string MakeLayer(int flags, int kind, int depth, int mode, int opacity)
{
    return Bytes(static_cast<uint16_t>(flags)) + Bytes(static_cast<uint16_t>(kind)) +
           Bytes(static_cast<uint16_t>(depth)) + Bytes(0u) + Bytes(static_cast<uint16_t>(mode)) + Byte(opacity) +
           "\0\0\0\1\0x"s;
}

std::string MakeCel(int layer, int x, int y, int width, int height, const std::string& pixels, bool isPacked)
{
    return Bytes(static_cast<uint16_t>(layer)) + Bytes(static_cast<int16_t>(x)) + Bytes(static_cast<int16_t>(y)) +
           "\xff"s + Bytes(static_cast<uint16_t>(isPacked ? 2 : 0)) + std::string(7, '\0') +
           Bytes(static_cast<uint16_t>(width)) + Bytes(static_cast<uint16_t>(height)) +
           (isPacked ? Pack(pixels, MAX_WBITS) : pixels);
}

// The bits of every byte are exchanged.
std::string ToRuida(std::string file)
{
    for (char& letter : file)
    {
        const auto byte = static_cast<uint8_t>(letter);
        const auto exchanged = static_cast<uint8_t>((byte & 0x7e) | (byte & 1) << 7 | byte >> 7);
        letter = static_cast<char>((exchanged ^ 0x88) + 1);
    }
    return file;
}

TEST(LaserJob, IsDrawnInItsColors)
{
    const auto number = [](int value) {
        std::string text;
        for (int shift = 28; shift >= 0; shift -= 7)
        {
            text += static_cast<char>(static_cast<uint32_t>(value) >> shift & (shift == 28 ? 15 : 127));
        }
        return text;
    };
    const auto goTo = [&](bool isOn, int x, int y) { return (isOn ? "\xa8"s : "\x88"s) + number(x) + number(y); };
    const std::string head =
        "\xd8\x12\xf0\xf1\x02\0\xd8\0"s + "\xca\6\0"s + number(0x0000ff) + "\xca\6\1"s + number(0xff0000) + "\xca\2\0"s;
    // A square, whose last two sides say how far it is instead of where, and a line in another colour
    const std::string square = goTo(false, 0, 0) + goTo(true, 100'000, 0) + goTo(true, 100'000, 8000) +
                               "\xa9\0\0\x3e\x40"s + goTo(true, 100'000, 100'000) + goTo(true, 0, 100'000) +
                               goTo(true, 0, 0);
    const std::string line = "\xca\2\1"s + goTo(false, 20'000, 80'000) + goTo(true, 40'000, 80'000);
    constexpr int kLarge = 1024; // so that every line has at least a pixel for itself
    const lc::Picture picture = Draw(ToRuida(head + square + line + "\xd7"), L"job.rd", kLarge);
    EXPECT_TRUE(HasColorNear(picture, 0.5, 0.04, 0xff0000));
    EXPECT_TRUE(HasColorNear(picture, 0.96, 0.5, 0xff0000));
    EXPECT_TRUE(HasColorNear(picture, 0.3, 0.77, 0x0000ff)) << "What is far from the beginning is far down.";
    EXPECT_FALSE(HasColorNear(picture, 0.3, 0.23, 0x0000ff));
    EXPECT_TRUE(IsRefused(ToRuida("\xd8\x12\xf0\xf1\x02\0\xd8\0"s), L"empty.rd"));
}

TEST(Cutter, FilesHaveAPicture)
{
    const std::string png = MakePng(0xff0000);
    std::string pixels;
    for (int i = 0; i < 16; ++i)
    {
        pixels += "\xff\0\0"s; // blue
    }
    const std::string bitmap = "BM" + Bytes(static_cast<uint32_t>(54 + pixels.size())) + Bytes(0u) + Bytes(54u) +
                               Bytes(40u) + Bytes(4u) + Bytes(4u) + Bytes(uint16_t{1}) + Bytes(uint16_t{24}) +
                               std::string(24, '\0') + pixels;
    const Color red = {255, 0, 0};
    const Color blue = {0, 0, 255};
    EXPECT_EQ(ColorAt(Draw("silhouette05;" + std::string(20, '\0') + png + "more", L"a.studio3"), 0.5, 0.5), red);
    EXPECT_EQ(ColorAt(Draw("#FCM0100BM" + std::string(20, '\0') + bitmap + "more", L"a.fcm"), 0.5, 0.5), blue);
    const std::string project =
        R"({"canvasId":"1","canvas":[],"cover":"data:image/png;base64,)" + EncodeBase64(png) + R"("})";
    EXPECT_EQ(ColorAt(Draw(project, L"a.xcs"), 0.5, 0.5), red);
    EXPECT_EQ(ColorAt(Draw(MakeStorage({{"PreviewData/Preview2D_GIF", png}, {"VectorData/2dDataV2", "a"}}), L"a.crv"),
                      0.5, 0.5),
              red);
}

TEST(Sprite, HasLargePixels)
{
    const std::string red = "\xff\0\0\xff"s;
    const std::string white = "\xff\xff\xff\xff"s;
    const std::string grey = "\x80\x80\x80\xff"s;
    const std::string nothing(4, '\0');
    for (const bool isPacked : {false, true})
    {
        // Two pixels, and one more to the right in the second layer, which also makes one of the others darker
        const std::string file = MakeSprite(4, 2, 32,
                                            {{0x2004, MakeLayer(1, 0, 0, 0, 255)},
                                             {0x2004, MakeLayer(0, 1, 0, 0, 255)}, // a group that is hidden
                                             {0x2004, MakeLayer(1, 0, 1, 0, 255)}, // and what is in it
                                             {0x2004, MakeLayer(1, 0, 0, 1, 255)},
                                             {0x2005, MakeCel(0, 0, 0, 2, 2, red + white + nothing + white, isPacked)},
                                             {0x2005, MakeCel(2, 0, 0, 1, 1, white, isPacked)},
                                             {0x2005, MakeCel(3, 1, 0, 3, 1, grey + nothing + red, isPacked)}});
        const lc::Picture picture = Draw(file, L"figure.aseprite");
        ASSERT_EQ(picture.width, 256);
        ASSERT_EQ(picture.height, 128);
        EXPECT_EQ(ColorAt(picture, 0.01, 0.01), (Color{255, 0, 0}));
        EXPECT_EQ(ColorAt(picture, 0.249, 0.49), (Color{255, 0, 0})) << "the edge is sharp";
        EXPECT_EQ(ColorAt(picture, 0.26, 0.01), (Color{128, 128, 128}));
        EXPECT_EQ(ColorAt(picture, 0.26, 0.99), (Color{255, 255, 255}));
        EXPECT_EQ(ColorAt(picture, 0.99, 0.01), (Color{255, 0, 0}));
        const auto alphaAt = [&](int x, int y) { return picture.pixels[size_t{4} * (size_t{1} * y * 256 + x) + 3]; };
        EXPECT_EQ(alphaAt(10, 100), 0);
        EXPECT_EQ(alphaAt(150, 10), 0);
        EXPECT_EQ(alphaAt(250, 10), 255);
    }
    // Numbers of a palette, of which one means that nothing is there
    const std::string palette =
        Bytes(256u) + Bytes(1u) + Bytes(2u) + std::string(8, '\0') + "\0\0\0\xff\0\xff"s + "\1\0\0\0\xff\xff\1\0a"s;
    std::string indexed = MakeSprite(
        3, 1, 8,
        {{0x2019, palette}, {0x2004, MakeLayer(1, 0, 0, 0, 255)}, {0x2005, MakeCel(0, 0, 0, 3, 1, "\1\2\0"s, true)}});
    const lc::Picture picture = Draw(indexed, L"figure.ase");
    EXPECT_EQ(ColorAt(picture, 0.1, 0.5), (Color{0, 255, 0}));
    EXPECT_EQ(ColorAt(picture, 0.5, 0.5), (Color{0, 0, 255}));
    EXPECT_EQ(picture.pixels[size_t{4} * (picture.width - 1) + 3], 0);
    EXPECT_TRUE(IsRefused(indexed.substr(0, 200), L"figure.ase"));
}

// --- Fonts for websites ---------------------------------------------------------------------------------------------

// The same tables as in the font of Windows, with another list of them
std::string MakeWebFont(const std::filesystem::path& path)
{
    const std::vector<uint8_t> data = ReadFile(path);
    const std::string font(data.begin(), data.end());
    const int count = static_cast<uint8_t>(font[5]);
    std::string list;
    std::string tables;
    for (int i = 0; i < count; ++i)
    {
        const std::string entry = font.substr(12 + 16 * i, 16); // the name, a sum, the place and the length
        const auto numberAt = [&](size_t place) {
            uint32_t number = 0;
            for (size_t byte = 0; byte < 4; ++byte)
            {
                number = number << 8 | static_cast<uint8_t>(entry[place + byte]);
            }
            return number;
        };
        const std::string place = BigBytes(static_cast<uint32_t>(44 + 20 * count + tables.size()));
        list += entry.substr(0, 4) + place + entry.substr(12, 4) + entry.substr(12, 4) + entry.substr(4, 4);
        tables += font.substr(numberAt(8), numberAt(12));
        tables.resize((tables.size() + 3) / 4 * 4, '\0');
    }
    return "wOFF" + font.substr(0, 4) + BigBytes(static_cast<uint32_t>(44 + list.size() + tables.size())) +
           BigBytes(static_cast<uint16_t>(count)) + "\0\0"s + BigBytes(static_cast<uint32_t>(font.size())) +
           std::string(24, '\0') + list + tables;
}

TEST(WebFont, ShowsItsLetters)
{
    std::array<wchar_t, MAX_PATH> windows{};
    ASSERT_NE(GetWindowsDirectoryW(windows.data(), MAX_PATH), 0u);
    const std::filesystem::path fonts = std::filesystem::path(windows.data()) / L"Fonts";
    const std::string file = MakeWebFont(fonts / L"arial.ttf");
    const lc::Picture letters = Draw(file, L"arial.woff");
    EXPECT_EQ(letters.width, 256);
    EXPECT_EQ(letters.height, 256);
    EXPECT_GT(Covered(letters), 0.08);
    EXPECT_LT(Covered(letters), 0.4);
    EXPECT_FALSE(HasLineAt(letters, 0.5, 0.1)); // It is one row in the middle.
    EXPECT_TRUE(IsRefused(file.substr(0, 1000), L"arial.woff"));
    EXPECT_TRUE(IsRefused("wOF2" + file.substr(4), L"arial.woff2"));
}

} // namespace
} // namespace lctest
