#pragma once

// The FFmpeg headers, and the small amount of glue that makes the C API safe to use from C++.

#pragma warning(push)
#pragma warning(disable : 4244) // conversion, possible loss of data (libavutil/common.h)
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#pragma warning(pop)

#include <memory>
#include <string>

namespace lc
{

// Media Foundation counts time in units of 100 nanoseconds. FFmpeg treats timestamps as opaque numbers
// with a time base, so they are passed through unchanged.
inline constexpr AVRational kTimeBase{1, 10'000'000};
inline constexpr int64_t kTicksPerSecond = 10'000'000;

template <auto Free>
struct FreeThroughAddress
{
    template <typename T>
    void operator()(T* pointer) const noexcept
    {
        Free(&pointer);
    }
};

template <auto Free>
struct FreeDirectly
{
    template <typename T>
    void operator()(T* pointer) const noexcept
    {
        Free(pointer);
    }
};

using BufferPtr = std::unique_ptr<AVBufferRef, FreeThroughAddress<av_buffer_unref>>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, FreeThroughAddress<avcodec_free_context>>;
using FramePtr = std::unique_ptr<AVFrame, FreeThroughAddress<av_frame_free>>;
using PacketPtr = std::unique_ptr<AVPacket, FreeThroughAddress<av_packet_free>>;
using ParametersPtr = std::unique_ptr<AVCodecParameters, FreeThroughAddress<avcodec_parameters_free>>;
using ParserPtr = std::unique_ptr<AVCodecParserContext, FreeDirectly<av_parser_close>>;
using ResamplerPtr = std::unique_ptr<SwrContext, FreeThroughAddress<swr_free>>;
using ScalerPtr = std::unique_ptr<SwsContext, FreeThroughAddress<sws_free_context>>;
using BitstreamFilterPtr = std::unique_ptr<AVBSFContext, FreeThroughAddress<av_bsf_free>>;

// The HRESULT that describes an AVERROR best.
HRESULT HResultFromAvError(int error) noexcept;

// Throws wil::ResultException when an FFmpeg call failed, and returns its result otherwise.
int ThrowIfAvFailed(int result);

FramePtr AllocateFrame();
PacketPtr AllocatePacket();

// A new reference to the data of an existing packet.
PacketPtr ClonePacket(const AVPacket& packet);

// Goes back to where a file was before.
class PlaceKeeper
{
public:
    explicit PlaceKeeper(AVIOContext* file) noexcept : m_file(file), m_place(avio_tell(file)) {}
    ~PlaceKeeper() { avio_seek(m_file, m_place, SEEK_SET); }
    PlaceKeeper(const PlaceKeeper&) = delete;
    PlaceKeeper& operator=(const PlaceKeeper&) = delete;

private:
    AVIOContext* m_file;
    int64_t m_place;
};

// swscale takes pictures without colour for full range, whatever they say. This gives those with limited range the
// colour grey, so that they are treated like all others. Returns null for a picture that does not need it.
FramePtr WithGreyChroma(const AVFrame& frame);

// Whether avcodec_flush_buffers() is not enough for a decoder to start anew. Then it has to be opened again.
bool RemembersAfterFlush(AVCodecID codec) noexcept;

// Sends the messages of FFmpeg to the LibreCodecs log instead of to stderr of the host process.
void RedirectFFmpegLog() noexcept;

} // namespace lc
