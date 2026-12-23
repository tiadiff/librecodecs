#pragma once

// Decodes compressed audio with FFmpeg and converts it to interleaved samples.

#include "codecs/packet_reader.h"

namespace lc
{

struct PcmFormat
{
    AVSampleFormat sampleFormat = AV_SAMPLE_FMT_FLT; // interleaved
    int sampleRate = 0;
    int channels = 0;
    uint32_t channelMask = 0;

    int BytesPerFrame() const noexcept { return av_get_bytes_per_sample(sampleFormat) * channels; }
    bool operator==(const PcmFormat&) const = default;
};

class AudioDecoder
{
public:
    explicit AudioDecoder(StreamFormat format);

    void Decode(IMFSample* sample);
    void Drain();
    void Flush();

    // The format of the stream as far as it is known: from the container at first, then from the
    // decoded data. The sample format is always 32-bit float.
    PcmFormat NativeFormat() const noexcept { return m_native; }

    // Selects what Read() delivers. The channels are mixed and the samples converted as needed.
    void SetOutput(const PcmFormat& format);

    struct Block
    {
        std::vector<uint8_t> data;
        int64_t time = 0;
        int64_t duration = 0;
        bool discontinuity = false;
    };

    // True when the next frame has a format other than the one announced so far; NativeFormat() has the
    // new one and SetOutput() is expected before the next Read().
    bool FormatChanged();

    // The next block, or an empty one when more input is needed.
    std::optional<Block> Read();

    bool HasOutput() const noexcept { return !m_frames.empty() || m_draining; }
    bool IsDraining() const noexcept { return m_draining; }

private:
    void Submit(const AVPacket* packet);
    void Open();
    void ConfigureResampler(const AVFrame& frame);
    void Append(const AVFrame& frame);

    StreamFormat m_format;
    PacketReader m_reader;
    CodecContextPtr m_context;
    ResamplerPtr m_resampler;
    PcmFormat m_resamplerInput;
    AVSampleFormat m_resamplerInputFormat = AV_SAMPLE_FMT_NONE;

    PcmFormat m_native;
    PcmFormat m_output;
    std::deque<PacketPtr> m_packets; // scratch, empty between calls
    std::deque<FramePtr> m_frames;
    Block m_block; // being filled
    int m_blockFrames = 0;
    bool m_draining = false;

    // Times are counted in samples from the last one the container has told: rounding every frame would add up.
    int64_t m_knownTime = AV_NOPTS_VALUE;
    int64_t m_framesSince = 0;
    int64_t m_nextTime = AV_NOPTS_VALUE; // the sum of both
};

// The layout of a frame as a channel mask; unusual layouts are described by the default of their size.
PcmFormat DescribePcm(const AVFrame& frame);

} // namespace lc
