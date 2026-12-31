#include "pch.h"

#include "common/text.h"
#include "image/drawing.h"
#include "image/embroidery_reader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Color = Drawing::Color;
using Place = Drawing::Place;
using Bytes = std::vector<uint8_t>;
using Part = std::span<const uint8_t>;

constexpr HRESULT kDamaged = WINCODEC_ERR_BADIMAGE;

// --- Threads -------------------------------------------------------------------------------------------------------

// Many files only have the numbers of threads, and every maker counts them in another way. These are the colours that
// belong to them, as in https://github.com/EmbroidePy/pyembroidery.
constexpr uint32_t kBrother[] = {
    0x000000, 0x0e1f7c, 0x0a55a3, 0x008777, 0x4b6baf, 0xed171f, 0xd15c00, 0x913697, 0xe49acb, 0x915fac, 0x9ed67d,
    0xe8a900, 0xfeba35, 0xffff00, 0x70bc1f, 0xba9800, 0xa8a8a8, 0x7d6f00, 0xffffb3, 0x4f5556, 0x000000, 0x0b3d91,
    0x770176, 0x293133, 0x2a1301, 0xf64a8a, 0xb27624, 0xfcbbc5, 0xfe370f, 0xf0f0f0, 0x6a1c8a, 0xa8ddc4, 0x2584bb,
    0xfeb343, 0xfff36b, 0xd0a660, 0xd15400, 0x66ba49, 0x134a46, 0x878787, 0xd8ccc6, 0x435607, 0xfdd9de, 0xf993bc,
    0x003822, 0xb2afd4, 0x686ab0, 0xefe3b9, 0xf73866, 0xb54b64, 0x132b1a, 0xc70156, 0xfe9e32, 0xa8deeb, 0x00673e,
    0x4e2990, 0x2f7e20, 0xffcccc, 0xffd911, 0x095ba6, 0xf0f970, 0xe3f35b, 0xff9900, 0xfff08d, 0xffc8c8,
};
constexpr uint32_t kJanome[] = {
    0x000000, 0x000000, 0xffffff, 0xffff17, 0xff6600, 0x2f5933, 0x237336, 0x65c2c8, 0xab5a96, 0xf669a0,
    0xff0000, 0xb1704e, 0x0b2f84, 0xe4c35d, 0x481a05, 0xac9cc7, 0xfcf294, 0xf999b7, 0xfab381, 0xc9a480,
    0x970533, 0xa0b8cc, 0x7fc21c, 0xe5e5e5, 0x889b9b, 0x98d6bd, 0xb2e1e3, 0x368ba0, 0x4f83ab, 0x386a91,
    0x071650, 0xf999a2, 0xf9676b, 0xe3311f, 0xe2a188, 0xb59474, 0xe4cf99, 0xffcb00, 0xe1add4, 0xc3007e,
    0x80004b, 0x540571, 0xb10525, 0xcae0c0, 0x899856, 0x5c941a, 0x003114, 0x5dae94, 0x4cbf8f, 0x007772,
    0x595b61, 0xfffff2, 0xb15818, 0xcb8a07, 0x986c80, 0x98692d, 0x4d3419, 0x4c330b, 0x33200a, 0x523a97,
    0x0d217e, 0x1e77ac, 0xb2dd53, 0xf33689, 0xde649e, 0x984161, 0x4c5612, 0x4c881f, 0xe4de79, 0xcb8a1a,
    0xcba21c, 0xff9805, 0xfcb257, 0xffe505, 0xf0331f, 0x1a842d, 0x386cae, 0xe3c4b4, 0xe3ac81,
};
constexpr uint32_t kOldJanome[] = {
    0x000000, 0x000000, 0xffffff, 0xffff17, 0xfaa060, 0x5c7649, 0x40c030, 0x65c2c8, 0xac80be, 0xf5bccb,
    0xff0000, 0xc08000, 0x0000f0, 0xe4c35d, 0xa52a2a, 0xd5b0d4, 0xfcf294, 0xf0d0c0, 0xffc000, 0xc9a480,
    0x9b3d4b, 0xa0b8cc, 0x7fc21c, 0xb9b9b9, 0xa0a0a0, 0x98d6bd, 0xb8f0f0, 0x368ba0, 0x4f83ab, 0x386a91,
    0x00206b, 0xe5c5ca, 0xf9676b, 0xe3311f, 0xe2a188, 0xb59474, 0xe4cf99, 0xe1cb00, 0xe1add4, 0xc3007e,
    0x80004b, 0xa060b0, 0xc04020, 0xcae0c0, 0x899856, 0x00aa00, 0x218a21, 0x5dae94, 0x4cbf8f, 0x007772,
    0x707070, 0xf2ffff, 0xb15818, 0xcb8a07, 0xf7927b, 0x98692d, 0xa27148, 0x7b554a, 0x4f3946, 0x523a97,
    0x0000a0, 0x0096de, 0xb2dd53, 0xfa8fbb, 0xde649e, 0xb55066, 0x5e5747, 0x4c881f, 0xe4dc79, 0xcb8a1a,
    0xc6aa42, 0xecb02c, 0xf88040, 0xffe505, 0xfa7a7a, 0x6be000, 0x386cae, 0xd0bab0, 0xe3be81,
};
constexpr uint32_t kHusqvarna[] = {
    0x000000, 0x0000e7, 0x00c600, 0xff0000, 0x840084, 0xffff00, 0x848484, 0x8484e7, 0x00ff84, 0xff7b31,
    0xff8ca5, 0x845200, 0xffffff, 0x000084, 0x008400, 0x7b0000, 0xff6384, 0x522952, 0xff00ff, 0xffde00,
    0xffff9c, 0x525252, 0xd6d6d6, 0xff5208, 0xff9c5a, 0xff52b5, 0xffc6de, 0x523100, 0xb5a584,
};
constexpr uint32_t kDesigner[] = {
    0x000000, 0x0000ff, 0x33cc66, 0xff0000, 0xff00ff, 0xffff00, 0x7f7f7f, 0x339aff, 0x00ff00, 0xff7f00, 0xffa0b4,
    0x994b00, 0xffffff, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0xff7f7f, 0xff7fff, 0xffff99,
    0xc0c0c0, 0x000000, 0x000000, 0xffa541, 0xffcccc, 0xaf5a0a, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000,
    0x00007f, 0x007f00, 0x7f0000, 0x7f007f, 0xc8c800, 0x3c3c3c, 0x000000, 0x000000, 0xe83f00, 0xff667a,
};
// Others only say when somebody has to take another thread, and not which one.
constexpr uint32_t kUsual[] = {
    0x1d4e9e, 0xc8102e, 0x2e8b3d, 0xf2b705, 0x6b2c91, 0xe8731a,
    0x1a9ba1, 0x8b4a2b, 0xe5679a, 0x3b3b3b, 0x7fb238, 0x9aa5b1,
};

