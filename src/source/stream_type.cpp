#include "pch.h"

#include "source/stream_type.h"
#include "codecs/color.h"
#include "codecs/dolby_vision.h"
#include "common/guids.h"

#include <mmreg.h>

#include <cmath>

extern "C"
{
#include <libavutil/display.h>
#include <libavutil/intreadwrite.h>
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

// MP4 and Matroska files may want less to be seen than there is in the pictures.
void SetAperture(IMFMediaType* type, const AVCodecParameters& parameters)
{
    const AVPacketSideData* side =
        av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, AV_PKT_DATA_FRAME_CROPPING);
    if (!side || side->size < 4 * sizeof(uint32_t))
    {
        return;
    }
    const auto edge = [&](int index) { return int64_t{AV_RL32(side->data + index * sizeof(uint32_t))}; };
    const int64_t top = edge(0);
    const int64_t left = edge(2);
    const int64_t width = parameters.width - left - edge(3);
    const int64_t height = parameters.height - top - edge(1);
    if (width > 0 && height > 0 && left <= SHRT_MAX && top <= SHRT_MAX)
    {
        const MFVideoArea area{.OffsetX = {.value = static_cast<short>(left)},
                               .OffsetY = {.value = static_cast<short>(top)},
                               .Area = {static_cast<LONG>(width), static_cast<LONG>(height)}};
        THROW_IF_FAILED(
            type->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<const UINT8*>(&area), sizeof(area)));
    }
}

// The four-character code by which the raw video decoder recognises a pixel format.
uint32_t RawVideoTag(const AVCodecParameters& parameters) noexcept
{
    return parameters.codec_tag != 0 ? parameters.codec_tag
                                     : avcodec_pix_fmt_to_codec_tag(static_cast<AVPixelFormat>(parameters.format));
}

bool Is420(const AVCodecParameters& parameters, int maximumDepth) noexcept
{
    const AVPixFmtDescriptor* format = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(parameters.format));
    return !format ||
           (format->log2_chroma_w == 1 && format->log2_chroma_h == 1 && format->comp[0].depth <= maximumDepth);
}

// Decoders of Windows and others are asked before ours if they know the name of a format. They accept every stream
// that has it, and when they fail, it is too late to ask another one. So only what they are known to decode well gets
// a name they know. That is of use for programs that pass a stream on as it is.
bool CanOthersDecode(const AVCodecParameters& parameters, bool isConverted) noexcept
{
    if (HasDolbyVisionColors(parameters))
    {
        return false; // they would not know what the colours mean
    }
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_H264:
        // They need the headers in the stream, which is only certain when the filter has put them there. The number of
        // the profile has more bits above, which say what a stream does not use. Beyond High there is lossless video.
        return isConverted && Is420(parameters, 8) && (parameters.profile & 0xff) <= AV_PROFILE_H264_HIGH;
    case AV_CODEC_ID_HEVC:
        return isConverted && Is420(parameters, 10) && parameters.profile <= AV_PROFILE_HEVC_MAIN_STILL_PICTURE;
    case AV_CODEC_ID_AV1:
    case AV_CODEC_ID_VP9:
        return Is420(parameters, 10);
    case AV_CODEC_ID_MPEG1VIDEO:
    case AV_CODEC_ID_MPEG2VIDEO:
    case AV_CODEC_ID_VP8:
        return Is420(parameters, 8);
    default:
        return false;
    }
}

GUID VideoSubtype(const AVCodecParameters& parameters, bool isConverted)
{
    const Codec* codec = FindCodec(parameters.codec_id);
    if (!codec || codec->kind != MediaKind::Video)
    {
        return GUID_NULL;
    }
    return CanOthersDecode(parameters, isConverted) ? PreferredSubtype(*codec) : SubtypesOf(*codec).back().guid;
}

// Whether a file only has pictures that follow each other. With other formats, the decoder tells which of them are
// shown later than others that come after them.
bool LacksPresentationTimes(const AVFormatContext& context) noexcept
{
    return (context.iformat->flags & AVFMT_NOTIMESTAMPS) != 0 || std::string_view(context.iformat->name) == "avi";
}

