#include "pch.h"

#include "image/picture.h"

#include <atomic>
#include <thread>

namespace lc
{
namespace
{

bool IsHdr(const AVFrame& frame) noexcept
{
    return frame.color_trc == AVCOL_TRC_SMPTE2084 || frame.color_trc == AVCOL_TRC_ARIB_STD_B67;
}

bool IsWideGamut(const AVFrame& frame) noexcept
{
    return frame.color_primaries == AVCOL_PRI_BT2020 || frame.color_primaries == AVCOL_PRI_SMPTE431 ||
           frame.color_primaries == AVCOL_PRI_SMPTE432;
}

// Changes the size and the representation of the pixels. The colours stay as they are, except that high
// dynamic range and wide gamut are mapped to what an ordinary screen shows if `forScreen` is set.
FramePtr Scale(const AVFrame& frame, AVPixelFormat format, int width, int height, bool forScreen)
{
    ScalerPtr scaler(sws_alloc_context());
    THROW_IF_NULL_ALLOC(scaler.get());
    scaler->flags = SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;
    scaler->threads = ThreadsFor(std::max(int64_t{frame.width} * frame.height, int64_t{width} * height));

    FramePtr source(av_frame_clone(&frame));
    THROW_IF_NULL_ALLOC(source.get());
    source->flags &= ~AV_FRAME_FLAG_INTERLACED; // a still picture shows both fields at once
    FramePtr target = AllocateFrame();
    target->format = format;
    target->width = width;
    target->height = height;
    target->colorspace = format == AV_PIX_FMT_GRAY8 ? source->colorspace : AVCOL_SPC_RGB;
    target->color_range = AVCOL_RANGE_JPEG;
    const bool isKnown = sws_test_primaries(frame.color_primaries, 0) && sws_test_transfer(frame.color_trc, 0);
    if (forScreen && isKnown && (IsHdr(frame) || IsWideGamut(frame)))
    {
        target->color_primaries = AVCOL_PRI_BT709;
        target->color_trc = AVCOL_TRC_IEC61966_2_1;
    }
    else
    {
        // Without a word about these, nothing is mapped.
        source->color_primaries = AVCOL_PRI_UNSPECIFIED;
        source->color_trc = AVCOL_TRC_UNSPECIFIED;
    }
    ThrowIfAvFailed(av_frame_get_buffer(target.get(), 0));
    ThrowIfAvFailed(sws_scale_frame(scaler.get(), target.get(), source.get()));
    return target;
}

// The defaults when a file says nothing: MIAF for still images, common practice for video.
void CompleteColor(AVFrame& frame, bool isStillImage)
{
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
    if (descriptor && (descriptor->flags & AV_PIX_FMT_FLAG_RGB))
    {
        return;
    }
    if (frame.colorspace == AVCOL_SPC_BT2020_CL)
    {
        frame.colorspace = AVCOL_SPC_BT2020_NCL; // nobody sees the difference
    }
    if (frame.colorspace == AVCOL_SPC_UNSPECIFIED || !sws_test_colorspace(frame.colorspace, 0))
    {
        const bool isHd = frame.width >= 1280 || frame.height > 576;
        frame.colorspace = !isStillImage && isHd ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    }
    if (frame.color_range == AVCOL_RANGE_UNSPECIFIED)
    {
        frame.color_range = isStillImage ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    }
}

int Sign(int32_t value) noexcept
{
    return value > 0 ? 1 : value < 0 ? -1 : 0;
}

// Where the first stored pixel goes, and how far apart its neighbours end up.
struct Placement
{
    ptrdiff_t first = 0;
    ptrdiff_t stepX = 1;
    ptrdiff_t stepY = 0;
};

// The size is the one after turning.
Placement PlacePixels(const Orientation& turn, int width, int height) noexcept
{
    const ptrdiff_t firstX = turn.xx < 0 || turn.xy < 0 ? width - 1 : 0;
    const ptrdiff_t firstY = turn.yy < 0 || turn.yx < 0 ? height - 1 : 0;
    return {
        .first = firstY * width + firstX,
        .stepX = turn.xx + ptrdiff_t{turn.yx} * width,
        .stepY = turn.xy + ptrdiff_t{turn.yy} * width,
    };
}

// The colours of a pixel before they were multiplied by its opacity.
uint32_t Divide(uint32_t pixel, uint32_t opacity) noexcept
{
    if (opacity == 0 || opacity == 255)
    {
        return pixel;
    }
    uint32_t result = 0;
    for (int shift = 0; shift < 24; shift += 8)
    {
        const uint32_t value = pixel >> shift & 0xff;
        result |= std::min(255u, (value * 255 + opacity / 2) / opacity) << shift;
    }
    return result;
}

} // namespace

Orientation Orientation::FromDisplayMatrix(std::span<const int32_t> matrix) noexcept
{
    if (matrix.size() < 9)
    {
        return {};
    }
    const int64_t straight = std::abs(int64_t{matrix[0]}) + std::abs(int64_t{matrix[4]});
    const int64_t turned = std::abs(int64_t{matrix[1]}) + std::abs(int64_t{matrix[3]});
    Orientation result;
    if (straight >= turned)
    {
        result = {Sign(matrix[0]), 0, 0, Sign(matrix[4])};
        return result.xx != 0 && result.yy != 0 ? result : Orientation{};
    }
    result = {0, Sign(matrix[3]), Sign(matrix[1]), 0};
    return result.xy != 0 && result.yx != 0 ? result : Orientation{};
}

Orientation Orientation::FromVideoRotation(uint32_t degrees) noexcept
{
    // The stored picture is turned counterclockwise by this angle, so it has to be turned back clockwise.
    switch (degrees)
    {
    case 90:
        return {0, -1, 1, 0};
    case 180:
        return {-1, 0, 0, -1};
    case 270:
        return {0, 1, -1, 0};
    default:
        return {};
    }
}

Orientation Orientation::Then(const Orientation& next) const noexcept
{
    return {
        .xx = next.xx * xx + next.xy * yx,
        .xy = next.xx * xy + next.xy * yy,
        .yx = next.yx * xx + next.yy * yx,
        .yy = next.yx * xy + next.yy * yy,
    };
}

void UseCommonFormat(AVFrame& frame) noexcept
{
    constexpr std::pair<AVPixelFormat, AVPixelFormat> kFormats[] = {
        {AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV420P}, {AV_PIX_FMT_YUVJ422P, AV_PIX_FMT_YUV422P},
        {AV_PIX_FMT_YUVJ444P, AV_PIX_FMT_YUV444P}, {AV_PIX_FMT_YUVJ440P, AV_PIX_FMT_YUV440P},
        {AV_PIX_FMT_YUVJ411P, AV_PIX_FMT_YUV411P},
    };
    const auto found = std::ranges::find(kFormats, frame.format, &std::pair<AVPixelFormat, AVPixelFormat>::first);
    if (found != std::end(kFormats))
    {
        frame.format = found->second;
        frame.color_range = AVCOL_RANGE_JPEG;
    }
}

Picture RenderPicture(const AVFrame& frame, const RenderOptions& options)
{
    FramePtr source(av_frame_clone(&frame));
    THROW_IF_NULL_ALLOC(source.get());
    UseCommonFormat(*source);
    CompleteColor(*source, options.isStillImage);
    if (FramePtr grey = WithGreyChroma(*source))
    {
        source = std::move(grey);
    }

    // The size before turning.
    double width = options.width > 0 ? options.width : source->width;
    double height = options.height > 0 ? options.height : source->height;
    if (options.pixelAspect.num > 0 && options.pixelAspect.den > 0)
    {
        const double aspect = av_q2d(options.pixelAspect);
        (aspect > 1 ? width : height) *= aspect > 1 ? aspect : 1 / aspect;
    }
    if (options.maxSize > 0 && std::max(width, height) > options.maxSize)
    {
        const double factor = options.maxSize / std::max(width, height);
        width *= factor;
        height *= factor;
    }
    const int storedWidth = std::max(1, static_cast<int>(width + 0.5));
    const int storedHeight = std::max(1, static_cast<int>(height + 0.5));

    const FramePtr color = Scale(*source, AV_PIX_FMT_BGRA, storedWidth, storedHeight, !options.hasProfile);
    FramePtr alpha;
    if (options.alpha)
    {
        FramePtr opacity(av_frame_clone(options.alpha));
        THROW_IF_NULL_ALLOC(opacity.get());
        CompleteColor(*opacity, true);
        if (FramePtr grey = WithGreyChroma(*opacity))
        {
            opacity = std::move(grey);
        }
        alpha = Scale(*opacity, AV_PIX_FMT_GRAY8, storedWidth, storedHeight, false);
    }

    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(source->format));
    const bool ownAlpha = descriptor && (descriptor->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
    const Orientation& turn = options.orientation;
    Picture picture{
        .width = turn.SwapsSides() ? storedHeight : storedWidth,
        .height = turn.SwapsSides() ? storedWidth : storedHeight,
        .hasAlpha = ownAlpha || alpha,
    };
    picture.pixels.resize(size_t{4} * picture.width * picture.height);

    const Placement place = PlacePixels(turn, picture.width, picture.height);
    auto* const target = reinterpret_cast<uint32_t*>(picture.pixels.data()) + place.first;
    constexpr int kFewestPixels = 1 << 18; // They are only copied.
    const auto copyRows = [&](int begin, int end) noexcept {
        for (int y = begin; y < end; ++y)
        {
            const auto* row = reinterpret_cast<const uint32_t*>(color->data[0] + ptrdiff_t{color->linesize[0]} * y);
            const uint8_t* opacity = alpha ? alpha->data[0] + ptrdiff_t{alpha->linesize[0]} * y : nullptr;
            for (int x = 0; x < storedWidth; ++x)
            {
                uint32_t pixel = row[x];
                if (opacity)
                {
                    pixel = options.isPremultiplied ? Divide(pixel, opacity[x]) : pixel;
                    pixel = (pixel & 0x00ffffff) | uint32_t{opacity[x]} << 24;
                }
                else if (!ownAlpha)
                {
                    pixel |= 0xff000000;
                }
                target[y * place.stepY + x * place.stepX] = pixel;
            }
        }
    };
    WorkOnRows(storedHeight, copyRows, std::max(1, kFewestPixels / storedWidth));
    return picture;
}

Picture Shrink(const Picture& picture, int scale)
{
    if (scale <= 1)
    {
        return picture;
    }
    Picture result{.width = picture.width / scale, .height = picture.height / scale, .hasAlpha = picture.hasAlpha};
    result.pixels.reserve(size_t{4} * result.width * result.height);
    for (int y = 0; y < result.height; ++y)
    {
        for (int x = 0; x < result.width; ++x)
        {
            std::array<int, 4> sums{};
            for (int row = y * scale; row < (y + 1) * scale; ++row)
            {
                const uint8_t* const first = &picture.pixels[size_t{4} * (size_t{1} * row * picture.width + x * scale)];
                for (int i = 0; i < 4 * scale; ++i)
                {
                    sums[static_cast<size_t>(i % 4)] += first[i];
                }
            }
            std::ranges::transform(sums, std::back_inserter(result.pixels), [&](int sum) {
                return static_cast<uint8_t>((sum + scale * scale / 2) / (scale * scale));
            });
        }
    }
    return result;
}

Picture Turn(Picture picture, const Orientation& orientation)
{
    if (orientation == Orientation{})
    {
        return picture;
    }
    Picture turned{
        .width = orientation.SwapsSides() ? picture.height : picture.width,
        .height = orientation.SwapsSides() ? picture.width : picture.height,
        .hasAlpha = picture.hasAlpha,
    };
    turned.pixels.resize(picture.pixels.size());
    const auto [first, stepX, stepY] = PlacePixels(orientation, turned.width, turned.height);
    const auto* source = reinterpret_cast<const uint32_t*>(picture.pixels.data());
    auto* const target = reinterpret_cast<uint32_t*>(turned.pixels.data()) + first;
    for (int y = 0; y < picture.height; ++y)
    {
        for (int x = 0; x < picture.width; ++x)
        {
            target[y * stepY + x * stepX] = *source++;
        }
    }
    return turned;
}

namespace
{

int MostThreads() noexcept
{
    constexpr int kEnough = 8;
    return std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1, kEnough);
}

// Whoever has time takes the next part. The one who has asked does everything that nobody else has begun, so it never
// has to wait for a thread to have its turn. While other programs use the whole processor, that can take a second.
struct SharedWork
{
    const std::function<void(int part)>& work;
    const int parts;
    std::atomic<int> next{0};
    std::atomic<bool> hasProblem{false};
    std::exception_ptr problem;

