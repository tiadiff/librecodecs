#include "pch.h"

#include "image/light.h"
#include "image/color_matrix.h"

#include <cmath>

namespace lc
{
namespace
{

// The brightest light we count with. Damaged pixels have more, or infinitely much.
constexpr float kMostLight = 1e6f;

// Darker than this is black, however long one waits.
constexpr float kLeastLight = 1e-6f;

struct Light
{
    float red = 0;
    float green = 0;
    float blue = 0;
    float opacity = 1;

    float Peak() const noexcept { return std::max({red, green, blue}); }
};

float HalfToFloat(uint16_t half) noexcept
{
    const uint32_t sign = (half & 0x8000u) << 16;
    const uint32_t rest = half & 0x7fffu;
    if (rest < 0x0400u) // too small for the usual form
    {
        const float value = static_cast<float>(rest) / (1 << 24);
        return sign ? -value : value;
    }
    const uint32_t exponent = rest < 0x7c00u ? 0x38000000u : 0x70000000u; // the last one stands for infinity
    return std::bit_cast<float>(sign | ((rest << 13) + exponent));
}

// The brightness of a scene from the density of its negative, the way the Cineon system of Kodak has defined it: one
// step of 1024 is a density of 0.002, white is at 685 and black at 95.
float LightFromDensity(float value) noexcept
{
    constexpr float kLog2Of10 = 3.32192809f;
    constexpr float kStep = 0.002f / 0.6f * kLog2Of10;
    constexpr float kWhite = 685;
    constexpr float kBlack = 95;
    static const float black = std::exp2((kBlack - kWhite) * kStep);
    return (std::exp2((value * 1023 - kWhite) * kStep) - black) / (1 - black);
}

// Reads the light of a decoded picture, whatever its format is.
class LightSource
{
public:
    LightSource(const AVFrame& frame, const LightOptions& options) : m_frame(av_frame_clone(&frame)), m_options(options)
    {
        THROW_IF_NULL_ALLOC(m_frame.get());
        const AVPixFmtDescriptor* descriptor = DescriptorOf(*m_frame);
        if ((descriptor->flags & AV_PIX_FMT_FLAG_FLOAT) == 0 || (descriptor->flags & AV_PIX_FMT_FLAG_BE) != 0)
        {
            Convert((descriptor->flags & AV_PIX_FMT_FLAG_ALPHA) != 0 ? AV_PIX_FMT_GBRAPF32 : AV_PIX_FMT_GBRPF32);
            descriptor = DescriptorOf(*m_frame);
        }
        m_hasAlpha = (descriptor->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
        const int colors = descriptor->nb_components - (m_hasAlpha ? 1 : 0);
        for (int i = 0; i < 3; ++i)
        {
            m_channels[i] = ChannelOf(*descriptor, colors == 3 ? i : 0);
        }
        m_channels[3] = ChannelOf(*descriptor, m_hasAlpha ? colors : 0);
    }

    int Width() const noexcept { return m_frame->width; }
    int Height() const noexcept { return m_frame->height; }
    bool HasAlpha() const noexcept { return m_hasAlpha; }
    void IgnoreAlpha() noexcept { m_hasAlpha = false; }

    Light At(int x, int y) const noexcept
    {
        Light light{m_channels[0].At(x, y), m_channels[1].At(x, y), m_channels[2].At(x, y)};
        if (m_options.isNegative)
        {
            light.red = LightFromDensity(light.red);
            light.green = LightFromDensity(light.green);
            light.blue = LightFromDensity(light.blue);
        }
        if (m_hasAlpha)
        {
            light.opacity = Clean(m_channels[3].At(x, y), 1);
            if (m_options.isPremultiplied && light.opacity > 0)
            {
                light.red /= light.opacity;
                light.green /= light.opacity;
                light.blue /= light.opacity;
            }
        }
        if (m_options.matrix)
        {
            const ColorMatrix& matrix = *m_options.matrix;
            light = {
                .red = matrix[0] * light.red + matrix[1] * light.green + matrix[2] * light.blue,
                .green = matrix[3] * light.red + matrix[4] * light.green + matrix[5] * light.blue,
                .blue = matrix[6] * light.red + matrix[7] * light.green + matrix[8] * light.blue,
                .opacity = light.opacity,
            };
        }
        light.red = Clean(light.red, kMostLight);
        light.green = Clean(light.green, kMostLight);
        light.blue = Clean(light.blue, kMostLight);
        return light;
    }

private:
    struct Channel
    {
        const uint8_t* data = nullptr;
        ptrdiff_t stride = 0;
        int step = 0;
        bool isHalf = false;

        float At(int x, int y) const noexcept
        {
            const uint8_t* place = data + stride * y + ptrdiff_t{step} * x;
            if (isHalf)
            {
                uint16_t half = 0;
                memcpy(&half, place, sizeof(half));
                return HalfToFloat(half);
            }
            float value = 0;
            memcpy(&value, place, sizeof(value));
            return value;
        }
    };

    static const AVPixFmtDescriptor* DescriptorOf(const AVFrame& frame)
    {
        const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
        THROW_HR_IF_NULL(E_INVALIDARG, descriptor);
        return descriptor;
    }

    // What is not a number is nothing.
    static float Clean(float value, float most) noexcept { return value > 0 ? std::min(value, most) : 0; }

    Channel ChannelOf(const AVPixFmtDescriptor& descriptor, int index) const noexcept
    {
        const AVComponentDescriptor& component = descriptor.comp[index];
        return {
            .data = m_frame->data[component.plane] + component.offset,
            .stride = m_frame->linesize[component.plane],
            .step = component.step,
            .isHalf = component.depth == 16,
        };
    }

    void Convert(AVPixelFormat format)
    {
        ScalerPtr scaler(sws_alloc_context());
        THROW_IF_NULL_ALLOC(scaler.get());
        scaler->flags = SWS_POINT | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;
        scaler->threads = 0;
        m_frame->color_primaries = AVCOL_PRI_UNSPECIFIED;
        m_frame->color_trc = AVCOL_TRC_UNSPECIFIED;
        FramePtr target = AllocateFrame();
        target->format = format;
        target->width = m_frame->width;
        target->height = m_frame->height;
        target->colorspace = AVCOL_SPC_RGB;
        target->color_range = AVCOL_RANGE_JPEG;
        ThrowIfAvFailed(av_frame_get_buffer(target.get(), 0));
        ThrowIfAvFailed(sws_scale_frame(scaler.get(), target.get(), m_frame.get()));
        m_frame = std::move(target);
    }

    FramePtr m_frame;
    const LightOptions m_options;
    std::array<Channel, 4> m_channels;
    bool m_hasAlpha = false;
};

struct Exposure
{
    float factor = 1;
    float white = 1; // what a screen shows as white
};

// Looks at some pixels, always the same ones, so that a thumbnail looks like the picture.
Exposure Expose(LightSource& source)
{
    constexpr int kSamples = 256; // in either direction
    const int columns = std::min(kSamples, source.Width());
    const int rows = std::min(kSamples, source.Height());
    std::vector<float> peaks;
    double logarithms = 0;
    bool isVisible = false;
    for (int row = 0; row < rows; ++row)
    {
        const int y = static_cast<int>((int64_t{2} * row + 1) * source.Height() / (int64_t{2} * rows));
        for (int column = 0; column < columns; ++column)
        {
            const int x = static_cast<int>((int64_t{2} * column + 1) * source.Width() / (int64_t{2} * columns));
            const Light light = source.At(x, y);
            isVisible = isVisible || light.opacity > 0;
            const float peak = light.Peak();
            if (peak > kLeastLight)
            {
                peaks.push_back(peak);
                logarithms += std::log(peak);
            }
        }
    }
    if (!isVisible)
    {
        source.IgnoreAlpha(); // nobody makes such a picture on purpose
    }
    if (peaks.empty())
    {
        return {};
    }

    // Reflections and lamps are few, and may stay white.
    const auto brightest = peaks.begin() + static_cast<ptrdiff_t>((peaks.size() - 1) * 995 / 1000);
    std::ranges::nth_element(peaks, brightest);
    const float typical = static_cast<float>(std::exp(logarithms / static_cast<double>(peaks.size())));
    constexpr float kTooBright = 1;   // when half of the picture would be white
    constexpr float kTooDark = 0.05f; // when even the brightest parts would be nearly black
    const float factor = typical > kTooBright    ? kTooBright / typical
                         : *brightest < kTooDark ? kTooDark / *brightest
                                                 : 1;
    return {.factor = factor, .white = std::max(1.0f, *brightest * factor)};
}

// Brings everything up to `white` to the range of a screen. Nothing changes below the knee, or when white is 1.
float Compress(float peak, float white) noexcept
{
    constexpr float kKnee = 0.5f;
    if (peak <= kKnee)
    {
        return peak;
    }
    const float slope = (white - kKnee) / (1 - kKnee);
    const float place = std::min(1.0f, (peak - kKnee) / (white - kKnee));
    return kKnee + (1 - kKnee) * place * slope / (1 + (slope - 1) * place);
}

// The colours stay the same, except that very bright ones become whiter, as they do on film and for the eye.
Light Develop(Light light, const Exposure& exposure) noexcept
{
    const float peak = light.Peak() * exposure.factor;
    if (peak <= 0)
    {
        return light;
    }
    constexpr float kFading = 0.15f;
    const float target = Compress(peak, exposure.white);
    const float strength = 1 / (1 + kFading * (peak - target));
    const float factor = exposure.factor * target / peak * strength;
    const float veil = target * (1 - strength);
    light.red = light.red * factor + veil;
    light.green = light.green * factor + veil;
    light.blue = light.blue * factor + veil;
    return light;
}

uint8_t ToScreen(float light, const uint8_t* numbers) noexcept
{
    return numbers[static_cast<size_t>(std::clamp(light, 0.0f, 1.0f) * (kScreenSteps - 1) + 0.5f)];
}

} // namespace

const std::vector<uint8_t>& ScreenNumbers()
{
    static const std::vector<uint8_t> numbers = [] {
        std::vector<uint8_t> values(kScreenSteps);
        for (size_t i = 0; i < kScreenSteps; ++i)
        {
            const float value = static_cast<float>(i) / (kScreenSteps - 1);
            const float encoded = value <= 0.0031308f ? 12.92f * value : 1.055f * std::pow(value, 1 / 2.4f) - 0.055f;
            values[i] = static_cast<uint8_t>(encoded * 255 + 0.5f);
        }
        return values;
    }();
    return numbers;
}

std::optional<ColorMatrix> MatrixFromPrimaries(std::span<const float, 8> chromaticities) noexcept
{
    std::array<double, 8> precise{};
    std::ranges::copy(chromaticities, precise.begin());
    const auto source = ToXyz(precise);
    const auto screen = ToXyz(kScreenColors);
    if (!source || !screen)
    {
        return std::nullopt;
    }
    const Matrix adaptation = AdaptWhite(WhiteOf(precise), WhiteOf(kScreenColors));
    const Matrix matrix = Multiply(*Invert(*screen), Multiply(adaptation, *source));
    if (!std::ranges::all_of(matrix, [](double element) { return std::abs(element) < 100; }))
    {
        return std::nullopt;
    }
    ColorMatrix result;
    std::ranges::transform(matrix, result.begin(), [](double element) { return static_cast<float>(element); });
    return result;
}

Picture RenderLight(const AVFrame& frame, const LightOptions& options)
{
    LightSource source(frame, options);
    const Exposure exposure = Expose(source);
    FramePtr target = AllocateFrame();
    target->format = source.HasAlpha() ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
    target->width = source.Width();
    target->height = source.Height();
    target->colorspace = AVCOL_SPC_RGB;
    target->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(target.get(), 0));
    const uint8_t* numbers = ScreenNumbers().data();
    WorkOnRows(target->height, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            uint8_t* pixel = target->data[0] + ptrdiff_t{target->linesize[0]} * y;
            for (int x = 0; x < target->width; ++x, pixel += 4)
            {
                const Light light = Develop(source.At(x, y), exposure);
                pixel[0] = ToScreen(light.blue, numbers);
                pixel[1] = ToScreen(light.green, numbers);
                pixel[2] = ToScreen(light.red, numbers);
                pixel[3] = static_cast<uint8_t>(light.opacity * 255 + 0.5f);
            }
        }
    });
    return RenderPicture(*target,
                         {.pixelAspect = options.pixelAspect, .maxSize = options.maxSize, .isStillImage = true});
}

} // namespace lc
