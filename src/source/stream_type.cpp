#include "pch.h"

#include "source/stream_type.h"
#include "codecs/color.h"
#include "common/guids.h"

#include <mmreg.h>

#include <cmath>

extern "C"
{
#include <libavutil/display.h>
}

namespace lc
{
namespace
{

std::span<const uint8_t> ExtradataOf(const AVCodecParameters& parameters) noexcept
{
    return {parameters.extradata, static_cast<size_t>(std::max(0, parameters.extradata_size))};
}

void SetBlob(IMFAttributes* attributes, const GUID& key, std::span<const uint8_t> data)
{
    if (!data.empty())
    {
        THROW_IF_FAILED(attributes->SetBlob(key, data.data(), static_cast<UINT32>(data.size())));
    }
}

uint32_t RotationOf(const AVCodecParameters& parameters)
{
    const AVPacketSideData* side =
        av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!side || side->size < 9 * sizeof(int32_t))
    {
        return 0;
    }
    // FFmpeg tells how far to turn the picture counterclockwise for display. Media Foundation tells how far
    // the stored picture is turned in that direction already, which is the opposite.
    const double angle = av_display_rotation_get(reinterpret_cast<const int32_t*>(side->data));
    if (std::isnan(angle))
    {
        return 0;
    }
    const long quarter = -std::lround(angle / 90.0);
    return static_cast<uint32_t>(((quarter % 4) + 4) % 4) * 90;
}

// The four-character code by which the raw video decoder recognises a pixel format.
uint32_t RawVideoTag(const AVCodecParameters& parameters) noexcept
{
    return parameters.codec_tag != 0 ? parameters.codec_tag
                                     : avcodec_pix_fmt_to_codec_tag(static_cast<AVPixelFormat>(parameters.format));
}

GUID VideoSubtype(const AVCodecParameters& parameters)
{
    switch (parameters.codec_id)
    {
    // Windows has decoders for these, or its own name for them.
    case AV_CODEC_ID_H264:
        return MFVideoFormat_H264;
    case AV_CODEC_ID_HEVC:
        return MFVideoFormat_HEVC;
    case AV_CODEC_ID_MPEG4:
        return MFVideoFormat_MP4V;
    case AV_CODEC_ID_MSMPEG4V3:
        return MFVideoFormat_MP43;
    case AV_CODEC_ID_MJPEG:
        return MFVideoFormat_MJPG;
    default:
        const Codec* codec = FindCodec(parameters.codec_id);
        return codec && codec->kind == MediaKind::Video ? PreferredSubtype(*codec) : GUID_NULL;
    }
}

wil::com_ptr<IMFMediaType> CreateVideoType(AVFormatContext& context, AVStream& stream,
                                           const AVCodecParameters& parameters)
{
    const GUID subtype = VideoSubtype(parameters);
    if (subtype == GUID_NULL || parameters.width <= 0 || parameters.height <= 0)
    {
        return nullptr;
    }
    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(MFCreateMediaType(&type));
    THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, subtype));
    THROW_IF_FAILED(MFSetAttributeSize(type.get(), MF_MT_FRAME_SIZE, parameters.width, parameters.height));

    const AVRational rate = av_guess_frame_rate(&context, &stream, nullptr);
    if (rate.num > 0 && rate.den > 0)
    {
        THROW_IF_FAILED(MFSetAttributeRatio(type.get(), MF_MT_FRAME_RATE, rate.num, rate.den));
    }
    const AVRational aspect = av_guess_sample_aspect_ratio(&context, &stream, nullptr);
    const bool aspectKnown = aspect.num > 0 && aspect.den > 0;
    THROW_IF_FAILED(MFSetAttributeRatio(type.get(), MF_MT_PIXEL_ASPECT_RATIO, aspectKnown ? aspect.num : 1,
                                        aspectKnown ? aspect.den : 1));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, parameters.field_order > AV_FIELD_PROGRESSIVE
                                                              ? MFVideoInterlace_MixedInterlaceOrProgressive
                                                              : MFVideoInterlace_Progressive));
    if (parameters.bit_rate > 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AVG_BITRATE,
                                        static_cast<UINT32>(std::min<int64_t>(parameters.bit_rate, UINT32_MAX))));
    }
    if (const uint32_t rotation = RotationOf(parameters))
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_VIDEO_ROTATION, rotation));
    }
    WriteColor(type.get(), {parameters.color_primaries, parameters.color_trc, parameters.color_space,
                            parameters.color_range, parameters.chroma_location});

    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_H264:
    case AV_CODEC_ID_HEVC:
    case AV_CODEC_ID_VVC:
    case AV_CODEC_ID_MPEG4:
    case AV_CODEC_ID_MPEG2VIDEO:
    case AV_CODEC_ID_MPEG1VIDEO:
        SetBlob(type.get(), MF_MT_MPEG_SEQUENCE_HEADER, ExtradataOf(parameters));
        break;
    case AV_CODEC_ID_AV1:
        break; // the headers are repeated in the stream
    default:
        SetBlob(type.get(), MF_MT_USER_DATA, ExtradataOf(parameters));
        break;
    }
    const uint32_t tag = parameters.codec_id == AV_CODEC_ID_RAWVIDEO ? RawVideoTag(parameters) : parameters.codec_tag;
    if (tag != 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_ORIGINAL_4CC, tag));
    }
    if (parameters.bits_per_coded_sample > 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MT_BITS_PER_CODED_SAMPLE, parameters.bits_per_coded_sample));
    }
    return type;
}

