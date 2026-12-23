#include "pch.h"

#include "transforms/audio_transform.h"

namespace lc
{
namespace
{

wil::com_ptr<IMFMediaType> CreateType(const PcmFormat& format)
{
    const UINT32 bits = av_get_bytes_per_sample(format.sampleFormat) * 8;
    const UINT32 frameBytes = format.BytesPerFrame();
    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(MFCreateMediaType(&type));
    THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE,
                                  format.sampleFormat == AV_SAMPLE_FMT_FLT ? MFAudioFormat_Float : MFAudioFormat_PCM));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, bits));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, format.channels));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, format.sampleRate));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, frameBytes));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, frameBytes * format.sampleRate));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    if (format.channelMask != 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, format.channelMask));
    }
    return type;
}

} // namespace

AudioTransform::AudioTransform()
{
    THROW_IF_FAILED(Attributes()->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, TRUE));
}

std::vector<GUID> AudioTransform::InputSubtypes() const
{
    std::vector<GUID> guids;
    for (const Codec& codec : Codecs())
    {
        if (codec.kind == MediaKind::Audio)
        {
            for (const Subtype& subtype : SubtypesOf(codec))
            {
                guids.push_back(subtype.guid);
            }
        }
    }
    return guids;
}

DWORD AudioTransform::InputStreamFlags() const noexcept
{
    return 0;
}

DWORD AudioTransform::MaxOutputSize()
{
    // The samples are allocated by the decoder. This is a generous estimate for callers that ask anyway.
    const PcmFormat format = m_decoder ? m_decoder->NativeFormat() : PcmFormat{.sampleRate = 48000, .channels = 8};
    return static_cast<DWORD>(format.BytesPerFrame() * format.sampleRate);
}

void AudioTransform::BeginStream(IMFMediaType* type)
{
    m_decoder = std::make_unique<AudioDecoder>(ReadStreamFormat(type));
    m_block.reset();
    m_formatChanged = false;
}

void AudioTransform::EndStream()
{
    m_decoder.reset();
    m_block.reset();
    m_formatChanged = false;
}

std::vector<PcmFormat> AudioTransform::AvailableFormats() const
{
    PcmFormat format = m_decoder->NativeFormat();
    std::vector<PcmFormat> formats;
    const auto add = [&] {
        format.sampleFormat = AV_SAMPLE_FMT_FLT;
        formats.push_back(format);
        format.sampleFormat = AV_SAMPLE_FMT_S16;
        formats.push_back(format);
    };
    add();
    if (format.channels != 2)
    {
        // For callers that only handle stereo.
        format.channels = 2;
        format.channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        add();
    }
    return formats;
}

std::vector<wil::com_ptr<IMFMediaType>> AudioTransform::OutputTypes()
{
    std::vector<wil::com_ptr<IMFMediaType>> types;
    for (const PcmFormat& format : AvailableFormats())
    {
        types.push_back(CreateType(format));
    }
    return types;
}

void AudioTransform::SelectOutputType(size_t index, IMFMediaType*)
{
    m_decoder->SetOutput(AvailableFormats().at(index));
    m_block.reset();
}

void AudioTransform::Advance()
{
    if (m_block || m_formatChanged)
    {
        return;
    }
    m_formatChanged = m_decoder->FormatChanged();
    if (!m_formatChanged)
    {
        m_block = m_decoder->Read();
        // Reading may have reached data in a new format.
        m_formatChanged = !m_block && m_decoder->FormatChanged();
    }
}

void AudioTransform::Decode(IMFSample* sample)
{
    m_decoder->Decode(sample);
}

void AudioTransform::Drain()
{
    m_decoder->Drain();
}

void AudioTransform::Flush()
{
    m_decoder->Flush();
    m_block.reset();
    m_formatChanged = false;
}

bool AudioTransform::HasOutput()
{
    Advance();
    return m_block || m_formatChanged;
}

bool AudioTransform::FormatChanged()
{
    Advance();
    // A finished block still has the old format.
    return !m_block && std::exchange(m_formatChanged, false);
}

wil::com_ptr<IMFSample> AudioTransform::NextSample()
{
    Advance();
    if (!m_block)
    {
        return nullptr;
    }
    const AudioDecoder::Block block = *std::exchange(m_block, std::nullopt);

    const auto size = static_cast<DWORD>(block.data.size());
    wil::com_ptr<IMFMediaBuffer> buffer;
    THROW_IF_FAILED(MFCreateMemoryBuffer(size, &buffer));
    BYTE* target = nullptr;
    THROW_IF_FAILED(buffer->Lock(&target, nullptr, nullptr));
    memcpy(target, block.data.data(), size);
    THROW_IF_FAILED(buffer->Unlock());
    THROW_IF_FAILED(buffer->SetCurrentLength(size));

    wil::com_ptr<IMFSample> sample;
    THROW_IF_FAILED(MFCreateSample(&sample));
    THROW_IF_FAILED(sample->AddBuffer(buffer.get()));
    THROW_IF_FAILED(sample->SetSampleTime(block.time));
    THROW_IF_FAILED(sample->SetSampleDuration(block.duration));
    if (block.discontinuity)
    {
        THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE));
    }
    return sample;
}

} // namespace lc
