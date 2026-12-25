#include "pch.h"

#include "image/jxl_reader.h"
#include "image/color_profile.h"
#include "image/exif.h"

#include <thread>

#include <jxl/cms.h>
#include <jxl/thread_parallel_runner.h>
#include <lcms2.h>
#include <wincodec.h>

namespace lc
{
namespace
{

constexpr unsigned kMaxThreads = 8;

struct FreeRunner
{
    void operator()(void* runner) const noexcept { JxlThreadParallelRunnerDestroy(runner); }
};
using RunnerPtr = std::unique_ptr<void, FreeRunner>;

void ThrowIfFailed(JxlDecoderStatus status)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, status != JXL_DEC_SUCCESS);
}

std::vector<uint8_t> ReadProfile(const JxlDecoder* decoder, JxlColorProfileTarget target)
{
    size_t size = 0;
    ThrowIfFailed(JxlDecoderGetICCProfileSize(decoder, target, &size));
    std::vector<uint8_t> profile(size);
    ThrowIfFailed(JxlDecoderGetColorAsICCProfile(decoder, target, profile.data(), size));
    return profile;
}

JxlColorEncoding OrdinaryScreen(bool isGrey, JxlTransferFunction transfer = JXL_TRANSFER_FUNCTION_SRGB) noexcept
{
    return {
        .color_space = isGrey ? JXL_COLOR_SPACE_GRAY : JXL_COLOR_SPACE_RGB,
        .white_point = JXL_WHITE_POINT_D65,
        .primaries = JXL_PRIMARIES_SRGB,
        .transfer_function = transfer,
        .rendering_intent = JXL_RENDERING_INTENT_RELATIVE,
    };
}

bool IsOrdinary(const JxlColorEncoding& colors) noexcept
{
    return colors.primaries == JXL_PRIMARIES_SRGB && colors.white_point == JXL_WHITE_POINT_D65 &&
           colors.transfer_function == JXL_TRANSFER_FUNCTION_SRGB;
}

// A screen that shows the same colours as the one a profile describes.
JxlColorEncoding ScreenLike(const std::vector<uint8_t>& profile)
{
    JxlColorEncoding colors = OrdinaryScreen(false);
    const ProfilePtr opened = OpenProfile(profile);
    const std::pair<cmsTagSignature, double (&)[2]> primaries[] = {
        {cmsSigRedColorantTag, colors.primaries_red_xy},
        {cmsSigGreenColorantTag, colors.primaries_green_xy},
        {cmsSigBlueColorantTag, colors.primaries_blue_xy},
    };
    constexpr double kOrdinary[][2] = {{0.64, 0.33}, {0.30, 0.60}, {0.15, 0.06}};
    constexpr double kTolerance = 0.003;
    bool isOrdinary = true;
    for (size_t i = 0; i < std::size(primaries); ++i)
    {
        const auto& [tag, place] = primaries[i];
        const auto* color = opened ? static_cast<const cmsCIEXYZ*>(cmsReadTag(opened.get(), tag)) : nullptr;
        // Profiles describe colours as they look under warmer light than that of screens.
        constexpr cmsCIEXYZ kDaylight{0.95047, 1.0, 1.08883};
        cmsCIEXYZ adapted{};
        if (!color || !cmsAdaptToIlluminant(&adapted, cmsD50_XYZ(), &kDaylight, color) ||
            !(adapted.X + adapted.Y + adapted.Z > 0))
        {
            return OrdinaryScreen(false);
        }
        place[0] = adapted.X / (adapted.X + adapted.Y + adapted.Z);
        place[1] = adapted.Y / (adapted.X + adapted.Y + adapted.Z);
        isOrdinary = isOrdinary && std::abs(place[0] - kOrdinary[i][0]) < kTolerance &&
                     std::abs(place[1] - kOrdinary[i][1]) < kTolerance;
    }
    if (isOrdinary)
    {
        return OrdinaryScreen(false);
    }
    colors.primaries = JXL_PRIMARIES_CUSTOM;
    return colors;
}

std::optional<ColorMatrix> MatrixFrom(const JxlColorEncoding& colors) noexcept
{
    if (colors.primaries == JXL_PRIMARIES_SRGB && colors.white_point == JXL_WHITE_POINT_D65)
    {
        return std::nullopt;
    }
    std::array<float, 8> chromaticities{};
    size_t next = 0;
    for (const double* place :
         {colors.primaries_red_xy, colors.primaries_green_xy, colors.primaries_blue_xy, colors.white_point_xy})
    {
        chromaticities[next++] = static_cast<float>(place[0]);
        chromaticities[next++] = static_cast<float>(place[1]);
    }
    return MatrixFromPrimaries(chromaticities);
}

} // namespace

