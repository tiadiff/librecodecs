#include "pch.h"

#include "transforms/chroma.h"

#include <emmintrin.h>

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

} // namespace

bool ConvertTo420(const AVFrame& frame, AVPixelFormat target, uint8_t* const planes[], const int strides[]) noexcept
{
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
