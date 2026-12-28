#include "pch.h"

#include "transforms/chroma.h"

#include <emmintrin.h>

#include <execution>

namespace lc
{
namespace
{

struct Layout
{
    int depth;     // bits of each value
    int rows;      // rows of colours for two of brightness
    bool isPacked; // one plane, in which the brightness and the colours take turns
};

std::optional<Layout> LayoutOf(AVPixelFormat format) noexcept
{
    switch (format)
    {
    case AV_PIX_FMT_YUV420P:
    case AV_PIX_FMT_YUVJ420P:
        return Layout{8, 1, false};
    case AV_PIX_FMT_YUV420P10LE:
        return Layout{10, 1, false};
    case AV_PIX_FMT_YUV420P12LE:
        return Layout{12, 1, false};
    case AV_PIX_FMT_YUV422P:
    case AV_PIX_FMT_YUVJ422P:
        return Layout{8, 2, false};
    case AV_PIX_FMT_YUV422P10LE:
        return Layout{10, 2, false};
    case AV_PIX_FMT_YUV422P12LE:
        return Layout{12, 2, false};
    case AV_PIX_FMT_YUYV422:
        return Layout{8, 2, true};
    case AV_PIX_FMT_Y210LE:
        return Layout{10, 2, true};
    case AV_PIX_FMT_Y212LE:
        return Layout{12, 2, true};
    default:
        return std::nullopt;
    }
}

__m128i Load(const void* data) noexcept
{
    return _mm_loadu_si128(static_cast<const __m128i*>(data));
}

void Store(void* data, __m128i value) noexcept
{
    _mm_storeu_si128(static_cast<__m128i*>(data), value);
}

template <typename T>
const T* RowOf(const AVFrame& frame, int plane, int y) noexcept
{
    return reinterpret_cast<const T*>(frame.data[plane] + ptrdiff_t{frame.linesize[plane]} * y);
}

template <typename T>
T Mean(T first, T second) noexcept
{
    return static_cast<T>((first + second + 1) / 2);
}

// Interleaves two planes of chroma. In 4:2:2 each row of the target stands for two of the source, otherwise both are
// the same. FFmpeg would do this too, but not with the strides of a graphics card.
void InterleaveRow8(const AVFrame& frame, int first, int second, uint8_t* target, int width) noexcept
{
    const uint8_t* const u[] = {RowOf<uint8_t>(frame, 1, first), RowOf<uint8_t>(frame, 1, second)};
    const uint8_t* const v[] = {RowOf<uint8_t>(frame, 2, first), RowOf<uint8_t>(frame, 2, second)};
    int x = 0;
    for (; x + 16 <= width; x += 16)
    {
        const __m128i blue = _mm_avg_epu8(Load(u[0] + x), Load(u[1] + x));
        const __m128i red = _mm_avg_epu8(Load(v[0] + x), Load(v[1] + x));
        Store(target + 2 * x, _mm_unpacklo_epi8(blue, red));
        Store(target + 2 * x + 16, _mm_unpackhi_epi8(blue, red));
    }
    for (; x < width; ++x)
    {
        target[2 * x] = Mean(u[0][x], u[1][x]);
        target[2 * x + 1] = Mean(v[0][x], v[1][x]);
    }
}

void InterleaveRow16(const AVFrame& frame, int first, int second, uint16_t* target, int width, int shift) noexcept
{
    const uint16_t* const u[] = {RowOf<uint16_t>(frame, 1, first), RowOf<uint16_t>(frame, 1, second)};
    const uint16_t* const v[] = {RowOf<uint16_t>(frame, 2, first), RowOf<uint16_t>(frame, 2, second)};
    const __m128i count = _mm_cvtsi32_si128(shift);
    int x = 0;
    for (; x + 8 <= width; x += 8)
    {
        const __m128i blue = _mm_sll_epi16(_mm_avg_epu16(Load(u[0] + x), Load(u[1] + x)), count);
        const __m128i red = _mm_sll_epi16(_mm_avg_epu16(Load(v[0] + x), Load(v[1] + x)), count);
        Store(target + 2 * x, _mm_unpacklo_epi16(blue, red));
        Store(target + 2 * x + 8, _mm_unpackhi_epi16(blue, red));
    }
    for (; x < width; ++x)
    {
        target[2 * x] = static_cast<uint16_t>(Mean(u[0][x], u[1][x]) << shift);
        target[2 * x + 1] = static_cast<uint16_t>(Mean(v[0][x], v[1][x]) << shift);
    }
}

// P010 keeps its 10 bits at the top of each word, FFmpeg's planar formats keep them at the bottom.
void ShiftRow16(const uint16_t* source, uint16_t* target, int width, int shift) noexcept
{
    const __m128i count = _mm_cvtsi32_si128(shift);
    int x = 0;
    for (; x + 8 <= width; x += 8)
    {
        Store(target + x, _mm_sll_epi16(Load(source + x), count));
    }
    for (; x < width; ++x)
    {
        target[x] = static_cast<uint16_t>(source[x] << shift);
    }
}

// Takes two rows apart in which the brightness and the colours take turns: Y U Y V.
void SplitRows8(const uint8_t* first, const uint8_t* second, uint8_t* const brightness[2], uint8_t* colors,
                int width) noexcept
{
    const __m128i low = _mm_set1_epi16(0x00ff);
    int x = 0;
    for (; x + 16 <= width; x += 16)
    {
        const __m128i a[] = {Load(first + 2 * x), Load(first + 2 * x + 16)};
        const __m128i b[] = {Load(second + 2 * x), Load(second + 2 * x + 16)};
        Store(brightness[0] + x, _mm_packus_epi16(_mm_and_si128(a[0], low), _mm_and_si128(a[1], low)));
        Store(brightness[1] + x, _mm_packus_epi16(_mm_and_si128(b[0], low), _mm_and_si128(b[1], low)));
        Store(colors + x, _mm_avg_epu8(_mm_packus_epi16(_mm_srli_epi16(a[0], 8), _mm_srli_epi16(a[1], 8)),
                                       _mm_packus_epi16(_mm_srli_epi16(b[0], 8), _mm_srli_epi16(b[1], 8))));
    }
    for (; x < width; ++x)
    {
        brightness[0][x] = first[2 * x];
        brightness[1][x] = second[2 * x];
        colors[x] = Mean(first[2 * x + 1], second[2 * x + 1]);
    }
}

// The same with words that have their bits at the top, as in P010.
void SplitRows16(const uint16_t* first, const uint16_t* second, uint16_t* const brightness[2], uint16_t* colors,
                 int width, int depth) noexcept
{
    // Packing takes the numbers for signed ones, which does not matter as long as they are extended like that.
    const auto even = [](__m128i a, __m128i b) {
        return _mm_packs_epi32(_mm_srai_epi32(_mm_slli_epi32(a, 16), 16), _mm_srai_epi32(_mm_slli_epi32(b, 16), 16));
    };
    const auto odd = [](__m128i a, __m128i b) { return _mm_packs_epi32(_mm_srai_epi32(a, 16), _mm_srai_epi32(b, 16)); };
    const int unit = 1 << (16 - depth); // the mean of two numbers may lie between two of them
    const __m128i half = _mm_set1_epi16(static_cast<short>(unit / 2));
    const __m128i mask = _mm_set1_epi16(static_cast<short>(-unit));
    int x = 0;
    for (; x + 8 <= width; x += 8)
    {
        const __m128i a[] = {Load(first + 2 * x), Load(first + 2 * x + 8)};
        const __m128i b[] = {Load(second + 2 * x), Load(second + 2 * x + 8)};
        Store(brightness[0] + x, even(a[0], a[1]));
        Store(brightness[1] + x, even(b[0], b[1]));
        const __m128i mean = _mm_avg_epu16(odd(a[0], a[1]), odd(b[0], b[1]));
        Store(colors + x, _mm_and_si128(_mm_adds_epu16(mean, half), mask));
    }
    for (; x < width; ++x)
    {
        brightness[0][x] = first[2 * x];
        brightness[1][x] = second[2 * x];
        const int mean = (first[2 * x + 1] + second[2 * x + 1] + unit) / 2;
        colors[x] = static_cast<uint16_t>(mean & -unit);
    }
}

// The high-bit-depth route to NV12 is different from that to P010. Keep swscale's bicubic chroma and ordered
// dithering rather than averaging two rows and truncating: that would move an edge or introduce banding.
// The 8 by 8 Bayer pattern uses the same phase as the scaler, with V three samples to the right of U.
constexpr int Threshold(int x, int y) noexcept
{
    int value = 0;
    for (int bit = 0; bit < 3; ++bit)
    {
        const int column = (x >> bit) & 1;
        const int row = (y >> bit) & 1;
        value = 4 * value + 2 * (column ^ row) + column;
    }
    return value ^ 18;
}

// Ask for at most four workers, and only on large pictures. Running the jobs in order gives the same picture.
constexpr int kJobs = 4;

template <typename Convert>
void ConvertInParts(const AVFrame& frame, int count, const Convert& convert) noexcept
{
    constexpr std::array<int, kJobs> jobs{0, 1, 2, 3};
    if (count > 1 && int64_t{frame.width} * frame.height >= 1920 * 1080)
    {
        try
        {
            std::for_each(std::execution::par, jobs.begin(), jobs.begin() + count, convert);
            return;
        }
        catch (const std::bad_alloc&)
        {
            // No room for the scheduler. The same jobs can also be done on this thread.
        }
    }
    std::for_each(jobs.begin(), jobs.begin() + count, convert);
}

// Each threshold is the numerator of a fraction with denominator 64.
// A 6-bit threshold contributes its upper two bits at depth 10 and its upper four bits at depth 12.
// Each SIMD group starts on an 8-sample boundary; the V samples use a phase three columns ahead.
template <int Depth, int Phase>
constexpr auto kReductionBias = [] {
    static_assert(Depth == 10 || Depth == 12);
    std::array<std::array<uint16_t, 8>, 8> bias{};
    for (int y = 0; y < 8; ++y)
    {
        for (int x = 0; x < 8; ++x)
        {
            bias[y][x] = static_cast<uint16_t>(Threshold(x + Phase, y) >> (14 - Depth));
        }
    }
    return bias;
}();

template <int Depth, int Phase = 0>
__m128i ReductionBias(int y) noexcept
{
    return Load(kReductionBias<Depth, Phase>[y & 7].data());
}

template <int Depth>
__m128i Reduce(__m128i values, __m128i bias) noexcept
{
    return _mm_srli_epi16(_mm_add_epi16(values, bias), Depth - 8);
}

template <int Depth>
uint8_t Reduce(uint16_t value, int x, int y) noexcept
{
    const int bias = Threshold(x, y) >> (14 - Depth);
    return static_cast<uint8_t>(std::min(255, (value + bias) >> (Depth - 8)));
}

// 4:2:0 has the right number of colour samples already. Reduce and interleave in one pass; the dither is
// indexed by the row in each plane, not the row on the screen. V is three samples ahead of U.
template <int Depth>
void Convert420ToNv12(const AVFrame& frame, uint8_t* const planes[], const int strides[]) noexcept
{
    const int pairs = frame.height / 2;
    const int count = std::min(kJobs, pairs);
    ConvertInParts(frame, count, [&](int job) noexcept {
        const int first = static_cast<int>(int64_t{pairs} * job / count);
        const int end = static_cast<int>(int64_t{pairs} * (job + 1) / count);
        for (int row = first; row < end; ++row)
        {
            for (int y = 2 * row; y < 2 * row + 2; ++y)
            {
                const auto* source = RowOf<uint16_t>(frame, 0, y);
                auto* luma = planes[0] + ptrdiff_t{strides[0]} * y;
                const __m128i bias = ReductionBias<Depth>(y);
                int x = 0;
                for (; x + 16 <= frame.width; x += 16)
                {
                    const __m128i lo = Reduce<Depth>(Load(source + x), bias);
                    const __m128i hi = Reduce<Depth>(Load(source + x + 8), bias);
                    Store(luma + x, _mm_packus_epi16(lo, hi));
                }
                for (; x < frame.width; ++x)
                {
                    luma[x] = Reduce<Depth>(source[x], x, y);
                }
            }
            const auto* u = RowOf<uint16_t>(frame, 1, row);
            const auto* v = RowOf<uint16_t>(frame, 2, row);
            auto* colors = planes[1] + ptrdiff_t{strides[1]} * row;
            const __m128i blueBias = ReductionBias<Depth>(row);
            const __m128i redBias = ReductionBias<Depth, 3>(row);
            int x = 0;
            for (; x + 8 <= frame.width / 2; x += 8)
            {
                const __m128i blue = Reduce<Depth>(Load(u + x), blueBias);
                const __m128i red = Reduce<Depth>(Load(v + x), redBias);
                Store(colors + 2 * x, _mm_packus_epi16(_mm_unpacklo_epi16(blue, red), _mm_unpackhi_epi16(blue, red)));
            }
            for (; x < frame.width / 2; ++x)
            {
                colors[2 * x] = Reduce<Depth>(u[x], x, row);
                colors[2 * x + 1] = Reduce<Depth>(v[x], x + 3, row);
            }
        }
    });
}

// The filter coefficients sum to 2^11. Accumulation and ordered dither share this precision.
template <int Depth>
constexpr int kFilterShift = 11 + (Depth - 8);

template <int Depth>
constexpr auto kChromaBias = [] {
    std::array<std::array<int, 16>, 8> table{};
    for (int y = 0; y < 8; ++y)
    {
        for (int i = 0; i < 16; ++i)
        {
            table[y][i] = Threshold(i / 2 + 3 * (i % 2), y) << (kFilterShift<Depth> - 6);
        }
    }
    return table;
}();

// Read a row just once, also for the mapped texture of a second graphics card. Keep full precision for
// the vertical filter. Y210 and Y212 store 4:2:2 samples in the high bits of Y U Y V words.
template <int Depth, bool Packed>
void Read422Row(const AVFrame& frame, int y, int left, int count, uint8_t* luma, uint16_t* colors) noexcept
{
    constexpr int shift = 16 - Depth;
    const auto* source = RowOf<uint16_t>(frame, 0, y) + (Packed ? 2 : 1) * left;
    const auto* u = Packed ? nullptr : RowOf<uint16_t>(frame, 1, y) + left / 2;
    const auto* v = Packed ? nullptr : RowOf<uint16_t>(frame, 2, y) + left / 2;
    const __m128i bias = ReductionBias<Depth>(y);
    int x = 0;
    for (; x + 16 <= count; x += 16)
    {
        __m128i lo;
        __m128i hi;
        if constexpr (Packed)
        {
            const auto split = [&](int start) {
                const __m128i a = Load(source + 2 * start);
                const __m128i b = Load(source + 2 * start + 8);
                Store(colors + start, _mm_packs_epi32(_mm_srli_epi32(a, 16 + shift), _mm_srli_epi32(b, 16 + shift)));
                return _mm_packs_epi32(_mm_srli_epi32(_mm_slli_epi32(a, 16), 16 + shift),
                                       _mm_srli_epi32(_mm_slli_epi32(b, 16), 16 + shift));
            };
            lo = split(x);
            hi = split(x + 8);
        }
        else
        {
            lo = Load(source + x);
            hi = Load(source + x + 8);
            const __m128i blue = Load(u + x / 2);
            const __m128i red = Load(v + x / 2);
            Store(colors + x, _mm_unpacklo_epi16(blue, red));
            Store(colors + x + 8, _mm_unpackhi_epi16(blue, red));
        }
        Store(luma + x, _mm_packus_epi16(Reduce<Depth>(lo, bias), Reduce<Depth>(hi, bias)));
    }
    for (; x < count; ++x)
    {
        const uint16_t value = Packed ? static_cast<uint16_t>(source[2 * x] >> shift) : source[x];
        luma[x] = Reduce<Depth>(value, x, y);
        colors[x] = Packed ? source[2 * x + 1] >> shift : (x % 2 ? v : u)[x / 2];
    }
}

// The symmetric taps at the half-row position for bicubic (B=0, C=0.6), scaled to sum to 2048.
// Drop 11 coefficient bits and the excess sample bits only after summing all taps, even at the edges.
template <int Depth>
void FilterChroma(const uint16_t* const rows[8], uint8_t* target, int count, int y) noexcept
{
    const auto& bias = kChromaBias<Depth>[y & 7];
    constexpr int a = -29, b = -86, c = 246, d = 893;
    static_assert(2 * (a + b + c + d) == 2048);
    // The sums of opposite taps fit into signed words, and the final products into signed dwords.
    static_assert(Depth == 10 || Depth == 12);
    static_assert(2 * ((1 << Depth) - 1) <= INT16_MAX);
    static_assert(2 * ((1 << Depth) - 1) * (-a - b + c + d) + (1 << kFilterShift<Depth>) <= INT32_MAX);
    const __m128i outer = _mm_setr_epi16(a, b, a, b, a, b, a, b);
    const __m128i inner = _mm_setr_epi16(c, d, c, d, c, d, c, d);
    const auto eight = [&](int x) {
        const auto sum = [&](int i) { return _mm_add_epi16(Load(rows[i] + x), Load(rows[7 - i] + x)); };
        const __m128i farRows = sum(0);
        const __m128i next = sum(1);
        const __m128i nearRows = sum(2);
        const __m128i center = sum(3);
        const auto finish = [](__m128i low, __m128i high, __m128i offset) {
            return _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(low, high), offset), kFilterShift<Depth>);
        };
        const __m128i lo =
            finish(_mm_madd_epi16(_mm_unpacklo_epi16(farRows, next), outer),
                   _mm_madd_epi16(_mm_unpacklo_epi16(nearRows, center), inner), Load(bias.data() + (x & 15)));
        const __m128i hi =
            finish(_mm_madd_epi16(_mm_unpackhi_epi16(farRows, next), outer),
                   _mm_madd_epi16(_mm_unpackhi_epi16(nearRows, center), inner), Load(bias.data() + (x & 15) + 4));
        return _mm_packs_epi32(lo, hi);
    };
    int x = 0;
    for (; x + 16 <= count; x += 16)
    {
        Store(target + x, _mm_packus_epi16(eight(x), eight(x + 8)));
    }
    for (; x < count; ++x)
    {
        const auto sum = [&](int i) { return rows[i][x] + rows[7 - i][x]; };
        const int value = a * sum(0) + b * sum(1) + c * sum(2) + d * sum(3) + bias[x & 15];
        target[x] = static_cast<uint8_t>(std::clamp(value >> kFilterShift<Depth>, 0, 255));
    }
}

