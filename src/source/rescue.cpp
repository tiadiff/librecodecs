#include "pch.h"

#include "source/rescue.h"
#include "codecs/codec_table.h"
#include "source/stream_type.h"
#include "source/subtitle_feed.h"

#include <set>

namespace lc
{
namespace
{

enum class Container
{
    Matroska,
    Mp4,             // and QuickTime
    TransportStream, // television, camcorders and Blu-ray Discs
    ProgramStream,   // DVDs
    Avi,
    Other,
};

// The source of Windows for Matroska files does not say what these are. So nobody finds a decoder for them, and some
// programs do not even see that there is a stream.
constexpr AVCodecID kNamelessInMatroska[] = {
    AV_CODEC_ID_FFV1, AV_CODEC_ID_PRORES,  AV_CODEC_ID_DNXHD,  AV_CODEC_ID_V210,   AV_CODEC_ID_RAWVIDEO,
    AV_CODEC_ID_SVQ1, AV_CODEC_ID_SVQ3,    AV_CODEC_ID_QTRLE,  AV_CODEC_ID_SMC,    AV_CODEC_ID_CINEPAK,
    AV_CODEC_ID_RV10, AV_CODEC_ID_RV20,    AV_CODEC_ID_RV30,   AV_CODEC_ID_RV40,   AV_CODEC_ID_THEORA,
    AV_CODEC_ID_TTA,  AV_CODEC_ID_WAVPACK, AV_CODEC_ID_MLP,    AV_CODEC_ID_COOK,   AV_CODEC_ID_SIPR,
    AV_CODEC_ID_RALF, AV_CODEC_ID_RA_144,  AV_CODEC_ID_RA_288, AV_CODEC_ID_ATRAC3,
};

// The same for MP4 and QuickTime files.
constexpr AVCodecID kNamelessInMp4[] = {
    AV_CODEC_ID_FFV1,   AV_CODEC_ID_UTVIDEO,   AV_CODEC_ID_HUFFYUV, AV_CODEC_ID_FFVHUFF,   AV_CODEC_ID_RAWVIDEO,
    AV_CODEC_ID_FLV1,   AV_CODEC_ID_MSVIDEO1,  AV_CODEC_ID_MSRLE,   AV_CODEC_ID_MSMPEG4V2, AV_CODEC_ID_MSMPEG4V3,
    AV_CODEC_ID_H261,   AV_CODEC_ID_THEORA,    AV_CODEC_ID_MP1,     AV_CODEC_ID_MP2,       AV_CODEC_ID_VORBIS,
    AV_CODEC_ID_GSM_MS, AV_CODEC_ID_ADPCM_SWF, AV_CODEC_ID_ILBC,    AV_CODEC_ID_MP4ALS,    AV_CODEC_ID_QDM2,
    AV_CODEC_ID_QDMC,
};

// The first versions of QuickTime counted sound in samples, also when it was compressed. The source of Windows takes
// that literally and delivers these byte by byte.
constexpr AVCodecID kCutUpInMp4[] = {AV_CODEC_ID_ADPCM_IMA_QT, AV_CODEC_ID_GSM, AV_CODEC_ID_QCELP};

// What the source of Windows for broadcasts leaves out, or takes for something else.
constexpr AVCodecID kMissingInTransportStreams[] = {
    AV_CODEC_ID_MPEG4, AV_CODEC_ID_VVC, AV_CODEC_ID_CAVS, AV_CODEC_ID_JPEG2000, AV_CODEC_ID_PCM_BLURAY,
};

template <size_t size>
bool Contains(const AVCodecID (&codecs)[size], AVCodecID codec) noexcept
{
    return std::ranges::find(codecs, codec) != std::end(codecs);
}

// Whether a stream has a well-known format, but of a kind that most decoders do not know. They refuse it or, what is
// worse, accept it and fail.
bool IsUnusualProfile(AVCodecID codec, int profile) noexcept
{
    switch (codec)
    {
    case AV_CODEC_ID_H264:
        return profile == 110 || profile == 122 || profile == 244 || profile == 44; // 10 bits, 4:2:2, 4:4:4
    case AV_CODEC_ID_HEVC:
        return profile > 3; // the first three have 4:2:0 and up to 10 bits
    case AV_CODEC_ID_AV1:
        return profile != 0;
    default:
        return false;
    }
}

// Every FLAC file begins with a block of 34 bytes, in which the number of bits comes after the rate and the channels.
// Those of the newest kind have 32.
bool HasMoreThan24Bits(std::span<const uint8_t> flacHeader) noexcept
{
    return flacHeader.size() >= 34 && ((flacHeader[12] & 1) << 4 | flacHeader[13] >> 4) + 1 > 24;
}

// The headers these have in files begin with a version and the profile.
int ProfileInHeaders(const AVCodecParameters& parameters) noexcept
{
    if (parameters.extradata_size < 2 || (parameters.extradata[0] & 0x7f) != 1)
    {
        return 0;
    }
    const uint8_t profile = parameters.extradata[1];
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_HEVC:
        return profile & 0x1f;
    case AV_CODEC_ID_AV1:
        return profile >> 5;
    default:
        return profile;
    }
}

bool FailsInWindows(const AVCodecParameters& parameters, Container container) noexcept
{
    const AVCodecID codec = parameters.codec_id;
    const uint32_t name = parameters.codec_tag;
    switch (container)
    {
    case Container::Matroska:
    {
        // Windows takes the samples of PCM for little-endian, and forgets that ALAC begins with the centre.
        const bool isBigEndian =
            codec == AV_CODEC_ID_PCM_S16BE || codec == AV_CODEC_ID_PCM_S24BE || codec == AV_CODEC_ID_PCM_S32BE;
        const bool isSurroundAlac = codec == AV_CODEC_ID_ALAC && parameters.ch_layout.nb_channels > 2;
        if (isBigEndian || isSurroundAlac || Contains(kNamelessInMatroska, codec))
        {
            return true;
        }
        break;
    }
    case Container::Mp4:
    {
        const bool isPcm = name == MKTAG('i', 'p', 'c', 'm') || name == MKTAG('f', 'p', 'c', 'm');
        const bool isJpeg = name == MKTAG('m', 'p', '4', 'v') && codec == AV_CODEC_ID_MJPEG;
        if (isPcm || isJpeg || Contains(kNamelessInMp4, codec) || Contains(kCutUpInMp4, codec))
        {
            return true;
        }
        break;
    }
    case Container::TransportStream:
        if (Contains(kMissingInTransportStreams, codec))
        {
            return true;
        }
        break;
    case Container::Avi:
        if (codec == AV_CODEC_ID_FLAC) // Windows does not find its frames, and waits for them forever
        {
            return true;
        }
        break;
    default:
        break;
    }
    switch (codec)
    {
    case AV_CODEC_ID_AAC:
        return IsUnusualAac(parameters);
    case AV_CODEC_ID_FLAC:
        return HasMoreThan24Bits({parameters.extradata, static_cast<size_t>(std::max(0, parameters.extradata_size))});
    default:
        return IsUnusualProfile(codec, ProfileInHeaders(parameters));
    }
}

// The headers do not tell everything. MP4 files have one name for MP3 and its predecessor MP2, which comes from
// television, but Windows only knows MP3 there. Only the pictures of MPEG-2 say how much chroma they have, and those
// of H.264 whether some are predicted from later ones. And in broadcasts the headers are in the stream, where they are
// repeated for those who have just switched on.
bool HasToBeRead(const AVCodecParameters& parameters, Container container) noexcept
{
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_MPEG2VIDEO:
        return true;
    case AV_CODEC_ID_MP3:
        return container == Container::Mp4;
    case AV_CODEC_ID_H264:
        return parameters.extradata_size == 0 || container == Container::Avi;
    case AV_CODEC_ID_HEVC:
    case AV_CODEC_ID_AAC:
        return parameters.extradata_size == 0;
    default:
        return false;
    }
}