Color ToColor(uint32_t number) noexcept
{
    return {static_cast<uint8_t>(number >> 16), static_cast<uint8_t>(number >> 8), static_cast<uint8_t>(number)};
}

Color FromPalette(std::span<const uint32_t> palette, size_t number) noexcept
{
    return ToColor(palette[number % palette.size()]);
}

// --- Sewing --------------------------------------------------------------------------------------------------------

// What a machine does, one stitch after the other. Lengths are tenths of a millimetre.
class Sewing
{
public:
    void Stitch(double x, double y)
    {
        m_needle = {m_needle.x + x, m_needle.y + y};
        m_isSewing = m_isSewing || IsSecondHalf(x, y);
        if (!m_isSewing)
        {
            m_runs.push_back({.thread = m_thread});
            m_isSewing = true;
        }
        m_runs.back().places.push_back(m_needle);
        constexpr size_t kMostStitches = 4'000'000;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_stitches > kMostStitches);
    }
    // Moves without sewing. The thread that lies there is cut off.
    void Jump(double x, double y) noexcept
    {
        m_needle = {m_needle.x + x, m_needle.y + y};
        m_jump = m_isSewing ? Place{x, y} : Place();
        m_isSewing = false;
    }
    void Move(double x, double y, bool isJump) { isJump ? Jump(x, y) : Stitch(x, y); }
    void MoveTo(const Place& place, bool isJump) { Move(place.x - m_needle.x, place.y - m_needle.y, isJump); }
    void Cut() noexcept
    {
        m_isSewing = false;
        m_jump = {};
    }
    void TakeThread(size_t number) noexcept
    {
        m_thread = number;
        Cut();
    }
    void TakeNextThread() noexcept { TakeThread(m_thread + 1); }

    // How many stitches there are that go somewhere
    size_t Count() const noexcept
    {
        size_t count = 0;
        for (const Run& run : m_runs)
        {
            for (size_t i = 1; i < run.places.size(); ++i)
            {
                count += run.places[i].x != run.places[i - 1].x || run.places[i].y != run.places[i - 1].y ? 1 : 0;
            }
        }
        return count;
    }

    Drawing Finish(const std::vector<Color>& threads) &&
    {
        THROW_HR_IF(kDamaged, Count() == 0);
        constexpr double kThick = 4.4; // so that nothing can be seen between them
        Drawing drawing{.pen = Drawing::Pen::Thread};
        double all = 0;
        double bright = 0;
        for (Run& run : m_runs)
        {
            const Color color = run.thread < threads.size() ? threads[run.thread] : FromPalette(kUsual, run.thread);
            constexpr int kBright = 205;
            const int luma = (77 * color[0] + 150 * color[1] + 29 * color[2]) / 256;
            all += static_cast<double>(run.places.size());
            bright += luma > kBright ? static_cast<double>(run.places.size()) : 0;
            drawing.strokes.push_back({.places = std::move(run.places), .color = color, .width = kThick});
        }
        // White threads are for dark cloth.
        if (bright > 0.6 * all)
        {
            drawing.paper = {62, 70, 86};
        }
        return drawing;
    }

private:
    struct Run
    {
        size_t thread = 0;
        std::vector<Place> places;
    };

    // A stitch that is too long for a machine consists of a jump and another stitch, which are the same.
    bool IsSecondHalf(double x, double y) const noexcept
    {
        constexpr double kLong = 25;
        constexpr double kRounded = 2;
        return std::hypot(x, y) > kLong && std::hypot(x - m_jump.x, y - m_jump.y) < kRounded;
    }

    Place m_needle;
    Place m_jump; // if there was one since the last stitch
    std::vector<Run> m_runs;
    size_t m_thread = 0;
    size_t m_stitches = 0;
    bool m_isSewing = false;
};

// --- Reading -------------------------------------------------------------------------------------------------------

// Goes through a file. Throws at its end.
class Cursor
{
public:
    explicit Cursor(Part data, size_t place = 0) : m_data(data), m_place(std::min(place, data.size())) {}

    size_t Place() const noexcept { return m_place; }
    size_t Left() const noexcept { return m_data.size() - m_place; }
    void Skip(size_t length)
    {
        THROW_HR_IF(kDamaged, length > Left());
        m_place += length;
    }
    Part Take(size_t length)
    {
        Skip(length);
        return m_data.subspan(m_place - length, length);
    }
    uint8_t Byte() { return Take(1).front(); }
    int SignedByte() { return static_cast<int8_t>(Byte()); }
    uint32_t Little(size_t length)
    {
        uint32_t number = 0;
        const Part bytes = Take(length);
        for (size_t i = length; i > 0; --i)
        {
            number = number << 8 | bytes[i - 1];
        }
        return number;
    }
    uint32_t Big(size_t length)
    {
        uint32_t number = 0;
        for (const uint8_t byte : Take(length))
        {
            number = number << 8 | byte;
        }
        return number;
    }
    // Is what comes next?
    bool IsAt(std::string_view bytes) const noexcept
    {
        return Left() >= bytes.size() && std::ranges::equal(m_data.subspan(m_place, bytes.size()), bytes, {}, {},
                                                            [](char byte) { return static_cast<uint8_t>(byte); });
    }

private:
    Part m_data;
    size_t m_place = 0;
};

