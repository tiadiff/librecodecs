// How pictures get into the samples that players receive.

#include "pch.h"

#include "codecs/decoded_texture.h"
#include "support/media.h"
#include "transforms/chroma.h"
#include "transforms/frame_writer.h"

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <random>

namespace lctest
{
namespace
{

const AVPixFmtDescriptor& LayoutOf(const AVFrame& frame)
{
    return *av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
}

// A picture whose numbers come from a function of the component, the column and the row.
lc::FramePtr MakePicture(AVPixelFormat format, int width, int height, const std::function<int(int, int, int)>& number)
{
    lc::FramePtr picture = lc::AllocateFrame();
    picture->format = format;
    picture->width = width;
    picture->height = height;
    lc::ThrowIfAvFailed(av_frame_get_buffer(picture.get(), 0));
    for (const AVBufferRef* buffer : picture->buf)
    {
        if (buffer)
        {
            memset(buffer->data, 0, buffer->size); // av_write_image_line2() only adds bits
        }
    }
    const AVPixFmtDescriptor& layout = LayoutOf(*picture);
    for (int component = 0; component < 3; ++component)
    {
        const int columns = AV_CEIL_RSHIFT(width, component == 0 ? 0 : layout.log2_chroma_w);
        const int rows = AV_CEIL_RSHIFT(height, component == 0 ? 0 : layout.log2_chroma_h);
        std::vector<uint16_t> line(static_cast<size_t>(columns));
        for (int y = 0; y < rows; ++y)
        {
            for (int x = 0; x < columns; ++x)
            {
                line[static_cast<size_t>(x)] = static_cast<uint16_t>(number(component, x, y));
            }
            av_write_image_line2(line.data(), picture->data, picture->linesize, &layout, 0, y, component, columns,
                                 sizeof(uint16_t));
        }
    }
    return picture;
}

const lc::OutputFormat& FindFormat(const std::vector<lc::OutputFormat>& formats, const GUID& subtype)
{
    const auto found = std::ranges::find(formats, subtype, &lc::OutputFormat::subtype);
    THROW_HR_IF(E_INVALIDARG, found == formats.end());
    return *found;
}

// What the writer makes of a picture in NV12 or P010, as whole numbers.
std::vector<int> WriteTo420(const AVFrame& picture, const GUID& subtype)
{
    const auto formats = lc::OutputFormatsFor(static_cast<AVPixelFormat>(picture.format), {});
    lc::FrameWriter writer;
    writer.SetFormat(FindFormat(formats, subtype), picture.width, picture.height, nullptr);
    const std::vector<uint8_t> data = Contents(writer.Write(picture).get());
    if (subtype == MFVideoFormat_NV12)
    {
        return {data.begin(), data.end()};
    }
    std::vector<int> numbers(data.size() / 2);
    for (size_t i = 0; i < numbers.size(); ++i)
    {
        numbers[i] = data[2 * i] | data[2 * i + 1] << 8;
    }
    return numbers;
}

// --- Memory ---------------------------------------------------------------------------------------------------------

// A picture that ends, or begins, right at a page of memory that cannot be read.
class GuardedPicture
{
public:
    GuardedPicture(AVPixelFormat format, int width, int height, bool upsideDown)
    {
        const auto size = static_cast<size_t>(av_image_get_buffer_size(format, width, height, 1));
        const size_t page = 4096;
        const size_t room = (size + page - 1) / page * page;
        m_memory.reset(VirtualAlloc(nullptr, room + 2 * page, MEM_RESERVE, PAGE_NOACCESS));
        THROW_LAST_ERROR_IF_NULL(m_memory);
        auto* const usable = static_cast<uint8_t*>(m_memory.get()) + page;
        THROW_LAST_ERROR_IF_NULL(VirtualAlloc(usable, room, MEM_COMMIT, PAGE_READWRITE));
        uint8_t* const start = upsideDown ? usable : usable + room - size;
        for (size_t i = 0; i < size; ++i)
        {
            start[i] = static_cast<uint8_t>(i * 31 % 251);
        }
        frame->format = format;
        frame->width = width;
        frame->height = height;
        lc::ThrowIfAvFailed(av_image_fill_arrays(frame->data, frame->linesize, start, format, width, height, 1));
        // The writer keeps a reference to what it converts.
        frame->buf[0] = av_buffer_create(start, size, [](void*, uint8_t*) {}, nullptr, AV_BUFFER_FLAG_READONLY);
        if (upsideDown)
        {
            frame->data[0] += ptrdiff_t{frame->linesize[0]} * (height - 1);
            frame->linesize[0] = -frame->linesize[0];
        }
    }