// What follows the first start code with one of the wanted numbers. Empty when there is none, or it is cut off.
template <typename Predicate>
std::span<const uint8_t> FindUnit(std::span<const uint8_t> data, Predicate isWanted) noexcept
{
    constexpr size_t kNeeded = 4;
    for (size_t i = 0; i + 3 + kNeeded <= data.size(); ++i)
    {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && isWanted(data[i + 3]))
        {
            return data.subspan(i + 3);
        }
    }
    return {};
}

// Whether a picture of H.264 is predicted from later ones, too. The first slice of one begins with a bit that is set,
// and then says of what kind it is: 010 or 00111 in this case.
bool IsPredictedFromLater(std::span<const uint8_t> picture) noexcept
{
    const auto slice = FindUnit(picture, [](uint8_t unit) { return (unit & 0x1f) == 1; });
    return !slice.empty() && ((slice[1] & 0xf0) == 0xa0 || (slice[1] & 0xfc) == 0x9c);
}

// The same for the data of such a stream. Nothing when they do not tell yet.
std::optional<bool> FailsInWindows(AVCodecID codec, std::span<const uint8_t> data, Container container) noexcept
{
    switch (codec)
    {
    case AV_CODEC_ID_MP3:
    {
        constexpr int kLayer3 = 1; // the layers of MPEG audio are counted backwards
        return data.size() > 1 ? std::optional((data[1] >> 1 & 3) != kLayer3) : std::nullopt;
    }
    case AV_CODEC_ID_AAC:
        // Every frame begins with twelve bits that are set. The layout is three bits, 23 bits later.
        return data.size() > 3 && data[0] == 0xff && (data[1] & 0xf6) == 0xf0
                   ? std::optional(IsUnusualAacLayout((data[2] & 1) << 2 | data[3] >> 6))
                   : std::nullopt;
    case AV_CODEC_ID_H264:
    {
        const auto sequence = FindUnit(data, [](uint8_t unit) { return (unit & 0x1f) == 7; });
        const bool isUnusual = !sequence.empty() && IsUnusualProfile(codec, sequence[1]);
        if (container == Container::Avi && !isUnusual)
        {
            // AVI files do not say when their pictures are to be shown, and Windows takes the order in which they are
            // decoded for it.
            return IsPredictedFromLater(data) ? std::optional(true) : std::nullopt;
        }
        return sequence.empty() ? std::nullopt : std::optional(isUnusual);
    }
    case AV_CODEC_ID_HEVC:
    {
        const auto sequence = FindUnit(data, [](uint8_t unit) { return (unit >> 1 & 0x3f) == 33; });
        return sequence.empty() ? std::nullopt : std::optional(IsUnusualProfile(codec, sequence[3] & 0x1f));
    }
    case AV_CODEC_ID_MPEG2VIDEO:
    {
        if (FindUnit(data, [](uint8_t unit) { return unit == 0xb3; }).empty())
        {
            return std::nullopt;
        }
        // Four bits say what kind of extension it is, then there are eight for the profile, one for interlacing and
        // two for the chroma. MPEG-1 has no extensions.
        constexpr int k420 = 1;
        const auto extension = FindUnit(data, [](uint8_t unit) { return unit == 0xb5; });
        return !extension.empty() && extension[1] >> 4 == 1 && (extension[2] >> 1 & 3) != k420;
    }
    default:
        return false;
    }
}