    void DoRest() noexcept
    {
        for (int part = next++; part < parts && !hasProblem; part = next++)
        {
            try
            {
                work(part);
            }
            catch (...)
            {
                if (!hasProblem.exchange(true))
                {
                    problem = std::current_exception();
                }
            }
        }
    }
};

void CALLBACK Help(PTP_CALLBACK_INSTANCE, void* shared, PTP_WORK) noexcept
{
    static_cast<SharedWork*>(shared)->DoRest();
}

} // namespace

int ThreadsFor(int64_t pixels) noexcept
{
    constexpr int64_t kForOne = 1 << 19;
    return static_cast<int>(std::clamp<int64_t>(pixels / kForOne, 1, MostThreads()));
}

void WorkOnRows(int rows, const std::function<void(int first, int last)>& work, int fewest)
{
    const int parts = std::clamp(rows / fewest, 1, MostThreads());
    const auto beginning = [&](int part) { return static_cast<int>(int64_t{rows} * part / parts); };
    WorkOnParts(parts, [&](int part) { work(beginning(part), beginning(part + 1)); });
}

void WorkOnParts(int parts, const std::function<void(int part)>& work)
{
    SharedWork shared{work, parts};
    const int helpers = std::min(parts, MostThreads()) - 1;
    // Without help, it only takes longer.
    wil::unique_threadpool_work help(helpers > 0 ? CreateThreadpoolWork(&Help, &shared, nullptr) : nullptr);
    for (int i = 0; help && i < helpers; ++i)
    {
        SubmitThreadpoolWork(help.get());
    }
    shared.DoRest();
    help.reset(); // calls off everybody who has not begun, and waits for the others
    if (shared.problem)
    {
        std::rethrow_exception(shared.problem);
    }
}

} // namespace lc