// Newer versions have the colours that somebody has chosen. Empty if there are none, or if fills come before them.
std::vector<Color> ReadChosenThreads(Cursor file, int version)
{
    constexpr int kFirst = 50;
    if (version < kFirst)
    {
        return {};
    }
    const auto skipText = [&] { file.Skip(file.Byte()); };
    file.Skip(4);
    for (int i = 0; i < 5; ++i)
    {
        skipText(); // the name, the kind, who has made it, what to search for, and remarks
    }
    if (version >= 90)
    {
        file.Skip(14);
        skipText(); // the frame for the cloth
    }
    file.Skip(version >= 100 ? 38 : version >= 90 ? 30 : version >= 80 ? 38 : version >= 60 ? 36 : 24);
    skipText(); // a picture that is somewhere else
    file.Skip(version >= 90 ? 34 : version >= 80 ? 26 : 24);
    for (int i = 0; i < 3; ++i)
    {
        if (file.Little(2) != 0)
        {
            return {};
        }
    }
    constexpr size_t kLeast = 12; // bytes for every one
    std::vector<Color> threads(std::min<size_t>(file.Little(2), file.Left() / kLeast));
    for (Color& thread : threads)
    {
        skipText(); // its number in the shop
        thread = ToColor(file.Big(3));
        file.Skip(5);
        for (int i = 0; i < 3; ++i)
        {
            skipText(); // what it is called, and who makes it
        }
    }
    return threads;
}

// Brother and Babylock, .pes and .pec. The first has everything twice: shapes for the program, and stitches for the
// machine.
Drawing ReadBrother(Part data)
{
    Cursor file(data, 4);
    int version = 0;
    for (const uint8_t digit : file.Take(4))
    {
        version = 10 * version + (digit & 0xf);
    }
    std::vector<Color> chosen;
    size_t place = file.Place();
    if (Cursor(data).IsAt("#PES"sv))
    {
        place = file.Little(4);
        try
        {
            chosen = ReadChosenThreads(file, version);
        }
        CATCH_LOG(); // There still are the numbers.
    }

    Cursor stitches(data, place);
    stitches.Skip(48);
    const Part numbers = stitches.Take((stitches.Byte() + size_t{1}) % 256);
    std::vector<Color> threads;
    std::map<uint8_t, Color> known;
    for (const uint8_t number : numbers)
    {
        // If there are fewer threads than changes, they are chosen in the order in which they are needed.
        const Color next = known.size() < chosen.size() ? chosen[known.size()] : FromPalette(kBrother, number);
        threads.push_back(known.try_emplace(number, next).first->second);
    }
    if (chosen.size() >= threads.size())
    {
        threads = chosen;
    }

    constexpr size_t kStitches = 528;
    stitches = Cursor(data, place + kStitches);
    Sewing sewing;
    while (stitches.Left() >= 2 && !stitches.IsAt("\xff\0"sv))
    {
        if (stitches.IsAt("\xfe\xb0"sv))
        {
            stitches.Skip(std::min<size_t>(stitches.Left(), 3));
            sewing.TakeNextThread();
            continue;
        }
        int signs = 0;
        const auto takeLength = [&] {
            const int first = stitches.Byte();
            if ((first & 0x80) == 0)
            {
                return (first ^ 0x40) - 0x40;
            }
            signs |= first;
            const int both = first << 8 | stitches.Byte();
            return ((both & 0xfff) ^ 0x800) - 0x800;
        };
        const int x = takeLength();
        const int y = -takeLength();
        if ((signs & 0x20) != 0)
        {
            sewing.Cut();
        }
        sewing.Move(x, y, (signs & 0x30) != 0);
    }
    return std::move(sewing).Finish(threads);
}

// --- Orders --------------------------------------------------------------------------------------------------------

// What a machine has to do. All other numbers, from 0 on, are those of a needle, which has a thread of its own.
enum Order : int
{
    Unknown = -10,
    End,
    Nothing,
    Stitch,
    Jump,
    Cut,
    NextThread,
};

// False at the end
bool Obey(int order, double x, double y, Sewing& sewing)
{
    switch (order)
    {
    case Unknown:
    case End:
        return false;
    case Nothing:
        return true;
    case Stitch:
        sewing.Stitch(x, y);
        return true;
    case Jump:
        sewing.Jump(x, y);
        return true;
    case Cut:
        sewing.Cut();
        return true;
    case NextThread:
        sewing.Jump(x, y);
        sewing.TakeNextThread();
        return true;
    default:
        sewing.Jump(x, y);
        sewing.TakeThread(static_cast<size_t>(order));
        return true;
    }
}

// Tajima, .dst. Every bit of three bytes stands for a length of 1, 3, 9, 27 or 81, in one of four directions.
void SewLikeTajima(Cursor file, Sewing& sewing)
{
    for (bool isGoingOn = true; isGoingOn && file.Left() >= 3;)
    {
        const uint32_t bits = file.Big(3);
        const auto length = [&](std::initializer_list<int> places, int other) {
            int sum = 0;
            int value = 1;
            for (const int place : places)
            {
                sum += value * (static_cast<int>(bits >> place & 1) - static_cast<int>(bits >> (place + other) & 1));
                value *= 3;
            }
            return sum;
        };
        const auto has = [&](uint32_t sign) { return (bits & sign) == sign; };
        const int order = has(0xf3) ? End : has(0xc3) ? NextThread : has(0x43) ? Cut : has(0x83) ? Jump : Stitch;
        isGoingOn = Obey(order, length({16, 8, 18, 10, 2}, 1), length({23, 15, 21, 13, 5}, -1), sewing);
    }
}