Container ContainerOf(const AVFormatContext& context) noexcept
{
    const std::string_view name = context.iformat->name;
    return name.starts_with("matroska") ? Container::Matroska
           : name.starts_with("mov")    ? Container::Mp4
           : name == "mpegts"           ? Container::TransportStream
           : name == "mpeg"             ? Container::ProgramStream
           : name == "avi"              ? Container::Avi
                                        : Container::Other;
}

bool HasSideData(const AVCodecParameters& parameters, AVPacketSideDataType type) noexcept
{
    return av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, type) != nullptr;
}

// The sources of Windows leave out the text in MP4 files, which most programs for downloading and converting films put
// there, and that of web pages. This is no reason to take a file from them when they know something about it that we do
// not: how to look around in it, for example.
bool LosesSubtitles(std::span<AVStream* const> streams, Container container)
{
    const AVCodecID unknown = container == Container::Mp4        ? AV_CODEC_ID_MOV_TEXT
                              : container == Container::Matroska ? AV_CODEC_ID_WEBVTT
                                                                 : AV_CODEC_ID_NONE;
    bool hasVideo = false;
    bool hasSubtitles = false;
    for (const AVStream* stream : streams)
    {
        const AVCodecParameters& parameters = *stream->codecpar;
        const bool isVideo = parameters.codec_type == AVMEDIA_TYPE_VIDEO;
        const bool isPicture = (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
        const bool isPlayed = (isVideo && !isPicture) || parameters.codec_type == AVMEDIA_TYPE_AUDIO;
        const bool isKnown = FindCodec(parameters.codec_id) || av_get_bits_per_sample(parameters.codec_id) > 0;
        const bool isSpecial = HasSideData(parameters, AV_PKT_DATA_SPHERICAL) ||
                               HasSideData(parameters, AV_PKT_DATA_STEREO3D) ||
                               HasSideData(parameters, AV_PKT_DATA_DOVI_CONF);
        if (isPlayed && (!isKnown || isSpecial))
        {
            return false;
        }
        hasVideo |= isPlayed && isVideo;
        hasSubtitles |= unknown != AV_CODEC_ID_NONE && parameters.codec_id == unknown;
    }
    return hasVideo && hasSubtitles && SubtitleFeed::IsSupported();
}

} // namespace

