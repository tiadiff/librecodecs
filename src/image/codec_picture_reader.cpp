#include "pch.h"

#include "image/codec_picture_reader.h"
#include "image/color_profile.h"
#include "image/heif_file.h"
#include "image/light.h"
#include "image/portable_map.h"

#include <thread>

#include <wincodec.h>

namespace lc
{
namespace
{

constexpr unsigned kMaxThreads = 8;

const AVPixFmtDescriptor& Describe(int format)
{
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(format));
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, descriptor);
    return *descriptor;
}

// Palettes are left out: those of all decoders are opaque, apart from the one for Targa.
bool HasOpacity(const AVPixFmtDescriptor& descriptor) noexcept
{
    return (descriptor.flags & AV_PIX_FMT_FLAG_ALPHA) != 0 && (descriptor.flags & AV_PIX_FMT_FLAG_PAL) == 0;
}

// The same places in every row, for pictures with one or four bytes per pixel.
template <typename Work>
void ForEachPixel(const AVFrame& frame, int step, Work work)
{
    for (int y = 0; y < frame.height; ++y)
    {
        const uint8_t* row = frame.data[0] + ptrdiff_t{frame.linesize[0]} * y;
        for (int x = 0; x < frame.width; ++x)
        {
            work(row + ptrdiff_t{step} * x);
        }
    }
}

// Whether the opacity means something: not everything is invisible, and not everything is opaque.
bool IsOpacityUsed(const AVFrame& frame)
{
    uint8_t least = 255;
    uint8_t most = 0;
    const auto look = [&](uint8_t opacity) {
        least = std::min(least, opacity);
        most = std::max(most, opacity);
    };
    if (frame.format == AV_PIX_FMT_PAL8)
    {
        ForEachPixel(frame, 1, [&](const uint8_t* pixel) { look(frame.data[1][4 * *pixel + 3]); });
    }
    else
    {
        ForEachPixel(frame, 4, [&](const uint8_t* pixel) { look(pixel[3]); });
    }
    return most > 0 && least < 255;
}

} // namespace

CodecPictureReader::CodecPictureReader(std::unique_ptr<InputStream> input, AVCodecID codec)
    : m_codec(codec), m_input(std::move(input))
{
    if (codec == AV_CODEC_ID_IFF_ILBM || codec == AV_CODEC_ID_WEBP_ANIM || codec == AV_CODEC_ID_FITS)
    {
        Unpack();
        Inspect();
        return;
    }
    // Explorer asks for the size of every picture in a folder. That is at the beginning of a file, and renderers write
    // files with hundreds of megabytes.
    constexpr int64_t kBeginning = 256 * 1024;
    if (avio_size(m_input->Context()) > kBeginning)
    {
        try
        {
            m_file = ReadBeginning(*m_input, kBeginning);
            Inspect();
            if (!m_frame)
            {
                return; // the rest is read when it is needed
            }
        }
        CATCH_LOG();
    }
    ReadRest();
    Inspect();
}

void CodecPictureReader::ReadRest()
{
    if (m_input)
    {
        m_file = ReadWhole(*m_input);
        m_input.reset();
        const std::span<const uint8_t> file(m_file->data, static_cast<size_t>(m_file->size));
        if (IsPortableText(file))
        {
            const std::vector<uint8_t> packed = PackPortableText(file);
            m_file = AllocatePacket();
            ThrowIfAvFailed(av_new_packet(m_file.get(), static_cast<int>(packed.size())));
            memcpy(m_file->data, packed.data(), packed.size());
        }
    }
}