// Large machines get three bytes for every stitch: how far to go to the right and up, and what to do, which also has a
// bit for each of the other directions.
struct Layout
{
    size_t order = 0; // which of the three it is
    size_t x = 0;
    size_t y = 0;
    int left = 0;
    int down = 0;
    int (*read)(int byte);
};

// False if this is something else.
bool SewLike(const Layout& layout, Cursor file, Sewing& sewing)
{
    while (file.Left() >= 3)
    {
        const Part bytes = file.Take(3);
        const int byte = bytes[layout.order];
        const int x = (byte & layout.left) != 0 ? -bytes[layout.x] : bytes[layout.x];
        const int y = (byte & layout.down) != 0 ? -bytes[layout.y] : bytes[layout.y];
        const int order = layout.read(byte);
        if (!Obey(order, x, y, sewing))
        {
            return order == End;
        }
    }
    return true;
}

// Barudan, .dsb
int ReadBarudan(int byte)
{
    const int kind = byte & 0x1f;
    return byte == 0xf8                  ? End
           : byte == 0xe7                ? Cut
           : byte == 0xe8                ? Nothing
           : byte >= 0xe9 && byte < 0xf8 ? byte - 0xe9
           : kind == 0                   ? Stitch
           : kind == 1                   ? Jump
                                         : Unknown;
}

// ZSK, .dsz
int ReadZsk(int byte)
{
    const int kind = byte & 0x1f;
    return kind == 0                      ? Stitch
           : kind == 1                    ? Jump
           : byte == 0x82                 ? Nothing
           : byte == 0x9b                 ? Cut
           : byte >= 0x83 && byte <= 0x9a ? (byte - 0x83) / 2
                                          : Unknown;
}

// Barudan, .u01
int ReadNewBarudan(int byte)
{
    const int kind = byte & 0x1f;
    return kind <= 5      ? (kind % 2 == 0 ? Stitch : Jump)
           : kind <= 8    ? Jump
           : kind <= 0x17 ? kind - 9
           : kind == 0x18 ? End
                          : Unknown;
}

// Toyota, .10o
int ReadToyota(int byte)
{
    const int kind = byte & 0x1f;
    return kind == 0                      ? Stitch
           : kind == 0x10                 ? Jump
           : byte == 0x85                 ? NextThread
           : byte == 0x81                 ? Cut
           : byte == 0x82 || byte == 0x8a ? Nothing
           : byte == 0x87                 ? End
                                          : Unknown;
}

constexpr Layout kBarudan = {.order = 0, .x = 2, .y = 1, .left = 0x20, .down = 0x40, .read = ReadBarudan};
constexpr Layout kNewBarudan = {.order = 0, .x = 2, .y = 1, .left = 0x20, .down = 0x40, .read = ReadNewBarudan};
constexpr Layout kToyota = {.order = 0, .x = 2, .y = 1, .left = 0x20, .down = 0x40, .read = ReadToyota};
constexpr Layout kZsk = {.order = 2, .x = 1, .y = 0, .left = 0x40, .down = 0x20, .read = ReadZsk};

// All kinds that begin with the same text of 512 bytes. Names are not always right, but only one of them makes sense.
Drawing ReadTajima(Part data)
{
    constexpr size_t kHeader = 512;
    const Cursor file(data, kHeader);
    std::vector<Color> threads;
    std::string_view text(reinterpret_cast<const char*>(data.data()), std::min(data.size(), kHeader));
    constexpr std::string_view kThread = "TC:#"; // Some programs add them.
    for (size_t place = text.find(kThread); place != text.npos; place = text.find(kThread, place + 1))
    {
        const std::string number(text.substr(place + kThread.size(), 6));
        threads.push_back(ToColor(static_cast<uint32_t>(strtoul(number.c_str(), nullptr, 16))));
    }

    size_t tajima = 0; // stitches in which two bits are set that always are
    const size_t stitches = file.Left() / 3;
    for (size_t i = 0; i < stitches; ++i)
    {
        tajima += (data[kHeader + 3 * i + 2] & 3) == 3 ? 1 : 0;
    }
    if (10 * tajima > 9 * stitches)
    {
        Sewing sewing;
        SewLikeTajima(file, sewing);
        return std::move(sewing).Finish(threads);
    }
    // Nothing is always the same in the others, so the text has to be there. AutoCAD uses one of the names as well.
    const bool hasText = text.starts_with("LA:"sv);
    for (const Layout& layout : {kBarudan, kZsk, kNewBarudan})
    {
        Sewing sewing;
        if (hasText && SewLike(layout, file, sewing))
        {
            return std::move(sewing).Finish(threads);
        }
    }
    THROW_HR(kDamaged);
}

Drawing ReadNewBarudan(Part data)
{
    Sewing sewing;
    const bool isKnown = Cursor(data).IsAt("00000000"sv) && SewLike(kNewBarudan, Cursor(data, 256), sewing);
    THROW_HR_IF(kDamaged, !isKnown);
    return std::move(sewing).Finish({});
}

Drawing ReadToyota(Part data)
{
    Sewing sewing;
    THROW_HR_IF(kDamaged, !SewLike(kToyota, Cursor(data), sewing));
    return std::move(sewing).Finish({});
}

// Pfaff machines for the industry, .ksm. The needle stays up from one order to another.
Drawing ReadIndustry(Part data)
{
    Cursor file(data, 504);
    THROW_HR_IF(kDamaged, !file.IsAt("\0\0\0\0\0\0\0\0"sv)); // The header ends with nothing.
    file.Skip(8);
    Sewing sewing;
    bool isUp = false;
    while (file.Left() >= 3)
    {
        const int up = file.Byte();
        const int right = file.Byte();
        const int byte = file.Byte();
        if (up != 0 || right != 0)
        {
            sewing.Move((byte & 0x40) != 0 ? -right : right, (byte & 0x20) != 0 ? -up : up, isUp);
        }
        const int kind = byte & 0x1f;
        if (kind == 0x07 || kind == 0x13 || kind == 0x1d)
        {
            isUp = true;
        }
        else if (kind >= 0x0b && kind <= 0x12)
        {
            sewing.TakeThread(static_cast<size_t>(kind) - 0x0b);
            isUp = true;
        }
        else if ((kind >= 0x17 && kind <= 0x19) || kind == 0x1b)
        {
            isUp = false;
        }
        else if (kind != 0 && kind != 5)
        {
            break;
        }
    }
    return std::move(sewing).Finish({});
}

