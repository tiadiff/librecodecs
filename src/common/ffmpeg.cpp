#include "pch.h"

#include "common/ffmpeg.h"
#include "common/log.h"

#include <mutex>

namespace lc
{

HRESULT HResultFromAvError(int error) noexcept
{
    if (error >= 0)
    {
        return S_OK;
    }
    switch (error)
    {
    case AVERROR(ENOMEM):
        return E_OUTOFMEMORY;
    case AVERROR(EINVAL):
        return E_INVALIDARG;
    case AVERROR(ENOSYS):
    case AVERROR_PATCHWELCOME:
        return E_NOTIMPL;
    case AVERROR_INVALIDDATA:
        return MF_E_INVALID_STREAM_DATA;
    case AVERROR_DECODER_NOT_FOUND:
    case AVERROR_DEMUXER_NOT_FOUND:
        return MF_E_TOPO_CODEC_NOT_FOUND;
    case AVERROR_EOF:
        return MF_E_END_OF_STREAM;
    default:
        return E_FAIL;
    }
}

int ThrowIfAvFailed(int result)
{
    if (result < 0)
    {
        char text[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(result, text, sizeof(text));
        THROW_HR_MSG(HResultFromAvError(result), "FFmpeg: %hs", text);
    }
    return result;
}

FramePtr AllocateFrame()
{
    FramePtr frame(av_frame_alloc());
    THROW_IF_NULL_ALLOC(frame.get());
    return frame;
}

PacketPtr AllocatePacket()
{
    PacketPtr packet(av_packet_alloc());
    THROW_IF_NULL_ALLOC(packet.get());
    return packet;
}

PacketPtr ClonePacket(const AVPacket& packet)
{
    PacketPtr clone(av_packet_clone(&packet));
    THROW_IF_NULL_ALLOC(clone.get());
    return clone;
}

FramePtr WithGreyChroma(const AVFrame& frame)
{
    struct Pair
    {
        AVPixelFormat plain;
        AVPixelFormat colored;
        int depth;
    };
    constexpr Pair kFormats[] = {
        {AV_PIX_FMT_GRAY8, AV_PIX_FMT_YUV420P, 8},         {AV_PIX_FMT_GRAY9LE, AV_PIX_FMT_YUV420P9LE, 9},
        {AV_PIX_FMT_GRAY10LE, AV_PIX_FMT_YUV420P10LE, 10}, {AV_PIX_FMT_GRAY12LE, AV_PIX_FMT_YUV420P12LE, 12},
        {AV_PIX_FMT_GRAY14LE, AV_PIX_FMT_YUV420P14LE, 14}, {AV_PIX_FMT_GRAY16LE, AV_PIX_FMT_YUV420P16LE, 16},
    };
    const auto* format = std::ranges::find(kFormats, static_cast<AVPixelFormat>(frame.format), &Pair::plain);
    if (format == std::end(kFormats) || frame.color_range != AVCOL_RANGE_MPEG)
    {
        return nullptr;
    }
    FramePtr colored(av_frame_clone(&frame));
    THROW_IF_NULL_ALLOC(colored.get());
    colored->format = format->colored;

    // One plane is enough for both, since they are the same.
    const int stride = av_image_get_linesize(format->colored, FFALIGN(frame.width, 64), 1);
    const size_t size = size_t{1} * stride * AV_CEIL_RSHIFT(frame.height, 1) + AV_INPUT_BUFFER_PADDING_SIZE;
    BufferPtr chroma(av_buffer_alloc(size));
    THROW_IF_NULL_ALLOC(chroma.get());
    if (format->depth == 8)
    {
        memset(chroma->data, 128, size);
    }
    else
    {
        std::fill_n(reinterpret_cast<uint16_t*>(chroma->data), size / sizeof(uint16_t),
                    static_cast<uint16_t>(1 << (format->depth - 1)));
    }
    colored->data[1] = colored->data[2] = chroma->data;
    colored->linesize[1] = colored->linesize[2] = stride;
    colored->buf[1] = chroma.release();
    return colored;
}

bool RemembersAfterFlush(AVCodecID codec) noexcept
{
    switch (codec)
    {
    case AV_CODEC_ID_SVQ3:      // shows a picture from before the jump
    case AV_CODEC_ID_SHORTEN:   // continues with the data it has gathered
    case AV_CODEC_ID_MUSEPACK7: // is silent for almost a second, also at the beginning
        return true;
    default:
        return false;
    }
}

void RedirectFFmpegLog() noexcept
{
    // The FFmpeg inside this module is statically linked, so this does not affect a host that uses
    // FFmpeg as well.
    static std::once_flag once;
    std::call_once(once, [] {
        av_log_set_level(AV_LOG_WARNING);
        av_log_set_callback([](void* instance, int level, const char* format, va_list arguments) {
            if (level > av_log_get_level())
            {
                return;
            }
            char text[512];
            int print_prefix = 1;
            av_log_format_line2(instance, level, format, arguments, text, sizeof(text), &print_prefix);
            size_t length = strlen(text);
            while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r'))
            {
                text[--length] = '\0';
            }
            Log(level <= AV_LOG_ERROR ? LogLevel::Warning : LogLevel::Info, "ffmpeg: %s", text);
        });
    });
}

} // namespace lc