JxlReader::JxlReader(std::unique_ptr<InputStream> input) : m_file(ReadWhole(*input))
{
    const DecoderPtr decoder = Open(JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_BOX);
    bool isKnown = false;
    for (;;)
    {
        switch (JxlDecoderProcessInput(decoder.get()))
        {
        case JXL_DEC_BASIC_INFO:
            ThrowIfFailed(JxlDecoderGetBasicInfo(decoder.get(), &m_info));
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, av_image_check_size(m_info.xsize, m_info.ysize, 0, nullptr) < 0);
            break;
        case JXL_DEC_COLOR_ENCODING:
            ChooseColors(decoder.get());
            isKnown = true;
            break;
        case JXL_DEC_BOX:
        {
            JxlBoxType type{};
            JxlDecoderGetBoxType(decoder.get(), type, JXL_TRUE);
            if (memcmp(type, "Exif", 4) == 0 && m_exif.empty())
            {
                m_exif = CleanExif(ReadBox(decoder.get()));
            }
            break;
        }
        default:
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isKnown);
            return; // the end, or something is missing that is of no use
        }
    }
}

JxlReader::DecoderPtr JxlReader::Open(int events) const
{
    DecoderPtr decoder(JxlDecoderCreate(nullptr));
    THROW_IF_NULL_ALLOC(decoder.get());
    ThrowIfFailed(JxlDecoderSubscribeEvents(decoder.get(), events));
    ThrowIfFailed(JxlDecoderSetUnpremultiplyAlpha(decoder.get(), JXL_TRUE));
    ThrowIfFailed(JxlDecoderSetDecompressBoxes(decoder.get(), JXL_TRUE));
    // This does not say that it is everything. Otherwise nothing would be shown of a file whose end is missing.
    ThrowIfFailed(JxlDecoderSetInput(decoder.get(), m_file->data, static_cast<size_t>(m_file->size)));
    return decoder;
}

// There are two ways to store a picture. Either the numbers are kept as they were, and mean what a profile says. Or
// they are turned into what the eye sees, and the decoder can deliver the colours of any screen.
void JxlReader::ChooseColors(JxlDecoder* decoder)
{
    const bool isKept = m_info.uses_original_profile != JXL_FALSE;
    const bool isGrey = m_info.num_color_channels == 1;
    JxlColorEncoding colors{};
    if (JxlDecoderGetColorAsEncodedProfile(decoder, JXL_COLOR_PROFILE_TARGET_ORIGINAL, &colors) != JXL_DEC_SUCCESS)
    {
        std::vector<uint8_t> profile = ReadProfile(decoder, JXL_COLOR_PROFILE_TARGET_ORIGINAL);
        const bool isForRgb = IsRgbProfile(profile);
        if (isKept && isForRgb)
        {
            m_iccProfile = std::move(profile);
            return;
        }
        m_needsConversion = isKept; // shades of grey or inks, whose profile is of no use to others
        m_colors = isForRgb ? ScreenLike(profile) : OrdinaryScreen(isGrey);
    }
    else if (colors.transfer_function == JXL_TRANSFER_FUNCTION_LINEAR)
    {
        m_meaning = Meaning::Light;
        if (!isKept)
        {
            m_colors = OrdinaryScreen(isGrey, JXL_TRANSFER_FUNCTION_LINEAR);
        }
        else if (!isGrey)
        {
            m_matrix = MatrixFrom(colors);
        }
    }
    else if (colors.transfer_function == JXL_TRANSFER_FUNCTION_PQ ||
             colors.transfer_function == JXL_TRANSFER_FUNCTION_HLG)
    {
        m_meaning = Meaning::Hdr;
        if (!isKept)
        {
            m_colors = OrdinaryScreen(isGrey, colors.transfer_function);
            m_colors->primaries = colors.primaries = JXL_PRIMARIES_2100;
        }
        m_transfer = static_cast<AVColorTransferCharacteristic>(colors.transfer_function); // the numbers are the same
        m_primaries = colors.primaries == JXL_PRIMARIES_P3     ? AVCOL_PRI_SMPTE432
                      : colors.primaries == JXL_PRIMARIES_SRGB ? AVCOL_PRI_BT709
                                                               : AVCOL_PRI_BT2020;
    }
    else if (isGrey)
    {
        m_needsConversion = isKept && colors.transfer_function != JXL_TRANSFER_FUNCTION_SRGB;
        m_colors = OrdinaryScreen(true);
    }
    else if (!isKept)
    {
        colors.transfer_function = JXL_TRANSFER_FUNCTION_SRGB;
        m_colors = colors;
    }
    RequestColors(decoder);

    if (m_meaning == Meaning::Color && !isGrey && !IsOrdinary(m_colors ? *m_colors : colors))
    {
        m_iccProfile =
            ReadProfile(decoder, m_colors ? JXL_COLOR_PROFILE_TARGET_DATA : JXL_COLOR_PROFILE_TARGET_ORIGINAL);
    }
}