struct AudioDescription
{
    GUID subtype = GUID_NULL;
    std::vector<uint8_t> userData;
    int bitsPerSample = 0;
    int blockAlign = 0;
};

AudioDescription DescribeAudio(const AVCodecParameters& parameters)
{
    const auto extradata = ExtradataOf(parameters);
    AudioDescription description{
        .userData = {extradata.begin(), extradata.end()},
        .bitsPerSample = parameters.bits_per_coded_sample,
        .blockAlign = parameters.block_align,
    };
    const int channels = parameters.ch_layout.nb_channels;
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_PCM_U8:
    case AV_CODEC_ID_PCM_S16LE:
    case AV_CODEC_ID_PCM_S24LE:
    case AV_CODEC_ID_PCM_S32LE:
    case AV_CODEC_ID_PCM_F32LE:
        description.subtype = parameters.codec_id == AV_CODEC_ID_PCM_F32LE ? MFAudioFormat_Float : MFAudioFormat_PCM;
        description.bitsPerSample = av_get_bits_per_sample(parameters.codec_id);
        description.blockAlign = description.bitsPerSample / 8 * channels;
        description.userData.clear();
        break;

    case AV_CODEC_ID_AAC:
    {
        // HEAACWAVEINFO without its WAVEFORMATEX, followed by the AudioSpecificConfig. Streams without a
        // configuration carry ADTS headers.
        HEAACWAVEINFO info{};
        info.wPayloadType = extradata.empty() ? 1 : 0;
        info.wAudioProfileLevelIndication = 0xfe; // unspecified
        const auto* fields = reinterpret_cast<const uint8_t*>(&info) + sizeof(WAVEFORMATEX);
        description.userData.assign(fields, fields + sizeof(HEAACWAVEINFO) - sizeof(WAVEFORMATEX));
        description.userData.insert(description.userData.end(), extradata.begin(), extradata.end());
        description.subtype = MFAudioFormat_AAC;
        description.bitsPerSample = 16;
        description.blockAlign = 1;
        break;
    }

    case AV_CODEC_ID_MP3:
    {
        MPEGLAYER3WAVEFORMAT format{};
        format.wID = MPEGLAYER3_ID_MPEG;
        format.fdwFlags = MPEGLAYER3_FLAG_PADDING_OFF;
        format.nBlockSize = static_cast<WORD>(
            parameters.sample_rate > 0 ? std::min<int64_t>(144 * parameters.bit_rate / parameters.sample_rate, 0xffff)
                                       : 0);
        format.nFramesPerBlock = 1;
        const auto* fields = reinterpret_cast<const uint8_t*>(&format) + sizeof(WAVEFORMATEX);
        description.userData.assign(fields, fields + MPEGLAYER3_WFX_EXTRA_BYTES);
        description.subtype = MFAudioFormat_MP3;
        description.bitsPerSample = 0;
        description.blockAlign = 1;
        break;
    }

    case AV_CODEC_ID_VORBIS:
        description.subtype = MFAudioFormat_Vorbis;
        description.userData = XiphLacingToVorbisHeaders(extradata, channels, parameters.sample_rate);
        description.bitsPerSample = 32;
        break;

    case AV_CODEC_ID_OPUS:
        description.subtype = MFAudioFormat_Opus;
        description.bitsPerSample = 16;
        break;

    case AV_CODEC_ID_FLAC:
    case AV_CODEC_ID_ALAC:
        // The decoders of Windows expect headers in a layout of their own; ours takes them as they are.
        description.subtype = PrivateAudioFormat_Base;
        description.subtype.Data1 = static_cast<uint32_t>(parameters.codec_id);
        break;

    default:
        if (const Codec* codec = FindCodec(parameters.codec_id); codec && codec->kind == MediaKind::Audio)
        {
            description.subtype = PreferredSubtype(*codec);
        }
        break;
    }
    return description;
}