    lc::FramePtr frame = lc::AllocateFrame();

private:
    wil::unique_virtualalloc_ptr<> m_memory;
};

TEST(FrameWriter, ReadsNothingBeyondThePicture)
{
    struct Case
    {
        AVPixelFormat format;
        bool upsideDown;
    };
    for (const Case& test :
         {Case{AV_PIX_FMT_YUV420P, false}, Case{AV_PIX_FMT_NV12, false}, Case{AV_PIX_FMT_YUV422P, false},
          Case{AV_PIX_FMT_YUV444P, false}, Case{AV_PIX_FMT_YUYV422, false}, Case{AV_PIX_FMT_GRAY8, false},
          Case{AV_PIX_FMT_YUV420P10LE, false}, Case{AV_PIX_FMT_YUV422P10LE, false}, Case{AV_PIX_FMT_Y210LE, false},
          Case{AV_PIX_FMT_YUV420P12LE, false}, Case{AV_PIX_FMT_YUV422P12LE, false}, Case{AV_PIX_FMT_Y212LE, false},
          Case{AV_PIX_FMT_BGRA, false}, Case{AV_PIX_FMT_BGRA, true}, Case{AV_PIX_FMT_BGR24, false},
          Case{AV_PIX_FMT_BGR24, true}, Case{AV_PIX_FMT_RGB555LE, true}})
    {
        const GuardedPicture picture(test.format, 101, 57, test.upsideDown);
        for (const lc::OutputFormat& format : lc::OutputFormatsFor(test.format, {}))
        {
            lc::FrameWriter writer;
            writer.SetFormat(format, 101, 57, nullptr);
            EXPECT_TRUE(writer.Write(*picture.frame)) << av_get_pix_fmt_name(test.format);
        }
    }
}

// The writer divides its work. This tries many heights, so that the parts have all kinds of sizes.
TEST(FrameWriter, CopiesWithoutLoss)
{
    const std::pair<AVPixelFormat, GUID> cases[] = {
        {AV_PIX_FMT_YUV420P, MFVideoFormat_I420}, {AV_PIX_FMT_NV12, MFVideoFormat_NV12},
        {AV_PIX_FMT_P010LE, MFVideoFormat_P010},  {AV_PIX_FMT_YUYV422, MFVideoFormat_YUY2},
        {AV_PIX_FMT_Y210LE, MFVideoFormat_Y210},  {AV_PIX_FMT_BGRA, MFVideoFormat_ARGB32},
    };
    for (const auto& [pixelFormat, subtype] : cases)
    {
        const auto formats = lc::OutputFormatsFor(pixelFormat, {});
        const auto format = std::ranges::find(formats, subtype, &lc::OutputFormat::subtype);
        ASSERT_NE(format, formats.end()) << av_get_pix_fmt_name(pixelFormat);
        for (const int height : {90, 180, 240, 242, 360, 486, 720, 1080})
        {
            const GuardedPicture picture(pixelFormat, 128, height, false);
            lc::FrameWriter writer;
            writer.SetFormat(*format, 128, height, nullptr);
            const auto written = Contents(writer.Write(*picture.frame).get());
            const std::span<const uint8_t> expected(picture.frame->data[0], written.size());
            EXPECT_TRUE(std::ranges::equal(written, expected)) << av_get_pix_fmt_name(pixelFormat) << " " << height;
        }
    }
}

// --- Colours --------------------------------------------------------------------------------------------------------

// These take a way of their own, because every player gets them for every picture.
const std::pair<AVPixelFormat, GUID> kFastFormats[] = {
    {AV_PIX_FMT_YUV420P, MFVideoFormat_NV12},     {AV_PIX_FMT_YUV422P, MFVideoFormat_NV12},
    {AV_PIX_FMT_YUYV422, MFVideoFormat_NV12},     {AV_PIX_FMT_YUV420P10LE, MFVideoFormat_P010},
    {AV_PIX_FMT_YUV422P10LE, MFVideoFormat_P010}, {AV_PIX_FMT_Y210LE, MFVideoFormat_P010},
    {AV_PIX_FMT_YUV420P12LE, MFVideoFormat_P010}, {AV_PIX_FMT_YUV422P12LE, MFVideoFormat_P010},
    {AV_PIX_FMT_Y212LE, MFVideoFormat_P010},
};

// For a component that assumes BT.709 whatever it is told. A strong red, where the two differ most.
TEST(FrameWriter, ConvertsTheMatrix)
{
    constexpr double kRed = 200;
    constexpr double kGreen = 40;
    constexpr double kBlue = 60;
    const auto encode = [](double red, double blue) {
        const double y = red * kRed + (1 - red - blue) * kGreen + blue * kBlue;
        return std::array{static_cast<int>(std::lround(y)),
                          static_cast<int>(std::lround(128 + (kBlue - y) / (2 * (1 - blue)))),
                          static_cast<int>(std::lround(128 + (kRed - y) / (2 * (1 - red))))};
    };
    const auto before = encode(0.299, 0.114);
    const auto after = encode(0.2126, 0.0722);
    const lc::FramePtr picture =
        MakePicture(AV_PIX_FMT_YUV420P, 64, 48, [&](int component, int, int) { return before.at(component); });
    picture->color_range = AVCOL_RANGE_JPEG;
    const auto formats = lc::OutputFormatsFor(AV_PIX_FMT_YUV420P, {});
    const auto format = std::ranges::find(formats, MFVideoFormat_NV12, &lc::OutputFormat::subtype);
    ASSERT_NE(format, formats.end());
    lc::FrameWriter writer;
    writer.SetFormat(*format, 64, 48, nullptr);
    for (const bool converts : {false, true, false})
    {
        writer.ConvertMatrixFrom(converts ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_UNSPECIFIED);
        const auto written = Contents(writer.Write(*picture).get());
        const auto& expected = converts ? after : before;
        EXPECT_NEAR(written.at(64 * 24 + 32), expected[0], 1);
        EXPECT_NEAR(written.at(64 * 48 + 64 * 12 + 32), expected[1], 1);
        EXPECT_NEAR(written.at(64 * 48 + 64 * 12 + 33), expected[2], 1);
    }
}

// The brightness stays as it is. Of the colours in 4:2:2, two rows become one with the mean, rounded up.
TEST(FrameWriter, MixesTheColorsOfTwoRows)
{
    std::mt19937 random(1);
    for (const auto& [pixelFormat, subtype] : kFastFormats)
    {
        const AVPixFmtDescriptor& layout = *av_pix_fmt_desc_get(pixelFormat);
        const int depth = layout.comp[0].depth;
        const int unit = subtype == MFVideoFormat_P010 ? 1 << (16 - depth) : 1; // P010 has its bits at the top
        const size_t rows = layout.log2_chroma_h == 1 ? 1 : 2;
        for (const auto& [width, height] : {std::pair{2, 2}, {18, 4}, {34, 6}, {130, 10}})
        {
            const auto anything = [&](int, int, int) { return static_cast<int>(random() >> (32 - depth)); };
            const lc::FramePtr picture = MakePicture(pixelFormat, width, height, anything);
            const std::vector<uint16_t> luma = NumbersOf(*picture, 0);
            const std::vector<uint16_t> chroma[] = {NumbersOf(*picture, 1), NumbersOf(*picture, 2)};
            std::vector<int> expected;
            for (const uint16_t number : luma)
            {
                expected.push_back(number * unit);
            }
            const size_t columns = static_cast<size_t>(width) / 2;
            for (size_t i = 0; i < 2 * columns * static_cast<size_t>(height) / 2; ++i)
            {
                const std::vector<uint16_t>& plane = chroma[i % 2];
                const size_t first = i / 2 / columns * rows * columns + i / 2 % columns;
                const size_t second = first + (rows - 1) * columns;
                expected.push_back((plane[first] + plane[second] + 1) / 2 * unit);
            }
            EXPECT_EQ(WriteTo420(*picture, subtype), expected)
                << av_get_pix_fmt_name(pixelFormat) << " " << width << " x " << height;

            // Without any room between the rows and behind the last one.
            const GuardedPicture guarded(pixelFormat, width, height, false);
            av_image_copy2(guarded.frame->data, guarded.frame->linesize, picture->data, picture->linesize, pixelFormat,
                           width, height);
            EXPECT_EQ(WriteTo420(*guarded.frame, subtype), expected)
                << av_get_pix_fmt_name(pixelFormat) << " " << width << " x " << height << " in little memory";
        }
    }
}

// The high-precision paths must match the scaler, including the dither on flat colours.
void CheckReduction(AVPixelFormat format, AVColorRange range = AVCOL_RANGE_MPEG)
{
    const AVPixFmtDescriptor& layout = *av_pix_fmt_desc_get(format);
    const bool is420 = layout.log2_chroma_h == 1;
    const bool planar = (layout.flags & AV_PIX_FMT_FLAG_PLANAR) != 0;
    const int levels = 1 << layout.comp[0].depth;
    std::mt19937 random(42);
    for (const auto [width, height] : {std::pair{2, 2},
                                       {14, 6},
                                       {16, 8},
                                       {32, 10},
                                       {2, 12},
                                       {16, 14},
                                       {18, 32},
                                       {34, 18},
                                       {128, 72},
                                       {510, 56},
                                       {512, 90},
                                       {514, 42},
                                       {1042, 80},
                                       {2048, 32},
                                       {2050, 70},
                                       {1920, 1080},
                                       {3840, 2160},
                                       {4098, 512},
                                       {8192, 16}})
    {
        if (height < 12 && !is420)
        {
            continue;
        }
        SCOPED_TRACE(::testing::Message() << av_get_pix_fmt_name(format) << " " << width << "x" << height);
        const auto value = [&](int component, int x, int y) {
            if (y == 0 || y == height - 1)
            {
                return (x + component + y) % 2 ? levels - 1 : 0;
            }
            return static_cast<int>(random() % static_cast<unsigned>(levels));
        };
        auto picture = MakePicture(format, width, height, value);
        picture->colorspace = AVCOL_SPC_BT709;
        picture->color_range = range;
        SCOPED_TRACE(av_color_range_name(range));
        lc::ScalerPtr scaler(sws_alloc_context());
        ASSERT_TRUE(scaler);
        scaler->flags = SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT;
        scaler->threads = 1;
        auto reference = lc::AllocateFrame();
        reference->format = AV_PIX_FMT_NV12;
        reference->width = width;
        reference->height = height;
        reference->colorspace = picture->colorspace;
        reference->color_range = picture->color_range;
        lc::ThrowIfAvFailed(av_frame_get_buffer(reference.get(), 0));
        for (const auto location :
             {AVCHROMA_LOC_LEFT, AVCHROMA_LOC_CENTER, AVCHROMA_LOC_UNSPECIFIED, AVCHROMA_LOC_TOPLEFT, AVCHROMA_LOC_TOP,
              AVCHROMA_LOC_BOTTOMLEFT, AVCHROMA_LOC_BOTTOM})
        {
            if (!is420 && location > AVCHROMA_LOC_CENTER)
            {
                continue; // 4:2:2 with other locations takes a different filter
            }
            SCOPED_TRACE(av_chroma_location_name(location));
            picture->chroma_location = location == AVCHROMA_LOC_UNSPECIFIED ? AVCHROMA_LOC_LEFT : location;
            reference->chroma_location = picture->chroma_location;
            lc::ThrowIfAvFailed(sws_scale_frame(scaler.get(), reference.get(), picture.get()));
            const GuardedPicture source(format, width, height, false);
            const GuardedPicture target(AV_PIX_FMT_NV12, width, height, false);
            if (location == AVCHROMA_LOC_UNSPECIFIED)
            {
                // The first row may be at the end. All calculations must retain the sign of the pitch.
                const auto flip = [](AVFrame& frame, int plane, int rows) {
                    frame.data[plane] += ptrdiff_t{frame.linesize[plane]} * (rows - 1);
                    frame.linesize[plane] = -frame.linesize[plane];
                };
                flip(*source.frame, 0, height);
                if (planar)
                {
                    const int colorRows = is420 ? height / 2 : height;
                    flip(*source.frame, 1, colorRows);
                    flip(*source.frame, 2, colorRows);
                }
                flip(*target.frame, 0, height);
                flip(*target.frame, 1, height / 2);
            }
            av_image_copy2(source.frame->data, source.frame->linesize, picture->data, picture->linesize, format, width,
                           height);
            source.frame->chroma_location = location;
            source.frame->color_range = range;
            source.frame->colorspace = picture->colorspace;
            ASSERT_TRUE(lc::ConvertTo420(*source.frame, AV_PIX_FMT_NV12, target.frame->data, target.frame->linesize));
            for (int plane = 0; plane < 2; ++plane)
            {
                for (int row = 0; row < height >> plane; ++row)
                {
                    const auto* actual = target.frame->data[plane] + ptrdiff_t{row} * target.frame->linesize[plane];
                    const auto* expected = reference->data[plane] + ptrdiff_t{row} * reference->linesize[plane];
                    ASSERT_EQ(memcmp(actual, expected, static_cast<size_t>(width)), 0)
                        << "plane " << plane << ", row " << row;
                }
            }
        }
    }
}

TEST(FrameWriter, ReducesTenBit422LikeTheScaler)
{
    CheckReduction(AV_PIX_FMT_Y210LE);
    CheckReduction(AV_PIX_FMT_YUV422P10LE);
}

TEST(FrameWriter, ReducesTenBit420LikeTheScaler)
{
    CheckReduction(AV_PIX_FMT_YUV420P10LE);
}

TEST(FrameWriter, ReducesFullRangeTenBit420LikeTheScaler)
{
    CheckReduction(AV_PIX_FMT_YUV420P10LE, AVCOL_RANGE_JPEG);
}

TEST(FrameWriter, ReducesTwelveBit420LikeTheScaler)
{
    for (const auto range : {AVCOL_RANGE_MPEG, AVCOL_RANGE_JPEG})
    {
        CheckReduction(AV_PIX_FMT_YUV420P12LE, range);
    }
}

TEST(FrameWriter, ReducesTwelveBit422LikeTheScaler)
{
    for (const auto range : {AVCOL_RANGE_MPEG, AVCOL_RANGE_JPEG})
    {
        CheckReduction(AV_PIX_FMT_YUV422P12LE, range);
        CheckReduction(AV_PIX_FMT_Y212LE, range);
    }
}

void CheckInterlaced420(AVPixelFormat format)
{
    const GuardedPicture field(format, 32, 24, false);
    const GuardedPicture target(AV_PIX_FMT_NV12, 32, 24, false);
    field.frame->flags |= AV_FRAME_FLAG_INTERLACED;
    EXPECT_FALSE(lc::ConvertTo420(*field.frame, AV_PIX_FMT_NV12, target.frame->data, target.frame->linesize));
}

TEST(FrameWriter, LeavesInterlacedTenBit420ToTheScaler)
{
    CheckInterlaced420(AV_PIX_FMT_YUV420P10LE);
}

void CheckSpecial422(AVPixelFormat format)
{
    const GuardedPicture target(AV_PIX_FMT_NV12, 32, 24, false);
    const auto converted = [&](const AVFrame& picture) {
        return lc::ConvertTo420(picture, AV_PIX_FMT_NV12, target.frame->data, target.frame->linesize);
    };
    const GuardedPicture shortPicture(format, 32, 8, false);
    EXPECT_FALSE(converted(*shortPicture.frame));
    const GuardedPicture film(format, 32, 24, false);
    film.frame->flags = AV_FRAME_FLAG_INTERLACED;
    EXPECT_FALSE(converted(*film.frame));
    film.frame->flags = 0;
    for (const auto location : {AVCHROMA_LOC_TOPLEFT, AVCHROMA_LOC_TOP, AVCHROMA_LOC_BOTTOMLEFT, AVCHROMA_LOC_BOTTOM})
    {
        film.frame->chroma_location = location;
        EXPECT_FALSE(converted(*film.frame));
    }
}

TEST(FrameWriter, LeavesSpecialTenBit422ToTheScaler)
{
    CheckSpecial422(AV_PIX_FMT_Y210LE);
    CheckSpecial422(AV_PIX_FMT_YUV422P10LE);
}

TEST(FrameWriter, LeavesSpecialTwelveBitPicturesToTheScaler)
{
    CheckInterlaced420(AV_PIX_FMT_YUV420P12LE);
    CheckSpecial422(AV_PIX_FMT_Y212LE);
    CheckSpecial422(AV_PIX_FMT_YUV422P12LE);
}

// A second card returns P012. Its padding bits are not part of the picture. Check full SIMD groups,
// short rows, the last chroma pair of an odd size, signed pitches and presentation metadata.
TEST(FrameWriter, KeepsAllTwelveBitsFromTheOtherCard)
{
    for (const auto [width, height] : {std::pair{2, 2}, {13, 7}, {16, 18}, {32, 16}, {65, 33}, {1920, 1080}})
    {
        const auto number = [](int component, int x, int y) { return (x * 217 + y * 43 + component * 1201) & 4095; };
        const auto reference = MakePicture(AV_PIX_FMT_YUV420P12LE, width, height, number);
        const auto packed = MakePicture(AV_PIX_FMT_P012LE, width, height, number);
        for (const bool negative : {false, true})
        {
            const GuardedPicture mapped(AV_PIX_FMT_P012LE, width, height, false);
            auto& frame = *mapped.frame;
            frame.pts = 123456;
            frame.best_effort_timestamp = 234567;
            frame.color_range = AVCOL_RANGE_MPEG;
            frame.colorspace = AVCOL_SPC_BT2020_NCL;
            if (negative)
            {
                for (int plane = 0; plane < 2; ++plane)
                {
                    const int rows = AV_CEIL_RSHIFT(height, plane);
                    frame.data[plane] += ptrdiff_t{frame.linesize[plane]} * (rows - 1);
                    frame.linesize[plane] = -frame.linesize[plane];
                }
            }
            av_image_copy2(frame.data, frame.linesize, packed->data, packed->linesize, AV_PIX_FMT_P012LE, width,
                           height);
            for (int plane = 0; plane < 2; ++plane)
            {
                const int length = av_image_get_linesize(AV_PIX_FMT_P012LE, width, plane);
                for (int y = 0; y < AV_CEIL_RSHIFT(height, plane); ++y)
                {
                    auto* data = frame.data[plane] + ptrdiff_t{y} * frame.linesize[plane];
                    for (int x = 0; x < length; x += 2)
                    {
                        data[x] |= 15;
                    }
                }
            }
            const lc::FramePtr restored = lc::PlanarMain12(frame);
            ASSERT_EQ(restored->format, AV_PIX_FMT_YUV420P12LE);
            ASSERT_EQ(restored->width, width);
            ASSERT_EQ(restored->height, height);
            EXPECT_EQ(restored->pts, frame.pts);
            EXPECT_EQ(restored->best_effort_timestamp, frame.best_effort_timestamp);
            EXPECT_EQ(restored->color_range, frame.color_range);
            EXPECT_EQ(restored->colorspace, frame.colorspace);
            for (int c = 0; c < 3; ++c)
            {
                EXPECT_EQ(NumbersOf(*restored, c), NumbersOf(*reference, c));
            }
        }
    }
}

// The rows next to each other belong to different moments in interlaced pictures.
TEST(FrameWriter, KeepsTheColorsOfFieldsApart)
{
    constexpr int kWidth = 64;
    constexpr int kHeight = 32;
    for (const auto& [pixelFormat, subtype] : kFastFormats)
    {
        const AVPixFmtDescriptor& layout = *av_pix_fmt_desc_get(pixelFormat);
        const int one = 1 << (layout.comp[0].depth - 8);
        const lc::FramePtr picture = MakePicture(pixelFormat, kWidth, kHeight, [&](int component, int, int y) {
            return component == 0 ? 100 * one : y % 2 == 0 ? 60 * one : 200 * one;
        });
        picture->flags |= AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
        const std::vector<int> written = WriteTo420(*picture, subtype);
        const int unit = subtype == MFVideoFormat_P010 ? 256 : 1;
        for (int row = 0; row < kHeight / 2; ++row)
        {
            const int color = written[static_cast<size_t>((kHeight + row) * kWidth + kWidth / 2)] / unit;
            EXPECT_NEAR(color, row % 2 == 0 ? 60 : 200, 1) << av_get_pix_fmt_name(pixelFormat) << " row " << row;
        }
    }
}

// --- Textures -------------------------------------------------------------------------------------------------------

struct TextureFormat
{
    DXGI_FORMAT format;
    AVPixelFormat pixelFormat;
};

// Everything that graphics cards decode to.
const TextureFormat kTextureFormats[] = {
    {DXGI_FORMAT_NV12, AV_PIX_FMT_NV12},   {DXGI_FORMAT_P010, AV_PIX_FMT_P010LE},
    {DXGI_FORMAT_P016, AV_PIX_FMT_P012LE}, {DXGI_FORMAT_YUY2, AV_PIX_FMT_YUYV422},
    {DXGI_FORMAT_Y210, AV_PIX_FMT_Y210LE}, {DXGI_FORMAT_Y216, AV_PIX_FMT_Y212LE},
    {DXGI_FORMAT_AYUV, AV_PIX_FMT_VUYX},   {DXGI_FORMAT_Y410, AV_PIX_FMT_XV30LE},
    {DXGI_FORMAT_Y416, AV_PIX_FMT_XV36LE},
};

// A picture without hard edges, for which it hardly matters how the colours of several pixels become one.
lc::FramePtr MakeSmoothPicture(AVPixelFormat format, int width, int height)
{
    const AVPixFmtDescriptor& layout = *av_pix_fmt_desc_get(format);
    return MakePicture(format, width, height, [&](int component, int x, int y) {
        const int columns = component == 0 ? 1 : 1 << layout.log2_chroma_w;
        const int rows = component == 0 ? 1 : 1 << layout.log2_chroma_h;
        const double wave = std::sin(x * columns / 80.0 + component) * std::cos(y * rows / 60.0 - component);
        return static_cast<int>(std::lround((128 + 100 * wave) * (1 << (layout.comp[component].depth - 8))));
    });
}

// Puts a picture into the second one of two textures, as decoders have them. Returns null if the card has no such.
wil::com_ptr<ID3D11Texture2D> MakeTexture(ID3D11Device* card, DXGI_FORMAT format, const AVFrame& picture)
{
    const auto pixelFormat = static_cast<AVPixelFormat>(picture.format);
    std::vector<uint8_t> data(
        static_cast<size_t>(av_image_get_buffer_size(pixelFormat, picture.width, picture.height, 1)));
    const uint8_t* const planes[] = {picture.data[0], picture.data[1], picture.data[2], picture.data[3]};
    lc::ThrowIfAvFailed(av_image_copy_to_buffer(data.data(), static_cast<int>(data.size()), planes, picture.linesize,
                                                pixelFormat, picture.width, picture.height, 1));
    D3D11_TEXTURE2D_DESC description{
        .Width = static_cast<UINT>(picture.width),
        .Height = static_cast<UINT>(picture.height),
        .MipLevels = 1,
        .ArraySize = 1,
        .Format = format,
        .SampleDesc = {1, 0},
        .Usage = D3D11_USAGE_STAGING,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,
    };
    const D3D11_SUBRESOURCE_DATA content{
        .pSysMem = data.data(),
        .SysMemPitch = static_cast<UINT>(av_image_get_linesize(pixelFormat, picture.width, 0)),
    };
    wil::com_ptr<ID3D11Texture2D> staging;
    wil::com_ptr<ID3D11Texture2D> texture;
    if (FAILED(card->CreateTexture2D(&description, &content, staging.put())))
    {
        return nullptr;
    }
    description.ArraySize = 2;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_DECODER;
    description.CPUAccessFlags = 0;
    if (FAILED(card->CreateTexture2D(&description, nullptr, texture.put())))
    {
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE; // the imitation cannot decode
        if (FAILED(card->CreateTexture2D(&description, nullptr, texture.put())))
        {
            return nullptr;
        }
    }
    wil::com_ptr<ID3D11DeviceContext> context;
    card->GetImmediateContext(context.put());
    context->CopySubresourceRegion(texture.get(), 1, 0, 0, 0, staging.get(), 0, nullptr);
    return texture;
}

// With the video processor of the card or without it.
TEST(FrameWriter, ConvertsTexturesOfEveryFormat)
{
    constexpr int kWidth = 256;
    constexpr int kHeight = 144;
    int count = 0;
    for (const auto& card : GraphicsCards(true))
    {
        const auto manager = CreateDeviceManager(card.get());
        const std::vector<DXGI_FORMAT> known = lc::TextureFormatsOf(card.get());
        for (const TextureFormat& source : kTextureFormats)
        {
            const lc::FramePtr picture = MakeSmoothPicture(source.pixelFormat, kWidth, kHeight);
            const auto texture = MakeTexture(card.get(), source.format, *picture);
            if (!texture)
            {
                continue;
            }
            // Only a part of the picture is to be seen.
            const lc::FramePtr decoded = lc::AllocateFrame();
            decoded->format = AV_PIX_FMT_D3D11;
            decoded->data[0] = reinterpret_cast<uint8_t*>(texture.get());
            decoded->data[1] = reinterpret_cast<uint8_t*>(static_cast<intptr_t>(1));
            decoded->crop_left = 6;
            decoded->crop_top = 10;
            decoded->width = 202;
            decoded->height = 88;
            picture->crop_left = decoded->crop_left;
            picture->crop_top = decoded->crop_top;
            picture->crop_right = kWidth - decoded->crop_left - decoded->width;
            picture->crop_bottom = kHeight - decoded->crop_top - decoded->height;
            lc::ThrowIfAvFailed(av_frame_apply_cropping(picture.get(), AV_FRAME_CROP_UNALIGNED));

            for (const lc::OutputFormat& target : lc::OutputFormatsFor(source.pixelFormat, known))
            {
                lc::FrameWriter onCard;
                onCard.SetDevice(manager.get(), card.get());
                onCard.SetFormat(target, decoded->width, decoded->height, nullptr);
                lc::FrameWriter inMemory;
                inMemory.SetFormat(target, picture->width, picture->height, nullptr);
                const auto actual = Contents(onCard.Write(*decoded).get());
                const auto expected = Contents(inMemory.Write(*picture).get());
                ASSERT_EQ(actual.size(), expected.size());
                // Of 16-bit numbers, only the upper byte is the same everywhere.
                const bool isWide = av_pix_fmt_desc_get(target.pixelFormat)->comp[0].depth > 8;
                int largest = 0;
                for (size_t i = isWide ? 1 : 0; i < actual.size(); i += isWide ? 2 : 1)
                {
                    largest = std::max(largest, std::abs(actual[i] - expected[i]));
                }
                EXPECT_LE(largest, 2) << av_get_pix_fmt_name(source.pixelFormat) << " to "
                                      << av_get_pix_fmt_name(target.pixelFormat) << " on card " << count;
            }
        }
        ++count;
    }
    if (count == 0)
    {
        GTEST_SKIP() << "no graphics card, not even an imitation";
    }
}

} // namespace
} // namespace lctest