wil::com_ptr<IMFMediaType> CreateVideoType(AVFormatContext& context, AVStream& stream,
                                           const AVCodecParameters& parameters, bool isConverted)
{
    const GUID subtype = VideoSubtype(parameters, isConverted);
    if (subtype == GUID_NULL || parameters.width <= 0 || parameters.height <= 0)
    {
        return nullptr;
    }
    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(MFCreateMediaType(&type));
    THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, subtype));
    THROW_IF_FAILED(MFSetAttributeSize(type.get(), MF_MT_FRAME_SIZE, parameters.width, parameters.height));
    SetAperture(type.get(), parameters);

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
    if (parameters.codec_id == AV_CODEC_ID_HEVC && HasDolbyVisionColors(parameters))
    {
        THROW_IF_FAILED(type->SetString(MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE, kDolbyVisionProfile5));
    }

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
    if (parameters.video_delay > 0)
    {
        THROW_IF_FAILED(type->SetUINT32(MT_VIDEO_DELAY, parameters.video_delay));
    }
    if (parameters.codec_id == AV_CODEC_ID_AV2 && LacksPresentationTimes(context))
    {
        THROW_IF_FAILED(type->SetUINT32(MT_HAS_DECODING_TIMES, TRUE));
    }
    // Otherwise the decoder would only notice with the first picture that there are 10 bits, for example.
    if (const char* format = av_get_pix_fmt_name(static_cast<AVPixelFormat>(parameters.format)))
    {
        SetBlob(type.get(), MT_PIXEL_FORMAT, {reinterpret_cast<const uint8_t*>(format), strlen(format)});
    }
    return type;
}

// What the header of AAC says, which is called AudioSpecificConfig. Zero stands for what is not there.
struct AacHeader
{
    int kind = 0; // the audio object type
    int samplingRate = 0;
    int layout = 0;              // the number of an arrangement of loudspeakers
    bool hasShortFrames = false; // 960 samples instead of 1024, as in digital radio
};

constexpr int kAacLowComplexity = 2;
constexpr int kAacWithSbr = 5; // HE-AAC
constexpr int kAacWithParametricStereo = 29;
constexpr int kUnifiedSpeechAndAudio = 42; // xHE-AAC

AacHeader ReadAacHeader(std::span<const uint8_t> configuration) noexcept
{
    constexpr int kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    uint64_t bits = 0;
    for (size_t i = 0; i < sizeof(bits); ++i)
    {
        bits = bits << 8 | (i < configuration.size() ? configuration[i] : 0);
    }
    const auto take = [&](int count) {
        const uint64_t value = bits >> (64 - count);
        bits <<= count;
        return static_cast<int>(value);
    };
    const auto takeKind = [&] {
        const int kind = take(5);
        return kind == 31 ? 32 + take(6) : kind;
    };
    const auto takeRate = [&] {
        const int index = take(4);
        return index == 15 ? take(24) : index < static_cast<int>(std::size(kRates)) ? kRates[index] : 0;
    };
    AacHeader header{.kind = takeKind(), .samplingRate = takeRate(), .layout = take(4)};
    if (header.kind == kAacWithSbr || header.kind == kAacWithParametricStereo)
    {
        takeRate();
        takeKind(); // of what is below it
    }
    header.hasShortFrames = header.kind != kUnifiedSpeechAndAudio && take(1) != 0;
    return header;
}

