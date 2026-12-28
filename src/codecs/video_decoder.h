#pragma once

// Decodes compressed video with FFmpeg, on the GPU when possible and on the CPU otherwise.

#include "codecs/decoded_texture.h"
#include "codecs/packet_history.h"
#include "codecs/packet_reader.h"
#include "codecs/picture_times.h"

namespace lc
{

struct VideoDecoderOptions
{
    bool lowLatency = false;    // no frame threading: a frame comes out as soon as it can
    bool keyFramesOnly = false; // for thumbnails
    int threads = 0;            // 0: choose by codec and resolution

    int ThreadCountFor(AVCodecID codec, int width, int height, int available) const noexcept;
    bool operator==(const VideoDecoderOptions&) const = default;
};

class VideoDecoder
{
public:
    explicit VideoDecoder(StreamFormat format);
    ~VideoDecoder();

    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    // Selects the device for GPU decoding, or the CPU when it is null. Decoding restarts, so the next
    // frames appear at the next key frame. Large 4:2:2 or HEVC Main 12 films that the device cannot decode are left to
    // another graphics card of the computer if there is one that can, but their frames come out in system memory.
    void SetDevice(ID3D11Device* device);
    void SetOptions(const VideoDecoderOptions& options);

    // Leaves out so many of the pictures that no other refers to, from 0 for none to 1 for all, beginning with the next
    // packet. The others stay exact.
    void LeaveOut(double share) noexcept;

    // The colours of the pictures from now on.
    void SetPalette(const Palette& palette) { m_reader.SetPalette(palette); }

    // Decodes a sample. Damaged data is skipped, not reported.
    void Decode(IMFSample* sample);

    // Decodes a packet that holds exactly one frame.
    void Decode(const AVPacket& packet);

    // Announces the end of the stream: the frames still inside the decoder become available.
    void Drain();

    // Forgets everything decoded so far, before a seek.
    void Flush();

    // The next frame in presentation order, or null. The frame stays queued until Pop(). Its best_effort_timestamp
    // is when it is to be shown.
    const AVFrame* Front();
    void Pop();

    // True while frames may still come without further input.
    bool HasOutput();
    bool IsDraining() const noexcept { return m_draining; }

    bool UsesGpu() const noexcept { return m_context && m_gpu; }
    const char* DecoderName() const noexcept;

    // Opens the decoder with the headers of the container and reports what they say about the frames.
    // Members the headers do not tell keep the value given by the container.
    struct Description
    {
        int width = 0;
        int height = 0;
        AVPixelFormat pixelFormat = AV_PIX_FMT_NONE;
        AVRational pixelAspect{0, 1};
        AVRational frameRate{0, 1};
        ColorDescription color;
    };
    Description Describe();

private:
    void Open();
    void Close() noexcept;
    void Submit(const AVPacket* packet, std::optional<bool> decision = std::nullopt);
    bool Receive();
    bool MayBeLeftOut(const AVPacket& packet) noexcept;
    void NoteError(int error);
    void Crop(AVFrame& frame) const;
    bool BringOver(FramePtr& frame) noexcept;
    void ContinueElsewhere(const AVPacket& last, bool mayBeLeftOut);
    bool TakeAnotherCard();
    static AVPixelFormat ChooseFormat(AVCodecContext* context, const AVPixelFormat* formats);

    StreamFormat m_format;
    VideoDecoderOptions m_options;
    PacketReader m_reader;

    wil::com_ptr<ID3D11Device> m_device;
    BufferPtr m_deviceContext; // AVHWDeviceContext of m_device, or of another graphics card
    UINT m_nextCard = 0;       // the first one that has not been tried
    bool m_onOtherCard = false;
    TextureReader m_textures; // brings the pictures of another graphics card
    CodecContextPtr m_context;

    bool m_gpu = false;           // m_context decodes on the GPU
    bool m_gpuFailed = false;     // the GPU cannot decode this stream; stay on the CPU
    bool m_gpuOffered = false;    // FFmpeg knows how to decode this stream on a GPU
    bool m_gpuRejected = false;   // set by ChooseFormat during a call into FFmpeg
    bool m_driverRefused = false; // the driver has not taken a picture
    bool m_isKeyFrame = false;    // the packet that is being decoded
    int m_consecutiveErrors = 0;
    PacketHistory m_history; // for somebody else if the GPU turns out not to work

    double m_share = 0;            // of the pictures that no other refers to, to be left out
    double m_due = 0;              // reaches 1 with the packet whose turn it is
    bool m_hasUntimed = false;     // a picture that does not say when it is shown
    int m_highestLayer = -1;       // of HEVC, see temporal_layer.h; -1 until the headers have told
    bool m_isLateReported = false; // in the trace, since the beginning or the last jump

    std::deque<PacketPtr> m_packets; // scratch, empty between calls
    PictureTimes m_times;
    std::deque<FramePtr> m_frames;
    bool m_draining = false;
};

} // namespace lc