// Takes the picture out of a file that consists of pieces. In an animation, it is the first one.
void CodecPictureReader::Unpack()
{
    const FormatContextPtr container = OpenContainer(*m_input, L"");
    const std::span<AVStream* const> streams(container->streams, container->nb_streams);
    const auto stream =
        std::ranges::find(streams, m_codec, [](const AVStream* each) { return each->codecpar->codec_id; });
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, stream == streams.end());
    m_parameters.reset(avcodec_parameters_alloc());
    THROW_IF_NULL_ALLOC(m_parameters.get());
    ThrowIfAvFailed(avcodec_parameters_copy(m_parameters.get(), (*stream)->codecpar));
    m_file = AllocatePacket();
    do
    {
        av_packet_unref(m_file.get());
        ThrowIfAvFailed(av_read_frame(container.get(), m_file.get()));
    } while (m_file->stream_index != (*stream)->index);
    ThrowIfAvFailed(av_packet_make_refcounted(m_file.get()));
}

// Finds out everything about the picture without decoding it, if the decoder can do that. Those for small pictures
// cannot.
void CodecPictureReader::Inspect()
{
    const std::span<const uint8_t> file(m_file->data, static_cast<size_t>(m_file->size));
    if (m_codec == AV_CODEC_ID_EXR)
    {
        m_exr = FindExrPicture(file);
    }
    if (m_codec == AV_CODEC_ID_DPX)
    {
        constexpr size_t kTransfer = 801;
        constexpr uint8_t kPrintingDensity = 1;
        constexpr uint8_t kLogarithmic = 3;
        const uint8_t transfer = file.size() > kTransfer ? file[kTransfer] : uint8_t{0};
        m_isNegative = transfer == kPrintingDensity || transfer == kLogarithmic;
    }

    // The decoder for WebP takes a picture that it has been told to skip for a broken one.
    const bool canSkip = m_codec != AV_CODEC_ID_WEBP && m_codec != AV_CODEC_ID_WEBP_ANIM;
    const CodecContextPtr context = Open(0, canSkip ? AVDISCARD_ALL : AVDISCARD_DEFAULT);
    m_frame = DecodeFrame(*context);
    const int format = m_frame ? m_frame->format : context->pix_fmt;
    m_width = m_frame ? m_frame->width : context->width;
    m_height = m_frame ? m_frame->height : context->height;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_width <= 0 || m_height <= 0);
    m_hasAlpha = HasOpacity(Describe(format));
    if (m_codec == AV_CODEC_ID_TARGA && m_frame)
    {
        CheckOpacity();
    }
    if (m_codec == AV_CODEC_ID_JPEG2000 && Describe(format).nb_components >= 3)
    {
        try
        {
            ReadProfile();
        }
        CATCH_LOG(); // slightly wrong colours are better than none
    }
}

// Not all programs that store 32 bits per pixel use the last 8 of them, or say so.
void CodecPictureReader::CheckOpacity()
{
    constexpr size_t kDescriptor = 17;
    const bool isPalette = m_frame->format == AV_PIX_FMT_PAL8;
    const bool isPromised = isPalette || (m_file->data[kDescriptor] & 0x0f) != 0;
    if (m_frame->format != AV_PIX_FMT_BGRA && !isPalette)
    {
        return;
    }
    m_hasAlpha = isPromised && IsOpacityUsed(*m_frame);
    if (m_hasAlpha)
    {
        return;
    }
    if (isPalette)
    {
        ThrowIfAvFailed(av_frame_make_writable(m_frame.get()));
        for (int i = 0; i < AVPALETTE_COUNT; ++i)
        {
            m_frame->data[1][4 * i + 3] = 255;
        }
    }
    else
    {
        m_frame->format = AV_PIX_FMT_BGR0;
    }
}

// JP2 files consist of the same boxes as HEIF ones. The decoder does not tell about the profile in them.
void CodecPictureReader::ReadProfile()
{
    HeifBoxReader file(std::span<const uint8_t>(m_file->data, static_cast<size_t>(m_file->size)));
    constexpr uint32_t kSignature = 12; // the length of the first box, which is always the same
    if (HeifBoxReader(file).Number(4) != kSignature)
    {
        return; // the picture alone
    }
    while (const auto box = file.NextBox())
    {
        if (box->name != HeifName("jp2h"))
        {
            continue;
        }
        HeifBoxReader header(box->data);
        while (const auto property = header.NextBox())
        {
            if (property->name != HeifName("colr"))
            {
                continue;
            }
            HeifBoxReader content(property->data);
            const uint64_t method = content.Number(1);
            content.Number(2); // how important it is, and how exact
            const auto profile = content.Rest();
            if ((method == 2 || method == 3) && IsRgbProfile(profile))
            {
                m_iccProfile.assign(profile.begin(), profile.end());
            }
        }
        return;
    }
}