// Machines for the home often get two bytes for every stitch, how far to go to the right and up. If the first one is
// the smallest number that there is, the second one says what to do, and two others follow.
bool SewPairs(Cursor file, Sewing& sewing, int (*read)(int byte))
{
    constexpr int kSmallest = -128;
    while (file.Left() >= 2)
    {
        int x = file.SignedByte();
        int y = file.SignedByte();
        int order = Stitch;
        if (x == kSmallest)
        {
            order = read(y & 0xff);
            x = file.Left() >= 2 ? file.SignedByte() : 0;
            y = file.Left() >= 1 ? file.SignedByte() : 0;
        }
        if (!Obey(order, x, y, sewing))
        {
            return order == End;
        }
    }
    return true;
}

// Janome, .jef
Drawing ReadJanome(Part data)
{
    Cursor file(data);
    const size_t begin = file.Little(4);
    file.Skip(20);
    const size_t count = std::min<size_t>(file.Little(4), file.Left() / 4);
    file.Skip(88);
    std::vector<Color> threads;
    for (size_t i = 0; i < count && file.Left() >= 4; ++i)
    {
        // Without a number, the machine only stops.
        const uint32_t signedNumber = file.Little(4);
        const size_t number = (signedNumber >> 31) != 0 ? 0 - signedNumber : signedNumber;
        threads.push_back(number > 0 || threads.empty() ? FromPalette(kJanome, number) : threads.back());
    }
    Sewing sewing;
    SewPairs(Cursor(data, begin), sewing, [](int byte) -> int {
        return byte == 1 ? NextThread : byte == 2 ? Jump : End;
    });
    return std::move(sewing).Finish(threads);
}

// Janome, .sew
Drawing ReadOldJanome(Part data)
{
    constexpr size_t kStitches = 0x1d78;
    constexpr size_t kMostThreads = 255;
    Cursor file(data);
    const size_t count = file.Little(2);
    THROW_HR_IF(kDamaged, count > kMostThreads);
    std::vector<Color> threads(std::min(count, file.Left() / 2));
    for (Color& thread : threads)
    {
        thread = FromPalette(kOldJanome, file.Little(2));
    }
    Sewing sewing;
    SewPairs(Cursor(data, kStitches), sewing, [](int byte) -> int {
        return (byte & 1) != 0 ? NextThread : byte == 2 || byte == 4 ? Jump : byte == 0x10 ? Stitch : End;
    });
    return std::move(sewing).Finish(threads);
}

// Melco and Bernina, .exp. Compilers and other programs use this name as well, for something else or for a text.
Drawing ReadMelco(Part data)
{
    const Cursor file(data);
    const bool isForLinker = file.IsAt("\x64\x86"sv) || file.IsAt("\x4c\x01"sv) || file.IsAt("\x64\xaa"sv);
    const bool isText = std::ranges::none_of(data, [](uint8_t byte) { return byte >= 0x80; });
    THROW_HR_IF(kDamaged, isForLinker || isText);
    Sewing sewing;
    const bool isKnown = SewPairs(file, sewing, [](int byte) -> int {
        return byte == 0x80 ? Cut : byte == 1 ? NextThread : byte == 2 ? Stitch : byte == 4 ? Jump : Unknown;
    });
    // Only the last few bytes can be something that nobody knows. Every stitch has two.
    THROW_HR_IF(kDamaged, !isKnown && 20 * sewing.Count() < 9 * data.size());
    return std::move(sewing).Finish({});
}

// Singer, .xxx
Drawing ReadSinger(Part data)
{
    THROW_HR_IF(kDamaged, !Cursor(data).IsAt("\0\0\0\0"sv));
    Cursor file(data, 0x27);
    const size_t count = file.Little(2);
    file = Cursor(data, 0x100);
    Sewing sewing;
    while (file.Left() >= 4)
    {
        const int first = file.Byte();
        if (first == 0x7d || first == 0x7e)
        {
            const auto x = static_cast<int16_t>(file.Little(2));
            const auto y = static_cast<int16_t>(file.Little(2));
            sewing.Jump(x, y);
            continue;
        }
        const int second = file.SignedByte();
        if (first != 0x7f)
        {
            sewing.Stitch(static_cast<int8_t>(first), second);
            continue;
        }
        const int x = file.SignedByte();
        const int y = file.SignedByte();
        const bool isEnd = second == 0x7f || second == 0x18;
        Obey(second == 1 || second == 3 ? Jump : isEnd ? End : second >= 8 ? NextThread : Nothing, x, y, sewing);
        if (isEnd)
        {
            break;
        }
    }
    std::vector<Color> threads;
    file.Skip(std::min<size_t>(file.Left(), 2));
    while (threads.size() < count && file.Left() >= 4)
    {
        threads.push_back(ToColor(file.Big(4)));
    }
    return std::move(sewing).Finish(threads);
}