wil::com_ptr<IMFMediaType> CreateAudioType(const AVCodecParameters& parameters)
{
    const int channels = parameters.ch_layout.nb_channels;
    const AudioDescription description = DescribeAudio(parameters);
    if (description.subtype == GUID_NULL || channels <= 0 || parameters.sample_rate <= 0)
    {
        return nullptr;
    }
    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(MFCreateMediaType(&type));
    THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, description.subtype));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels));
    THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, parameters.sample_rate));
    if (description.bitsPerSample > 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, description.bitsPerSample));
    }
    if (description.blockAlign > 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, description.blockAlign));
    }
    const bool isPcm = description.subtype == MFAudioFormat_PCM || description.subtype == MFAudioFormat_Float;
    const int64_t bytesPerSecond =
        isPcm ? int64_t{description.blockAlign} * parameters.sample_rate : parameters.bit_rate / 8;
    if (bytesPerSecond > 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                                        static_cast<UINT32>(std::min<int64_t>(bytesPerSecond, UINT32_MAX))));
    }
    if (parameters.ch_layout.order == AV_CHANNEL_ORDER_NATIVE && parameters.ch_layout.u.mask < (1u << 18))
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, static_cast<UINT32>(parameters.ch_layout.u.mask)));
    }
    if (parameters.codec_id == AV_CODEC_ID_AAC)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, parameters.extradata_size > 0 ? 0 : 1));
    }
    if (parameters.codec_tag != 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_ORIGINAL_4CC, parameters.codec_tag));
    }
    SetBlob(type.get(), MF_MT_USER_DATA, description.userData);
    return type;
}

} // namespace

BitstreamFilterPtr CreateBitstreamFilter(const AVStream& stream)
{
    const AVCodecParameters& parameters = *stream.codecpar;
    const char* name = nullptr;
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_H264:
        name = "h264_mp4toannexb";
        break;
    case AV_CODEC_ID_HEVC:
        name = "hevc_mp4toannexb";
        break;
    case AV_CODEC_ID_VVC:
        name = "vvc_mp4toannexb";
        break;
    default:
        return nullptr;
    }
    // Headers with start codes begin with zeros, the configuration records of MP4 files do not.
    const auto extradata = ExtradataOf(parameters);
    if (extradata.size() < 4 || (extradata[0] == 0 && extradata[1] == 0))
    {
        return nullptr;
    }

    AVBSFContext* context = nullptr;
    ThrowIfAvFailed(av_bsf_alloc(av_bsf_get_by_name(name), &context));
    BitstreamFilterPtr filter(context);
    ThrowIfAvFailed(avcodec_parameters_copy(context->par_in, &parameters));
    context->time_base_in = stream.time_base;
    ThrowIfAvFailed(av_bsf_init(context));
    return filter;
}

wil::com_ptr<IMFMediaType> CreateStreamType(AVFormatContext& context, AVStream& stream,
                                            const AVCodecParameters& parameters)
{
    return parameters.codec_type == AVMEDIA_TYPE_VIDEO ? CreateVideoType(context, stream, parameters)
                                                       : CreateAudioType(parameters);
}

std::vector<uint8_t> XiphLacingToVorbisHeaders(std::span<const uint8_t> extradata, uint32_t channels,
                                               uint32_t sampleRate)
{
    if (extradata.empty() || extradata[0] != 2)
    {
        return {extradata.begin(), extradata.end()};
    }
    uint32_t sizes[3] = {};
    size_t position = 1;
    for (int i = 0; i < 2; ++i)
    {
        uint8_t byte = 0;
        do
        {
            if (position >= extradata.size())
            {
                return {};
            }
            byte = extradata[position++];
            sizes[i] += byte;
        } while (byte == 255);
    }
    const size_t available = extradata.size() - position;
    if (size_t{sizes[0]} + sizes[1] >= available)
    {
        return {};
    }
    sizes[2] = static_cast<uint32_t>(available - sizes[0] - sizes[1]);

    const uint32_t fields[6] = {channels, sampleRate, 32, sizes[0], sizes[1], sizes[2]};
    std::vector<uint8_t> result(sizeof(fields));
    memcpy(result.data(), fields, sizeof(fields));
    result.insert(result.end(), extradata.begin() + position, extradata.end());
    return result;
}

} // namespace lc