template <int Depth, bool Packed>
void Convert422ToNv12(const AVFrame& frame, uint8_t* const planes[], const int strides[]) noexcept
{
    // Every strip starts on a full dither period. Each job writes a different range of columns.
    // Keep only eight rows per job, including for pictures wider than all the strips together.
    constexpr int kStrip = 1024;
    static_assert(kStrip % 16 == 0);
    const auto convert = [&](int job) noexcept {
        alignas(16) uint16_t colors[8][kStrip];
        for (int left = job * kStrip; left < frame.width; left += kJobs * kStrip)
        {
            const int count = std::min(kStrip, frame.width - left);
            int next = 0;
            for (int y = 0; y < frame.height; y += 2)
            {
                while (next < frame.height && next <= y + 4)
                {
                    auto* luma = planes[0] + ptrdiff_t{strides[0]} * next + left;
                    Read422Row<Depth, Packed>(frame, next, left, count, luma, colors[next & 7]);
                    ++next;
                }
                const uint16_t* rows[8];
                for (int i = 0; i < 8; ++i)
                {
                    rows[i] = colors[std::clamp(y + i - 3, 0, frame.height - 1) & 7];
                }
                FilterChroma<Depth>(rows, planes[1] + ptrdiff_t{strides[1]} * (y / 2) + left, count, y / 2);
            }
        }
    };
    ConvertInParts(frame, std::min(kJobs, 1 + (frame.width - 1) / kStrip), convert);
}

} // namespace