// Pfaff, .pcs. It counts in another unit, and from the corner of the frame.
Drawing ReadPfaff(Part data)
{
    constexpr double kUnit = 5 / 3.0;
    Cursor file(data);
    file.Skip(2); // the version, and the size of the frame
    std::vector<Color> threads(std::min<size_t>(file.Little(2), file.Left() / 4));
    for (Color& thread : threads)
    {
        thread = ToColor(file.Big(3));
        file.Skip(1);
    }
    file.Skip(2);
    const auto takePlace = [&] {
        file.Skip(1);
        return kUnit * ((static_cast<int>(file.Little(3)) ^ 0x800000) - 0x800000);
    };
    Sewing sewing;
    while (file.Left() >= 9)
    {
        const double x = takePlace();
        const double y = takePlace();
        const int order = file.Byte();
        if ((order & 1) != 0)
        {
            sewing.TakeNextThread();
        }
        else if (order == 0 || (order & 4) != 0)
        {
            sewing.MoveTo({x, y}, order != 0);
        }
        else
        {
            break;
        }
    }
    return std::move(sewing).Finish(threads);
}

// Husqvarna Viking and Pfaff, .vp3
Drawing ReadViking(Part data)
{
    Cursor file(data, 6);
    const auto skipText = [&] { file.Skip(file.Big(2)); };
    const auto takePlace = [&] {
        const double x = static_cast<int>(file.Big(4)) / 100.0;
        const double y = static_cast<int>(file.Big(4)) / 100.0;
        return Place{x, y};
    };
    skipText(); // who has made it
    file.Skip(7);
    skipText(); // remarks
    file.Skip(32);
    const Place middle = takePlace();
    file.Skip(27);
    skipText();
    file.Skip(24);
    skipText();
    std::vector<Color> threads;
    Sewing sewing;
    try
    {
        for (size_t left = file.Big(2); left > 0 && file.Left() > 7; --left)
        {
            file.Skip(3);
            const size_t length = file.Big(4);
            const size_t end = file.Place() + std::min(length, file.Left());
            const Place begin = takePlace();
            sewing.TakeThread(threads.size());
            sewing.MoveTo({middle.x + begin.x, middle.y + begin.y}, true);
            // A thread can have several colours. The last one counts.
            Color color{};
            const size_t colors = file.Byte();
            file.Skip(1);
            for (size_t i = 0; i < colors; ++i)
            {
                color = ToColor(file.Big(3));
                file.Skip(3);
            }
            threads.push_back(color);
            file.Skip(2);
            for (int i = 0; i < 3; ++i)
            {
                skipText(); // its number in the shop, what it is called, and who makes it
            }
            file.Skip(18);
            while (file.Place() + 2 <= end)
            {
                const int x = file.SignedByte();
                const int y = file.SignedByte();
                if (x != -128)
                {
                    sewing.Stitch(x, -y);
                }
                else if (y == 1 && file.Place() + 6 <= end)
                {
                    const auto farX = static_cast<int16_t>(file.Big(2));
                    const auto farY = static_cast<int16_t>(file.Big(2));
                    file.Skip(2);
                    sewing.Stitch(farX, -farY);
                }
                else if (y == 3)
                {
                    sewing.Cut();
                }
            }
            file = Cursor(data, end);
        }
    }
    CATCH_LOG(); // What it has read until then can be seen.
    return std::move(sewing).Finish(threads);
}

// Husqvarna Viking Designer, .shv. Every thread has a number of stitches.
Drawing ReadDesigner(Part data)
{
    constexpr size_t kText = 0x56;
    Cursor file(data, kText);
    file.Skip(file.Byte()); // the name
    const size_t width = file.Byte();
    const size_t height = file.Byte();
    file.Skip((height + 1) / 2 * width + 4); // a small picture
    struct Thread
    {
        Color color{};
        size_t stitches = 0;
    };
    std::vector<Thread> parts(file.Byte());
    size_t all = 0; // of the stitches
    file.Skip(18);
    std::vector<Color> threads;
    for (Thread& part : parts)
    {
        file.Skip(threads.empty() ? 0 : 9);
        part.stitches = file.Big(4);
        all += part.stitches;
        THROW_HR_IF(kDamaged, part.stitches > data.size());
        threads.push_back(FromPalette(kDesigner, file.Byte()));
    }
    file.Skip(7);
    THROW_HR_IF(kDamaged, 4 * all < file.Left()); // Every stitch has two bytes, and hardly anything else follows.

    Sewing sewing;
    size_t thread = 0;
    size_t done = 0;
    bool isJump = false;
    while (file.Left() >= 2)
    {
        const int x = file.SignedByte();
        const int y = file.SignedByte();
        if (thread < parts.size() && done >= parts[thread].stitches)
        {
            sewing.TakeThread(++thread);
            done = 0;
        }
        ++done;
        if (x == -128 && y == 1 && file.Left() >= 4)
        {
            const auto farX = static_cast<int16_t>(file.Big(2));
            const auto farY = static_cast<int16_t>(file.Big(2));
            sewing.Jump(farX, -farY);
            isJump = true;
            done += 2;
        }
        else if (x == -128 && y == 2)
        {
            isJump = false;
        }
        else if (x != -128 || y != 3)
        {
            sewing.Move(x, -y, isJump);
        }
    }
    return std::move(sewing).Finish(threads);
}

// --- Packed stitches -----------------------------------------------------------------------------------------------

// What repeats is only there once, and frequent bytes have short codes. This is how the archives of LHA work.
class Unpacker
{
public:
    explicit Unpacker(Part packed) noexcept : m_packed(packed) {}

    Bytes Unpack(size_t size)
    {
        constexpr int kEnd = 510;
        constexpr int kShortest = 3; // that is repeated
        Bytes data;
        data.reserve(size);
        while (data.size() < size && m_place < 8 * m_packed.size())
        {
            if (m_left <= 0)
            {
                TakeCodes();
            }
            --m_left;
            const int sign = TakeSign(m_bytes);
            if (sign < 256)
            {
                data.push_back(static_cast<uint8_t>(sign));
                continue;
            }
            if (sign == kEnd)
            {
                break;
            }
            const int bits = TakeSign(m_distances);
            const size_t distance = bits == 0 ? 1 : (size_t{1} << (bits - 1)) + Take(bits - 1) + 1;
            THROW_HR_IF(kDamaged, distance > data.size());
            for (int i = sign - 256 + kShortest; i > 0; --i)
            {
                data.push_back(data[data.size() - distance]);
            }
        }
        return data;
    }

private:
    static constexpr int kLongest = 16;