// What the decoder of Windows gets from our source. It is asked before ours, so it has to be certain.
bool IsCommonAac(const AVCodecParameters& parameters) noexcept
{
    constexpr int kProfiles[] = {AV_PROFILE_UNKNOWN, AV_PROFILE_AAC_LOW, AV_PROFILE_AAC_HE, AV_PROFILE_AAC_HE_V2};
    return parameters.extradata_size > 0 && std::ranges::find(kProfiles, parameters.profile) != std::end(kProfiles) &&
           parameters.sample_rate <= 48000 && !IsUnusualAac(parameters);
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
        if (!IsCommonAac(parameters))
        {
            description.subtype = SubtypesOf(*FindCodec(parameters.codec_id)).back().guid;
            break;
        }
        // HEAACWAVEINFO without its WAVEFORMATEX, followed by the AudioSpecificConfig.
        HEAACWAVEINFO info{};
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
        if (parameters.codec_tag == MKTAG('m', 'p', '4', 'a'))
        {
            // In MP4 files this can also be MP2, which only our decoder takes.
            description.subtype = SubtypesOf(*FindCodec(parameters.codec_id)).back().guid;
            break;
        }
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

    // Programs know the names of these, and may want to pass them on to an amplifier.
    case AV_CODEC_ID_AC3:
    case AV_CODEC_ID_EAC3:
    case AV_CODEC_ID_TRUEHD:
    case AV_CODEC_ID_DTS:
        description.subtype = PreferredSubtype(*FindCodec(parameters.codec_id));
        break;

    default:
        // Decoders of others have wishes about headers and times that these streams do not fulfil.
        if (const Codec* codec = FindCodec(parameters.codec_id); codec && codec->kind == MediaKind::Audio)
        {
            description.subtype = SubtypesOf(*codec).back().guid;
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
    THROW_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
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
    // The AAC decoder of Windows finds this out itself, and does not work with four channels if it is told.
    const bool isForWindows = description.subtype == MFAudioFormat_AAC;
    if (!isForWindows && parameters.ch_layout.order == AV_CHANNEL_ORDER_NATIVE &&
        parameters.ch_layout.u.mask < (1u << 18))
    {
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, static_cast<UINT32>(parameters.ch_layout.u.mask)));
    }
    if (parameters.codec_id == AV_CODEC_ID_AAC)
    {
        const bool isAdts = parameters.extradata_size == 0; // every frame has a header instead
        THROW_IF_FAILED(type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, isAdts ? 1 : 0));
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
    // Headers with start codes begin with zeros, the configuration records of MP4 files with a version. One of the
    // first programs for H.264 has its own name in front of the start codes.
    const auto extradata = ExtradataOf(parameters);
    const bool isH264 = parameters.codec_id == AV_CODEC_ID_H264;
    if (extradata.size() < 4 || (extradata[0] == 0 && extradata[1] == 0) || (isH264 && extradata[0] != 1))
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

bool IsUnusualAacLayout(int layout) noexcept
{
    constexpr int kOwnDescription = 0;
    constexpr int kLargest = 6; // 5.1
    return layout == kOwnDescription || layout > kLargest;
}

bool IsUnusualAac(const AVCodecParameters& parameters) noexcept
{
    const auto configuration = ExtradataOf(parameters);
    if (configuration.empty())
    {
        return false; // nobody knows yet
    }
    constexpr int kKnown[] = {kAacLowComplexity, kAacWithSbr, kAacWithParametricStereo};
    const AacHeader header = ReadAacHeader(configuration);
    return header.kind != kUnifiedSpeechAndAudio && (std::ranges::find(kKnown, header.kind) == std::end(kKnown) ||
                                                     header.hasShortFrames || IsUnusualAacLayout(header.layout));
}

bool IsLocked(const AVStream& stream) noexcept
{
    const uint32_t name = stream.codecpar->codec_tag;
    return name == MKTAG('e', 'n', 'c', 'v') || name == MKTAG('e', 'n', 'c', 'a') ||
           av_dict_get(stream.metadata, "enc_key_id", nullptr, 0); // in WebM files
}

bool IsLocked(const AVFormatContext& context) noexcept
{
    const auto find = [&](const char* name) { return av_dict_get(context.metadata, name, nullptr, 0); };
    // Windows Media Center notes in every recording how much of it is protected, mostly nothing.
    const AVDictionaryEntry* share = find("WM/WMRVContentProtectedPercent");
    return find("ASF_Protection_Type") || find("encryption") || (share && std::string_view(share->value) != "0");
}

wil::com_ptr<IMFMediaType> CreateStreamType(AVFormatContext& context, AVStream& stream, const AVBSFContext* filter)
{
    if (IsLocked(stream))
    {
        return nullptr;
    }
    if (stream.codecpar->codec_id == AV_CODEC_ID_AAC && stream.codecpar->profile == AV_PROFILE_UNKNOWN)
    {
        // FFmpeg has not looked at the stream. In FLV files with surround sound, 44100 Hz are only its guess.
        if (const int rate = ReadAacHeader(ExtradataOf(*stream.codecpar)).samplingRate)
        {
            stream.codecpar->sample_rate = rate;
        }
    }
    const AVCodecParameters& parameters = filter ? *filter->par_out : *stream.codecpar;
    return parameters.codec_type == AVMEDIA_TYPE_VIDEO ? CreateVideoType(context, stream, parameters, filter != nullptr)
                                                       : CreateAudioType(parameters);
}

} // namespace lc
