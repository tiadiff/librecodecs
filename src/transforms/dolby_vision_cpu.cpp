#include "pch.h"

#include "transforms/dolby_vision_cpu.h"

#include <emmintrin.h>

#include <execution>
#include <numeric>

// The steps are those of dolby_vision.hlsl.

namespace lc
{
namespace
{

constexpr int kSteps = 1024; // of a component with 10 bits

// The shares of red, green and blue in the luma of BT.2020.
constexpr float kRed = 0.2627f;
constexpr float kGreen = 0.6780f;
constexpr float kBlue = 0.0593f;

// The same component of four pixels, or all three of them.
using Four = __m128;
struct Pixels
{
    Four x;
    Four y;
    Four z;
};

Four Repeat(float value) noexcept
{
    return _mm_set1_ps(value);
}

// a * b + c
Four MultiplyAdd(Four a, Four b, Four c) noexcept
{
    return _mm_add_ps(_mm_mul_ps(a, b), c);
}

Four Sum(float a, Four x, float b, Four y, float c, Four z) noexcept
{
    return MultiplyAdd(Repeat(a), x, MultiplyAdd(Repeat(b), y, _mm_mul_ps(Repeat(c), z)));
}

Pixels Transform(const std::array<std::array<float, 3>, 3>& matrix, const Pixels& pixels) noexcept
{
    const auto row = [&](size_t i) {
        return Sum(matrix[i][0], pixels.x, matrix[i][1], pixels.y, matrix[i][2], pixels.z);
    };
    return {row(0), row(1), row(2)};
}

// A function of a number from 0 to 1, as a table with straight lines between its entries.
class Table
{
public:
    template <typename Function>
    explicit Table(Function function)
    {
        for (int i = 0; i <= kSteps; ++i)
        {
            m_values[i] = static_cast<float>(function(static_cast<double>(i) / kSteps));
        }
        m_values.back() = m_values[kSteps];
    }

    // For a number of 10 bits.
    float operator[](int step) const noexcept { return m_values[step]; }

    // Numbers outside count as 0 and 1.
    Four operator()(Four numbers) const noexcept
    {
        const Four limited = _mm_min_ps(_mm_max_ps(numbers, _mm_setzero_ps()), Repeat(1));
        const Four position = _mm_mul_ps(limited, Repeat(kSteps));
        const __m128i whole = _mm_cvttps_epi32(position);
        alignas(16) std::array<int32_t, 4> entries;
        _mm_store_si128(reinterpret_cast<__m128i*>(entries.data()), whole);
        const auto entryAndNext = [&](size_t i) {
            return _mm_castsi128_ps(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(&m_values[entries[i]])));
        };
        const Four firstTwo = _mm_unpacklo_ps(entryAndNext(0), entryAndNext(1));
        const Four lastTwo = _mm_unpacklo_ps(entryAndNext(2), entryAndNext(3));
        const Four before = _mm_movelh_ps(firstTwo, lastTwo);
        const Four after = _mm_movehl_ps(lastTwo, firstTwo);
        const Four part = _mm_sub_ps(position, _mm_cvtepi32_ps(whole));
        return MultiplyAdd(part, _mm_sub_ps(after, before), before);
    }

private:
    std::array<float, kSteps + 2> m_values;
};

// The curves of SMPTE ST 2084. That of light is steep at the beginning, which its fourth root evens out.
const Table& Light()
{
    static const Table table(LightOf);
    return table;
}

const Table& Signal()
{
    static const Table table([](double root) { return SignalOf(root * root * root * root); });
    return table;
}

// Rounds four numbers and writes them. There has to be room for all of them.
void Store(uint16_t* target, Four values) noexcept
{
    const __m128i whole = _mm_cvtps_epi32(values);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(target), _mm_packs_epi32(whole, whole));
}

// Calls a function with the number of each row, on all processors.
template <typename Function>
void ForEachRow(int count, Function function)
{
    constexpr int kParts = 64;
    std::array<int, kParts> parts;
    std::iota(parts.begin(), parts.end(), 0);
    std::for_each(std::execution::par, parts.begin(), parts.end(), [&](int part) noexcept {
        for (int row = count * part / kParts; row < count * (part + 1) / kParts; ++row)
        {
            function(row);
        }
    });
}

class Conversion
{
public:
    // The buffer is for the chroma after the first step.
    Conversion(const AVFrame& source, const DolbyVision& instructions, AVFrame& target, std::vector<float>& buffer)
        : m_source(source), m_target(target), m_isP010(source.format == AV_PIX_FMT_P010LE), m_siting(SitingOf(source)),
          m_instructions(instructions), m_light(Light()), m_signal(Signal()), m_newLuma(MakeTable(0)),
          m_newBlue(MakeTable(1)), m_newRed(MakeTable(2)), m_stride(static_cast<size_t>(m_chromaWidth) + 2 * kMargin),
          m_buffer(buffer)
    {
        m_buffer.resize(m_stride * m_chromaHeight * 2);
        // Luma where a sample of chroma is: an average of the two pixels next to it, or of one and its neighbours.
        const std::array<int, 3> columns = m_siting.x > 0 ? std::array{0, 2, 2} : std::array{1, 2, 1};
        const std::array<int, 3> rows = m_siting.y > 0 ? std::array{0, 2, 2} : std::array{1, 2, 1};
        for (size_t row = 0; row < 3; ++row)
        {
            for (size_t column = 0; column < 3; ++column)
            {
                m_weights[row][column] = static_cast<int16_t>(rows[row] * columns[column]);
            }
        }
    }