    struct Codes
    {
        std::array<uint16_t, kLongest + 1> counts{}; // of codes with this length
        std::vector<uint16_t> signs;                 // The one with the shortest code comes first.
        int only = 0;                                // if there is just one, which does not need a code
    };

    // Behind the end, there are zeros.
    int Take(int count) noexcept
    {
        int number = 0;
        for (; count > 0; --count, ++m_place)
        {
            const size_t byte = m_place / 8;
            const int bit = byte < m_packed.size() ? m_packed[byte] >> (7 - m_place % 8) & 1 : 0;
            number = number << 1 | bit;
        }
        return number;
    }

    int TakeSign(const Codes& codes)
    {
        if (codes.signs.empty())
        {
            return codes.only;
        }
        int code = 0;
        int first = 0;
        int before = 0;
        for (int length = 1; length <= kLongest; ++length)
        {
            code |= Take(1);
            const int count = codes.counts[length];
            if (code - first < count)
            {
                return codes.signs[before + code - first];
            }
            before += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        THROW_HR(kDamaged);
    }

    static Codes ToCodes(const std::vector<int>& lengths)
    {
        Codes codes;
        for (int length = 1; length <= kLongest; ++length)
        {
            for (size_t sign = 0; sign < lengths.size(); ++sign)
            {
                if (lengths[sign] == length)
                {
                    ++codes.counts[length];
                    codes.signs.push_back(static_cast<uint16_t>(sign));
                }
            }
        }
        return codes;
    }

    int TakeLength() noexcept
    {
        int length = Take(3);
        while (length >= 7 && length < kLongest && Take(1) != 0)
        {
            ++length;
        }
        return length;
    }

    // The gap is behind the first three.
    Codes TakeShortCodes(bool hasGap)
    {
        const auto count = static_cast<size_t>(Take(5));
        if (count == 0)
        {
            return {.only = Take(5)};
        }
        std::vector<int> lengths(count);
        for (size_t i = 0; i < count; ++i)
        {
            i += hasGap && i == 3 ? static_cast<size_t>(Take(2)) : 0;
            if (i < count)
            {
                lengths[i] = TakeLength();
            }
        }
        return ToCodes(lengths);
    }

    void TakeCodes()
    {
        m_left = Take(16);
        const Codes codes = TakeShortCodes(true);
        const auto count = static_cast<size_t>(Take(9));
        if (count == 0)
        {
            m_bytes = {.only = Take(9)};
        }
        else
        {
            std::vector<int> lengths(count);
            for (size_t i = 0; i < count;)
            {
                const int sign = TakeSign(codes);
                if (sign <= 2) // Some have no code.
                {
                    i += static_cast<size_t>(sign == 0 ? 1 : sign == 1 ? 3 + Take(4) : 20 + Take(9));
                }
                else
                {
                    lengths[i++] = sign - 2;
                }
            }
            m_bytes = ToCodes(lengths);
        }
        m_distances = TakeShortCodes(false);
    }

    Part m_packed;
    size_t m_place = 0; // in bits
    int m_left = 0;     // until there are new codes
    Codes m_bytes;
    Codes m_distances;
};

// The colours in .vip files are mixed with these, so that no other program could read them.
constexpr uint8_t kSecret[] = {
    0x2e, 0x82, 0xe4, 0x6f, 0x38, 0xa9, 0xdc, 0xc6, 0x7b, 0xb6, 0x28, 0xac, 0xfd, 0xaa, 0x8a, 0x4e, 0x76, 0x2e, 0xf0,
    0xe4, 0x25, 0x1b, 0x8a, 0x68, 0x4e, 0x92, 0xb9, 0xb4, 0x95, 0xf0, 0x3e, 0xef, 0xf7, 0x40, 0x24, 0x18, 0x39, 0x31,
    0xbb, 0xe1, 0x53, 0xa8, 0x1f, 0xb1, 0x3a, 0x07, 0xfb, 0xcb, 0xe6, 0x00, 0x81, 0x50, 0x0e, 0x40, 0xe1, 0x2c, 0x73,
    0x50, 0x0d, 0x91, 0xd6, 0x0a, 0x5d, 0xd6, 0x8b, 0xb8, 0x62, 0xae, 0x47, 0x00, 0x53, 0x5a, 0xb7, 0x80, 0xaa, 0x28,
    0xf7, 0x5d, 0x70, 0x5e, 0x2c, 0x0b, 0x98, 0xe3, 0xa0, 0x98, 0x60, 0x47, 0x89, 0x9b, 0x82, 0xfb, 0x40, 0xc9, 0xb4,
    0x00, 0x0e, 0x68, 0x6a, 0x1e, 0x09, 0x85, 0xc0, 0x53, 0x81, 0xd1, 0x98, 0x89, 0xaf, 0xe8, 0x85, 0x4f, 0xe3, 0x69,
    0x89, 0x03, 0xa1, 0x2e, 0x8f, 0xcf, 0xed, 0x91, 0x9f, 0x58, 0x1e, 0xd6, 0x84, 0x3c, 0x09, 0x27, 0xbd, 0xf4, 0xc3,
    0x90, 0xc0, 0x51, 0x1b, 0x2b, 0x63, 0xbc, 0xb9, 0x3d, 0x40, 0x4d, 0x62, 0x6f, 0xe0, 0x8c, 0xf5, 0x5d, 0x08, 0xfd,
    0x3d, 0x50, 0x36, 0xd7, 0xc9, 0xc9, 0x43, 0xe4, 0x2d, 0xcb, 0x95, 0xb6, 0xf4, 0x0d, 0xea, 0xc2, 0xfd, 0x66, 0x3f,
    0x5e, 0xbd, 0x69, 0x06, 0x2a, 0x03, 0x19, 0x47, 0x2b, 0xdf, 0x38, 0xea, 0x4f, 0x80, 0x49, 0x95, 0xb2, 0xd6, 0xf9,
    0x9a, 0x75, 0xf4, 0xd8, 0x9b, 0x1d, 0xb0, 0xa4, 0x69, 0xdb, 0xa9, 0x21, 0x79, 0x6f, 0xd8, 0xde, 0x33, 0xfe, 0x9f,
    0x04, 0xe5, 0x9a, 0x6b, 0x9b, 0x73, 0x83, 0x62, 0x7c, 0xb9, 0x66, 0x76, 0xf2, 0x5b, 0xc9, 0x5e, 0xfc, 0x74, 0xaa,
    0x6c, 0xf1, 0xcd, 0x93, 0xce, 0xe9, 0x80, 0x53, 0x03, 0x3b, 0x97, 0x4b, 0x39, 0x76, 0xc2, 0xc1, 0x56, 0xcb, 0x70,
    0xfd, 0x3b, 0x3e, 0x52, 0x57, 0x81, 0x5d, 0x56, 0x8d,
};

// Husqvarna Viking, .hus, and Pfaff, .vip. There is a part for what to do, and one for each of the two directions.
Drawing ReadHusqvarna(Part data)
{
    constexpr uint32_t kPfaff = 0x0190fc5d;
    constexpr size_t kMostStitches = 4'000'000;
    Cursor file(data);
    const bool isPfaff = file.Little(4) == kPfaff;
    const size_t count = std::min<size_t>(file.Little(4), kMostStitches);
    const size_t threadCount = file.Little(4);
    file.Skip(8);
    const size_t orders = file.Little(4);
    const size_t right = file.Little(4);
    const size_t up = file.Little(4);
    THROW_HR_IF(kDamaged, orders > right || right > up || up > data.size());
    file.Skip(10);
    std::vector<Color> threads;
    if (isPfaff)
    {
        file.Skip(4);
        const Part mixed = file.Take(std::min({4 * threadCount, sizeof(kSecret), file.Left()}));
        std::array<uint8_t, 4> color{};
        for (size_t i = 0; i < mixed.size(); ++i)
        {
            color[i % 4] = static_cast<uint8_t>(mixed[i] ^ kSecret[i] ^ (i > 0 ? mixed[i - 1] : 0));
            if (i % 4 == 3)
            {
                threads.push_back({color[0], color[1], color[2]});
            }
        }
    }
    else
    {
        for (size_t i = 0; i < threadCount && file.Left() >= 2; ++i)
        {
            threads.push_back(FromPalette(kHusqvarna, file.Little(2)));
        }
    }
    const Bytes kinds = Unpacker(data.subspan(orders, right - orders)).Unpack(count);
    const Bytes x = Unpacker(data.subspan(right, up - right)).Unpack(count);
    const Bytes y = Unpacker(data.subspan(up)).Unpack(count);
    Sewing sewing;
    for (size_t i = 0; i < std::min({kinds.size(), x.size(), y.size()}); ++i)
    {
        const int kind = kinds[i];
        const int order = kind == 0x80 ? Stitch : kind == 0x81 || kind == 0x88 ? Jump : kind == 0x84 ? NextThread : End;
        if (!Obey(order, static_cast<int8_t>(x[i]), static_cast<int8_t>(y[i]), sewing))
        {
            break;
        }
    }
    return std::move(sewing).Finish(threads);
}

// --- All of them ---------------------------------------------------------------------------------------------------

struct Kind
{
    std::string_view beginning;
    const wchar_t* extension; // if the beginning does not say what it is
    Drawing (*read)(Part data);
};

constexpr Kind kKinds[] = {
    {"#PES"sv, nullptr, ReadBrother},
    {"#PEC"sv, nullptr, ReadBrother},
    {"LA:"sv, nullptr, ReadTajima},
    {"%vsm%"sv, nullptr, ReadViking},
    {"\x5b\xaf\xc8\0"sv, nullptr, ReadHusqvarna},
    {"\x5d\xfc\xc8\0"sv, nullptr, ReadHusqvarna},
    {"\x5d\xfc\x90\x01"sv, nullptr, ReadHusqvarna},
    {""sv, L".dst", ReadTajima},
    {""sv, L".dsb", ReadTajima},
    {""sv, L".dsz", ReadTajima},
    {""sv, L".u01", ReadNewBarudan},
    {""sv, L".10o", ReadToyota},
    {""sv, L".ksm", ReadIndustry},
    {""sv, L".hus", ReadHusqvarna},
    {""sv, L".jef", ReadJanome},
    {""sv, L".sew", ReadOldJanome},
    {""sv, L".exp", ReadMelco},
    {""sv, L".xxx", ReadSinger},
    {""sv, L".pcs", ReadPfaff},
    {""sv, L".shv", ReadDesigner},
};

const Kind* FindKind(Part beginning, const wchar_t* name) noexcept
{
    const wchar_t* const extension = name ? PathFindExtensionW(name) : L"";
    const auto kind = std::ranges::find_if(kKinds, [&](const Kind& each) {
        return each.extension ? _wcsicmp(each.extension, extension) == 0 : Cursor(beginning).IsAt(each.beginning);
    });
    return kind != std::end(kKinds) ? kind : nullptr;
}

} // namespace

bool IsEmbroidery(std::span<const uint8_t> beginning, const wchar_t* name) noexcept
{
    return FindKind(beginning, name) != nullptr;
}

std::unique_ptr<PictureReader> OpenEmbroidery(std::span<const uint8_t> file, const wchar_t* name)
{
    const Kind* const kind = FindKind(file, name);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, kind);
    // Others use some of the names as well, often for a text. Stitches are short, so they always have small numbers.
    THROW_HR_IF(kDamaged, kind->extension && LooksLikeText(file));
    return std::make_unique<DrawingReader>(kind->read(file));
}

} // namespace lc