void JxlReader::RequestColors(JxlDecoder* decoder) const
{
    if (m_needsConversion)
    {
        ThrowIfFailed(JxlDecoderSetCms(decoder, *JxlGetDefaultCms()));
    }
    if (m_colors)
    {
        ThrowIfFailed(JxlDecoderSetOutputColorProfile(decoder, &*m_colors, nullptr, 0));
    }
}

// The size is not known in advance, because the content may be compressed.
std::vector<uint8_t> JxlReader::ReadBox(JxlDecoder* decoder) const
{
    constexpr size_t kLargest = 16 * 1024 * 1024;
    std::vector<uint8_t> data(64 * 1024);
    size_t used = 0;
    ThrowIfFailed(JxlDecoderSetBoxBuffer(decoder, data.data(), data.size()));
    while (JxlDecoderProcessInput(decoder) == JXL_DEC_BOX_NEED_MORE_OUTPUT && data.size() < kLargest)
    {
        used = data.size() - JxlDecoderReleaseBoxBuffer(decoder);
        data.resize(2 * data.size());
        ThrowIfFailed(JxlDecoderSetBoxBuffer(decoder, data.data() + used, data.size() - used));
    }
    data.resize(data.size() - JxlDecoderReleaseBoxBuffer(decoder));
    return data;
}

FramePtr JxlReader::DecodeFrame() const
{
    const DecoderPtr decoder = Open(JXL_DEC_COLOR_ENCODING | JXL_DEC_FULL_IMAGE);
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, kMaxThreads);
    const RunnerPtr runner(JxlThreadParallelRunnerCreate(nullptr, threads));
    THROW_IF_NULL_ALLOC(runner.get());
    ThrowIfFailed(JxlDecoderSetParallelRunner(decoder.get(), JxlThreadParallelRunner, runner.get()));

    FramePtr frame = AllocateFrame();
    JxlPixelFormat format{.num_channels = 4, .data_type = JXL_TYPE_UINT8, .endianness = JXL_LITTLE_ENDIAN, .align = 0};
    int bytes = 4;
    switch (m_meaning)
    {
    case Meaning::Color:
        frame->format = HasAlpha() ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB0;
        break;
    case Meaning::Light:
        frame->format = AV_PIX_FMT_RGBAF32LE;
        format.data_type = JXL_TYPE_FLOAT;
        bytes = 16;
        break;
    case Meaning::Hdr:
        frame->format = AV_PIX_FMT_RGBA64LE;
        frame->color_primaries = m_primaries;
        frame->color_trc = m_transfer;
        format.data_type = JXL_TYPE_UINT16;
        bytes = 8;
        break;
    }
    frame->width = Width();
    frame->height = Height();
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    frame->linesize[0] = bytes * Width();
    const size_t size = size_t{1} * static_cast<size_t>(frame->linesize[0]) * static_cast<size_t>(Height());
    frame->buf[0] = av_buffer_allocz(size + AV_INPUT_BUFFER_PADDING_SIZE);
    THROW_IF_NULL_ALLOC(frame->buf[0]);
    frame->data[0] = frame->buf[0]->data;

    for (;;)
    {
        switch (JxlDecoderProcessInput(decoder.get()))
        {
        case JXL_DEC_COLOR_ENCODING:
            RequestColors(decoder.get());
            break;
        case JXL_DEC_NEED_IMAGE_OUT_BUFFER:
            ThrowIfFailed(JxlDecoderSetImageOutBuffer(decoder.get(), &format, frame->data[0], size));
            break;
        case JXL_DEC_FULL_IMAGE:
            return frame; // more of them would be a film
        case JXL_DEC_NEED_MORE_INPUT:
            // The end of the file is missing. What is there may be enough for a blurred picture.
            ThrowIfFailed(JxlDecoderFlushImage(decoder.get()));
            return frame;
        default:
            THROW_HR(WINCODEC_ERR_BADIMAGE);
        }
    }
}

Picture JxlReader::Decode(int maxSize)
{
    const FramePtr frame = DecodeFrame();
    Picture picture =
        m_meaning == Meaning::Light
            ? RenderLight(*frame, {.matrix = m_matrix, .maxSize = maxSize})
            : RenderPicture(*frame, {.maxSize = maxSize, .isStillImage = true, .hasProfile = !m_iccProfile.empty()});
    picture.hasAlpha = HasAlpha();
    return picture;
}

} // namespace lc