    void Run()
    {
        ForEachRow(m_chromaHeight, [this](int y) { ConvertChroma(y); });
        ForEachRow(m_height, [this](int y) { ConvertLuma(y); });
    }

private:
    static constexpr int kMargin = 4; // beside the rows in the buffer, for those who need the neighbours

    Table MakeTable(size_t component) const
    {
        const DolbyVision::Curve& curve = m_instructions.curves[component];
        return Table([&](double number) {
            std::array<float, 3> values{};
            values[component] = std::clamp(static_cast<float>(number), curve.lowest, curve.highest);
            return Evaluate(curve, component, values);
        });
    }

    const uint16_t* Row(int plane, int y) const noexcept
    {
        return reinterpret_cast<const uint16_t*>(m_source.data[plane] + ptrdiff_t{m_source.linesize[plane]} * y);
    }
    uint16_t* TargetRow(int plane, int y) const noexcept
    {
        return reinterpret_cast<uint16_t*>(m_target.data[plane] + ptrdiff_t{m_target.linesize[plane]} * y);
    }
    float* BufferRow(int plane, int y) const noexcept
    {
        return m_buffer.data() + m_stride * (static_cast<size_t>(m_chromaHeight) * plane + y) + kMargin;
    }

    int Number(uint16_t word) const noexcept { return (m_isP010 ? word >> 6 : word) & (kSteps - 1); }