bool ConvertTo420(const AVFrame& frame, AVPixelFormat target, uint8_t* const planes[], const int strides[]) noexcept
{
    if (target == AV_PIX_FMT_NV12 && (frame.flags & AV_FRAME_FLAG_INTERLACED) == 0)
    {
        if (frame.format == AV_PIX_FMT_YUV420P10LE)
        {
            Convert420ToNv12<10>(frame, planes, strides);
            return true;
        }
        if (frame.format == AV_PIX_FMT_YUV420P12LE)
        {
            Convert420ToNv12<12>(frame, planes, strides);
            return true;
        }
        // Short pictures and unusual chroma locations need another filter. Leave those to the scaler.
        if (frame.height >= 12 &&
            (frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED || frame.chroma_location == AVCHROMA_LOC_LEFT ||
             frame.chroma_location == AVCHROMA_LOC_CENTER))
        {
            switch (frame.format)
            {
            case AV_PIX_FMT_Y210LE:
                Convert422ToNv12<10, true>(frame, planes, strides);
                return true;
            case AV_PIX_FMT_Y212LE:
                Convert422ToNv12<12, true>(frame, planes, strides);
                return true;
            case AV_PIX_FMT_YUV422P10LE:
                Convert422ToNv12<10, false>(frame, planes, strides);
                return true;
            case AV_PIX_FMT_YUV422P12LE:
                Convert422ToNv12<12, false>(frame, planes, strides);
                return true;
            }
        }
    }
    const std::optional<Layout> layout = LayoutOf(static_cast<AVPixelFormat>(frame.format));
    const bool isWide = target == AV_PIX_FMT_P010LE;
    if (!layout || (!isWide && target != AV_PIX_FMT_NV12) || isWide != (layout->depth > 8))
    {
        return false;
    }
    const bool isInterlaced = (frame.flags & AV_FRAME_FLAG_INTERLACED) != 0;
    if (layout->rows == 2 && (isInterlaced || frame.chroma_location == AVCHROMA_LOC_TOPLEFT))
    {
        // The rows next to each other belong to different fields, or the mean of two would be in the wrong place.
        return false;
    }
    const auto targetRow = [&](int plane, int y) { return planes[plane] + ptrdiff_t{strides[plane]} * y; };
    const auto targetRow16 = [&](int plane, int y) { return reinterpret_cast<uint16_t*>(targetRow(plane, y)); };

    if (layout->isPacked)
    {
        for (int y = 0; y < frame.height; y += 2)
        {
            if (isWide)
            {
                uint16_t* const brightness[] = {targetRow16(0, y), targetRow16(0, y + 1)};
                SplitRows16(RowOf<uint16_t>(frame, 0, y), RowOf<uint16_t>(frame, 0, y + 1), brightness,
                            targetRow16(1, y / 2), frame.width, layout->depth);
            }
            else
            {
                uint8_t* const brightness[] = {targetRow(0, y), targetRow(0, y + 1)};
                SplitRows8(RowOf<uint8_t>(frame, 0, y), RowOf<uint8_t>(frame, 0, y + 1), brightness,
                           targetRow(1, y / 2), frame.width);
            }
        }
        return true;
    }

    const int shift = 16 - layout->depth;
    if (isWide)
    {
        for (int y = 0; y < frame.height; ++y)
        {
            ShiftRow16(RowOf<uint16_t>(frame, 0, y), targetRow16(0, y), frame.width, shift);
        }
    }
    else
    {
        av_image_copy_plane(planes[0], strides[0], frame.data[0], frame.linesize[0], frame.width, frame.height);
    }
    for (int y = 0; y < frame.height / 2; ++y)
    {
        const int first = layout->rows * y;
        const int second = first + layout->rows - 1;
        if (isWide)
        {
            InterleaveRow16(frame, first, second, targetRow16(1, y), frame.width / 2, shift);
        }
        else
        {
            InterleaveRow8(frame, first, second, targetRow(1, y), frame.width / 2);
        }
    }
    return true;
}

} // namespace lc