CodecContextPtr CodecPictureReader::Open(int reduction, AVDiscard skipped) const
{
    const AVCodec* codec = avcodec_find_decoder(m_codec);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNSUPPORTEDOPERATION, codec);
    CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    context->thread_count = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, kMaxThreads));
    context->thread_type = FF_THREAD_SLICE;
    context->skip_frame = skipped;
    context->lowres = reduction;
    if (m_parameters)
    {
        ThrowIfAvFailed(avcodec_parameters_to_context(context.get(), m_parameters.get()));
    }
    if (m_codec == AV_CODEC_ID_EXR)
    {
        ThrowIfAvFailed(av_opt_set(context->priv_data, "layer", m_exr.layer.c_str(), 0));
        ThrowIfAvFailed(av_opt_set_int(context->priv_data, "part", m_exr.part, 0));
    }
    ThrowIfAvFailed(avcodec_open2(context.get(), codec, nullptr));
    return context;
}

// Returns null when there is no picture, as intended or not.
FramePtr CodecPictureReader::DecodeFrame(AVCodecContext& context) const
{
    ThrowIfAvFailed(avcodec_send_packet(&context, m_file.get()));
    avcodec_send_packet(&context, nullptr);
    FramePtr frame = AllocateFrame();
    return avcodec_receive_frame(&context, frame.get()) >= 0 ? std::move(frame) : nullptr;
}

FramePtr CodecPictureReader::DecodeFrame(int maxSize) const
{
    // JPEG 2000 holds a picture in several sizes, each half as large as the one before. How many there are is only
    // found out by trying.
    int reduction = 0;
    if (m_codec == AV_CODEC_ID_JPEG2000 && maxSize > 0)
    {
        constexpr int kMostReductions = 5;
        while (reduction < kMostReductions && std::max(m_width, m_height) >> (reduction + 1) >= maxSize)
        {
            ++reduction;
        }
    }
    for (; reduction > 0; --reduction)
    {
        try
        {
            if (FramePtr frame = DecodeFrame(*Open(reduction, AVDISCARD_DEFAULT)))
            {
                return frame;
            }
        }
        CATCH_LOG();
    }
    FramePtr frame = DecodeFrame(*Open(0, AVDISCARD_DEFAULT));
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, frame);
    return frame;
}

Picture CodecPictureReader::Decode(int maxSize)
{
    ReadRest();
    const FramePtr decoded = m_frame ? nullptr : DecodeFrame(maxSize);
    const AVFrame& frame = decoded ? *decoded : *m_frame;
    const bool isLight =
        m_codec == AV_CODEC_ID_EXR || m_isNegative || (Describe(frame.format).flags & AV_PIX_FMT_FLAG_FLOAT) != 0;
    Picture picture;
    if (isLight)
    {
        LightOptions options{
            .isPremultiplied = frame.alpha_mode == AVALPHA_MODE_PREMULTIPLIED,
            .isNegative = m_isNegative,
            .maxSize = maxSize,
        };
        if (m_exr.chromaticities)
        {
            options.matrix = MatrixFromPrimaries(*m_exr.chromaticities);
        }
        picture = RenderLight(frame, options);
    }
    else
    {
        picture = RenderPicture(frame, {.maxSize = maxSize, .isStillImage = true, .hasProfile = !m_iccProfile.empty()});
    }
    picture.hasAlpha = m_hasAlpha;
    return picture;
}

} // namespace lc