    // Luma beside four samples of chroma.
    Four LumaBeside(int x, int y) const noexcept
    {
        __m128i sum = _mm_setzero_si128();
        const bool isInside = x > 0 && 2 * x + 9 <= m_width;
        const __m128i shift = _mm_cvtsi32_si128(m_isP010 ? 6 : 0);
        for (int i = 0; i < 3; ++i)
        {
            const uint16_t* const row = Row(0, std::clamp(2 * y + i - 1, 0, m_height - 1));
            std::array<uint16_t, 10> edge;
            for (int column = 0; !isInside && column < static_cast<int>(edge.size()); ++column)
            {
                edge[column] = row[std::clamp(2 * x - 1 + column, 0, m_width - 1)];
            }
            const uint16_t* const first = isInside ? row + 2 * x - 1 : edge.data();
            const auto add = [&](const uint16_t* words, int16_t even, int16_t odd) {
                const __m128i numbers = _mm_srl_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(words)), shift);
                sum = _mm_add_epi32(sum,
                                    _mm_madd_epi16(numbers, _mm_set_epi16(odd, even, odd, even, odd, even, odd, even)));
            };
            add(first, m_weights[i][0], m_weights[i][1]);
            add(first + 2, m_weights[i][2], 0);
        }
        return _mm_mul_ps(_mm_cvtepi32_ps(sum), Repeat(1.0f / (16 * kSteps)));
    }

    void ConvertChroma(int y) const noexcept
    {
        const auto& [lumaCurve, blueCurve, redCurve] = m_instructions.curves;
        const uint16_t* const blueSource = Row(1, y);
        const uint16_t* const redSource = m_isP010 ? blueSource + 1 : Row(2, y);
        const int step = m_isP010 ? 2 : 1;
        float* const blue = BufferRow(0, y);
        float* const red = BufferRow(1, y);
        for (int x = 0; x < m_chromaWidth; x += 4)
        {
            const Four luma = LumaBeside(x, y);
            alignas(16) std::array<float, 4> lumaValues;
            _mm_store_ps(lumaValues.data(), luma);
            for (int i = 0; i < 4; ++i)
            {
                const int column = step * std::min(x + i, m_chromaWidth - 1);
                const int blueNumber = Number(blueSource[column]);
                const int redNumber = Number(redSource[column]);
                blue[x + i] = m_newBlue[blueNumber];
                red[x + i] = m_newRed[redNumber];
                if (blueCurve.isMixed || redCurve.isMixed)
                {
                    const std::array<float, 3> values{
                        std::clamp(lumaValues[i], lumaCurve.lowest, lumaCurve.highest),
                        std::clamp(static_cast<float>(blueNumber) / kSteps, blueCurve.lowest, blueCurve.highest),
                        std::clamp(static_cast<float>(redNumber) / kSteps, redCurve.lowest, redCurve.highest),
                    };
                    blue[x + i] = blueCurve.isMixed ? Evaluate(blueCurve, 1, values) : blue[x + i];
                    red[x + i] = redCurve.isMixed ? Evaluate(redCurve, 2, values) : red[x + i];
                }
            }
            const Pixels rgb = ToRgb({m_newLuma(luma), _mm_loadu_ps(blue + x), _mm_loadu_ps(red + x)});
            const Four grey = LumaOf(rgb);
            const auto toChroma = [&](Four color, float share) {
                return MultiplyAdd(_mm_sub_ps(color, grey), Repeat(896 / (2 * (1 - share))), Repeat(512));
            };
            Store(TargetRow(1, y) + x, toChroma(rgb.z, kBlue));
            Store(TargetRow(2, y) + x, toChroma(rgb.x, kRed));
        }
        for (float* row : {blue, red})
        {
            row[-1] = row[0];
            std::fill_n(row + m_chromaWidth, kMargin, row[m_chromaWidth - 1]);
        }
    }

    void ConvertLuma(int y) const noexcept
    {
        // Each pixel is nearer to one sample of chroma than to the next, or in the middle between them.
        const Four nearColumn = Repeat(m_siting.x > 0 ? 0.75f : 0.5f);
        const Four farColumn = Repeat(m_siting.x > 0 ? 0.25f : 0.5f);
        const Four nearRow = Repeat(m_siting.y > 0 ? 0.75f : 0.5f);
        const Four farRow = Repeat(m_siting.y > 0 ? 0.25f : 0.5f);
        const int chromaRow = y / 2;
        const int otherRow = y % 2 != 0 ? chromaRow + 1 : m_siting.y > 0 ? chromaRow - 1 : chromaRow;
        const auto chromaOf = [&](int plane) {
            return [&, first = BufferRow(plane, chromaRow) - 1,
                    second = BufferRow(plane, std::clamp(otherRow, 0, m_chromaHeight - 1)) - 1](int x) {
                const Four samples =
                    MultiplyAdd(nearRow, _mm_loadu_ps(first + x / 2), _mm_mul_ps(farRow, _mm_loadu_ps(second + x / 2)));
                const Four next = _mm_shuffle_ps(samples, samples, _MM_SHUFFLE(2, 2, 1, 1));
                const Four other = m_siting.x > 0 ? _mm_shuffle_ps(samples, samples, _MM_SHUFFLE(3, 1, 2, 0))
                                                  : _mm_shuffle_ps(samples, samples, _MM_SHUFFLE(3, 2, 2, 1));
                return MultiplyAdd(nearColumn, next, _mm_mul_ps(farColumn, other));
            };
        };
        const auto blue = chromaOf(0);
        const auto red = chromaOf(1);
        const uint16_t* const source = Row(0, y);
        uint16_t* const target = TargetRow(0, y);
        for (int x = 0; x < m_width; x += 4)
        {
            const auto luma = [&](int i) { return m_newLuma[Number(source[std::min(x + i, m_width - 1)])]; };
            const Pixels rgb = ToRgb({_mm_setr_ps(luma(0), luma(1), luma(2), luma(3)), blue(x), red(x)});
            Store(target + x, MultiplyAdd(LumaOf(rgb), Repeat(876), Repeat(64)));
        }
    }

    Pixels ToRgb(const Pixels& values) const noexcept
    {
        const Pixels centred{
            _mm_sub_ps(values.x, Repeat(m_instructions.offset[0])),
            _mm_sub_ps(values.y, Repeat(m_instructions.offset[1])),
            _mm_sub_ps(values.z, Repeat(m_instructions.offset[2])),
        };
        const Pixels cones = Transform(m_instructions.toCones, centred);
        const Pixels rgb = Transform(m_instructions.toRgb, {m_light(cones.x), m_light(cones.y), m_light(cones.z)});
        const auto toSignal = [&](Four value) {
            return m_signal(_mm_sqrt_ps(_mm_sqrt_ps(_mm_max_ps(value, _mm_setzero_ps()))));
        };
        return {toSignal(rgb.x), toSignal(rgb.y), toSignal(rgb.z)};
    }

    static Four LumaOf(const Pixels& rgb) noexcept { return Sum(kRed, rgb.x, kGreen, rgb.y, kBlue, rgb.z); }

    const AVFrame& m_source;
    AVFrame& m_target;
    const int m_width = m_source.width;
    const int m_height = m_source.height;
    const int m_chromaWidth = (m_width + 1) / 2;
    const int m_chromaHeight = (m_height + 1) / 2;
    const bool m_isP010;
    const ChromaSiting m_siting;

    const DolbyVision& m_instructions;
    const Table& m_light;
    const Table& m_signal;
    // The first step for one component. They are of no use for those that depend on others.
    const Table m_newLuma;
    const Table m_newBlue;
    const Table m_newRed;
    std::array<std::array<int16_t, 3>, 3> m_weights{};

    const size_t m_stride;
    std::vector<float>& m_buffer;
};

} // namespace

void ConvertDolbyVision(const AVFrame& source, const DolbyVision& instructions, AVFrame& target,
                        std::vector<float>& buffer)
{
    Conversion(source, instructions, target, buffer).Run();
}

} // namespace lc