bool NeedsRescue(InputStream& input, const wchar_t* url)
{
    const FormatContextPtr context = OpenContainer(input, url);
    const Container container = ContainerOf(*context);
    const auto streams = [&] { return std::span<AVStream*>(context->streams, context->nb_streams); };
    const bool isProtected = std::ranges::any_of(streams(), [](const AVStream* stream) {
        const uint32_t name = stream->codecpar->codec_tag;
        return name == MKTAG('e', 'n', 'c', 'v') || name == MKTAG('e', 'n', 'c', 'a');
    });
    if (isProtected)
    {
        return false;
    }

    if (std::ranges::any_of(streams(),
                            [&](const AVStream* stream) { return FailsInWindows(*stream->codecpar, container); }) ||
        LosesSubtitles(streams(), container))
    {
        return true;
    }

    std::set<int> judged;
    const auto hasToBeRead = [&](const AVStream* stream) {
        return !judged.contains(stream->index) && HasToBeRead(*stream->codecpar, container);
    };
    const auto isVideo = [](const AVStream* stream) { return stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO; };
    const PacketPtr packet = AllocatePacket();
    const int maxPackets = container == Container::Avi ? 100 : 300;
    for (int i = 0; i < maxPackets; ++i)
    {
        // The streams of a DVD only turn up while it is being read.
        const bool isWaiting = container == Container::ProgramStream && std::ranges::none_of(streams(), isVideo);
        if ((!isWaiting && std::ranges::none_of(streams(), hasToBeRead)) ||
            av_read_frame(context.get(), packet.get()) < 0)
        {
            break;
        }
        const auto unref = wil::scope_exit([&] { av_packet_unref(packet.get()); });
        const AVStream* stream = context->streams[packet->stream_index];
        if (!hasToBeRead(stream))
        {
            continue;
        }
        const auto fails =
            FailsInWindows(stream->codecpar->codec_id, {packet->data, static_cast<size_t>(packet->size)}, container);
        if (fails.value_or(false))
        {
            return true;
        }
        if (fails)
        {
            judged.insert(stream->index);
        }
    }
    return false;
}

} // namespace lc
