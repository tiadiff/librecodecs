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
