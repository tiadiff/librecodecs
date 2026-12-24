#include "pch.h"

#include "codecs/audio_decoder.h"
#include "common/log.h"

namespace lc
{
namespace
{

// Codecs like TrueHD have frames of less than a millisecond. They are gathered into blocks of at least
// this length, so that the pipeline does not have to handle a thousand samples per second.
constexpr int kMinBlocksPerSecond = 100;

// Matroska rounds timestamps to milliseconds. Up to this difference the decoder counts samples instead
// of following the container, which would be audible as crackling.
constexpr int64_t kMaxDrift = 40 * kTicksPerSecond / 1000;

} // namespace

PcmFormat DescribePcm(const AVFrame& frame)
{
    PcmFormat format;
    format.sampleFormat = AV_SAMPLE_FMT_FLT;
    format.sampleRate = frame.sample_rate;
    format.channels = frame.ch_layout.nb_channels;
    // The first 18 channel positions have the same bits in FFmpeg and in WAVEFORMATEXTENSIBLE.
    constexpr uint64_t kWindowsChannels = 0x3ffff;
    if (frame.ch_layout.order == AV_CHANNEL_ORDER_NATIVE && (frame.ch_layout.u.mask & ~kWindowsChannels) == 0)
    {
        format.channelMask = static_cast<uint32_t>(frame.ch_layout.u.mask);
    }
    else
    {
        AVChannelLayout layout{};
        av_channel_layout_default(&layout, format.channels);
        if (layout.order == AV_CHANNEL_ORDER_NATIVE && (layout.u.mask & ~kWindowsChannels) == 0)
        {
            format.channelMask = static_cast<uint32_t>(layout.u.mask);
        }
        av_channel_layout_uninit(&layout);
    }
    return format;
}

AudioDecoder::AudioDecoder(StreamFormat format) : m_format(std::move(format)), m_reader(m_format)
{
    RedirectFFmpegLog();
    THROW_HR_IF(MF_E_INVALIDMEDIATYPE, m_format.codec->kind != MediaKind::Audio);
    Open();

    AVFrame described{};
    described.sample_rate = m_context->sample_rate > 0 ? m_context->sample_rate : m_format.sampleRate;
    described.ch_layout = m_context->ch_layout;
    m_native = DescribePcm(described);
    if (m_native.channels == 0)
    {
        m_native.channels = 2;
        m_native.channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    }
    if (m_native.sampleRate == 0)
    {
        m_native.sampleRate = 48000;
    }
    m_output = m_native;
}

void AudioDecoder::Open()
{
    const AVCodec* codec = avcodec_find_decoder(m_format.codec->avCodecId);
    THROW_HR_IF_NULL(MF_E_INVALIDMEDIATYPE, codec);
    CodecContextPtr context(avcodec_alloc_context3(codec));
    THROW_IF_NULL_ALLOC(context.get());
    ApplyStreamFormat(m_format, *context);
    context->thread_count = 1;
    ThrowIfAvFailed(avcodec_open2(context.get(), codec, nullptr));
    m_context = std::move(context);
    Log(LogLevel::Info, "opened %s for %s, %d Hz, %d channels", codec->name, m_format.codec->id, m_format.sampleRate,
        m_format.channels);
}

void AudioDecoder::SetOutput(const PcmFormat& format)
{
    if (m_output != format)
    {
        m_output = format;
        m_resampler.reset();
        m_block = {};
        m_blockFrames = 0;
        m_knownTime = m_nextTime;
        m_framesSince = 0;
    }
}

void AudioDecoder::Submit(const AVPacket* packet)
{
    int result = avcodec_send_packet(m_context.get(), packet);
    if (result == AVERROR(ENOMEM))
    {
        ThrowIfAvFailed(result);
    }
    for (int errors = 0; errors < 16;)
    {
        FramePtr frame = AllocateFrame();
        result = avcodec_receive_frame(m_context.get(), frame.get());
        if (result == 0)
        {
            if (frame->nb_samples > 0 && frame->ch_layout.nb_channels > 0 && frame->sample_rate > 0)
            {
                m_frames.push_back(std::move(frame));
            }
            continue;
        }
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
        {
            return;
        }
        ++errors;
    }
}

void AudioDecoder::Decode(IMFSample* sample)
{
    if (m_draining)
    {
        Flush();
    }
    m_reader.Read(sample, m_packets);
    const auto clear = wil::scope_exit([&] { m_packets.clear(); });
    for (const PacketPtr& packet : m_packets)
    {
        Submit(packet.get());
    }
}

void AudioDecoder::Drain()
{
    if (m_draining)
    {
        return;
    }
    m_reader.Finish(m_packets);
    const auto clear = wil::scope_exit([&] { m_packets.clear(); });
    for (const PacketPtr& packet : m_packets)
    {
        Submit(packet.get());
    }
    Submit(nullptr);
    m_draining = true;
}

void AudioDecoder::Flush()
{
    m_reader.Reset();
    m_frames.clear();
    m_block = {};
    m_blockFrames = 0;
    m_knownTime = AV_NOPTS_VALUE;
    m_framesSince = 0;
    m_nextTime = AV_NOPTS_VALUE;
    m_draining = false;
    if (RemembersAfterFlush(m_format.codec->avCodecId))
    {
        Open();
    }
    else
    {
        avcodec_flush_buffers(m_context.get());
    }
}

bool AudioDecoder::FormatChanged()
{
    if (m_frames.empty())
    {
        return false;
    }
    const PcmFormat actual = DescribePcm(*m_frames.front());
    if (actual == m_native)
    {
        return false;
    }
    m_native = actual;
    return true;
}

void AudioDecoder::ConfigureResampler(const AVFrame& frame)
{
    const PcmFormat input = DescribePcm(frame);
    const auto inputFormat = static_cast<AVSampleFormat>(frame.format);
    if (m_resampler && input == m_resamplerInput && inputFormat == m_resamplerInputFormat)
    {
        return;
    }

    AVChannelLayout outputLayout{};
    if (m_output.channelMask != 0 && av_popcount(m_output.channelMask) == m_output.channels)
    {
        ThrowIfAvFailed(av_channel_layout_from_mask(&outputLayout, m_output.channelMask));
    }
    else
    {
        av_channel_layout_default(&outputLayout, m_output.channels);
    }
    const auto uninit = wil::scope_exit([&] { av_channel_layout_uninit(&outputLayout); });

    SwrContext* resampler = nullptr;
    const int result = swr_alloc_set_opts2(&resampler, &outputLayout, m_output.sampleFormat, m_output.sampleRate,
                                           &frame.ch_layout, inputFormat, frame.sample_rate, 0, nullptr);
    m_resampler.reset(resampler);
    ThrowIfAvFailed(result);
    ThrowIfAvFailed(swr_init(m_resampler.get()));
    m_resamplerInput = input;
    m_resamplerInputFormat = inputFormat;
}

void AudioDecoder::Append(const AVFrame& frame)
{
    ConfigureResampler(frame);

    // Decide the time of the frame before its samples are counted.
    bool discontinuity = false;
    const int64_t announced = frame.best_effort_timestamp;
    if (announced != AV_NOPTS_VALUE && (m_nextTime == AV_NOPTS_VALUE || std::abs(announced - m_nextTime) > kMaxDrift))
    {
        discontinuity = true;
        m_knownTime = announced;
        m_framesSince = 0;
        m_nextTime = announced;
    }
    else if (m_nextTime == AV_NOPTS_VALUE)
    {
        m_knownTime = 0;
        m_nextTime = 0;
    }
    if (m_blockFrames == 0)
    {
        m_block.time = m_nextTime;
        m_block.discontinuity = discontinuity;
    }

    const int capacity = swr_get_out_samples(m_resampler.get(), frame.nb_samples);
    ThrowIfAvFailed(capacity);
    const size_t offset = m_block.data.size();
    const size_t frameBytes = m_output.BytesPerFrame();
    m_block.data.resize(offset + capacity * frameBytes);
    uint8_t* target = m_block.data.data() + offset;
    const int produced = ThrowIfAvFailed(swr_convert(
        m_resampler.get(), &target, capacity, const_cast<const uint8_t**>(frame.extended_data), frame.nb_samples));
    m_block.data.resize(offset + produced * frameBytes);
    m_blockFrames += produced;
    m_framesSince += produced;
    m_nextTime = m_knownTime + av_rescale(m_framesSince, kTicksPerSecond, m_output.sampleRate);
    m_block.duration = m_nextTime - m_block.time;
}

std::optional<AudioDecoder::Block> AudioDecoder::Read()
{
    while (!m_frames.empty() && DescribePcm(*m_frames.front()) == m_native)
    {
        const FramePtr frame = std::move(m_frames.front());
        m_frames.pop_front();
        Append(*frame);
        if (m_blockFrames >= m_output.sampleRate / kMinBlocksPerSecond)
        {
            break;
        }
    }

    const bool complete = m_blockFrames >= m_output.sampleRate / kMinBlocksPerSecond;
    const bool last = m_frames.empty() ? m_draining : m_blockFrames > 0; // the rest has another format
    if (m_blockFrames > 0 && (complete || last))
    {
        m_blockFrames = 0;
        return std::exchange(m_block, {});
    }
    if (m_draining && m_frames.empty())
    {
        Flush();
    }
    return std::nullopt;
}

} // namespace lc
