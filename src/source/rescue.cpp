#include "pch.h"

#include "source/rescue.h"
#include "codecs/codec_table.h"
#include "codecs/dolby_vision.h"
#include "source/language.h"
#include "source/media_source.h"
#include "source/program_map.h"
#include "source/recording.h"
#include "source/stream_type.h"
#include "source/structure.h"
#include "source/timeline.h"
#include "subtitles/subtitle_feed.h"
#include "subtitles/subtitle_search.h"

#include <shlwapi.h>

#include <ranges>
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
    Wave,
    WindowsMedia,
    MediaCenter, // recordings of the program that Windows had for television
    Other,
};

struct File
{
    Container container = Container::Other;
    std::string_view brand;                    // which kind of MP4 file it says it is
    std::map<int, Announcement> announcements; // of the streams in a broadcast
    bool isShort = false;                      // too short for the source of Windows to find out what is in it
    bool isUnreadable = false;                 // for the source of Windows, because of the way it was made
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

// Every source of Windows takes numbers with 64 bits for twice as many with 32, except the one for QuickTime files.
constexpr AVCodecID kNoiseInWindows = AV_CODEC_ID_PCM_F64LE;

// The same for MP4 and QuickTime files.
constexpr AVCodecID kNamelessInMp4[] = {
    AV_CODEC_ID_FFV1, AV_CODEC_ID_RAWVIDEO, AV_CODEC_ID_MSMPEG4V3, AV_CODEC_ID_MP1,
    AV_CODEC_ID_MP2,  AV_CODEC_ID_VORBIS,   AV_CODEC_ID_GSM_MS,    AV_CODEC_ID_ADPCM_SWF,
    AV_CODEC_ID_ILBC, AV_CODEC_ID_MP4ALS,   AV_CODEC_ID_QDM2,      AV_CODEC_ID_QDMC,
};

// The first versions of QuickTime counted sound in samples, also when it was compressed. The source of Windows takes
// that literally and delivers these byte by byte.
constexpr AVCodecID kCutUpInMp4[] = {AV_CODEC_ID_ADPCM_IMA_QT, AV_CODEC_ID_GSM, AV_CODEC_ID_QCELP};

// The source of Windows refuses QuickTime files with these, although it knows them in MP4 files.
constexpr AVCodecID kRefusedInQuickTime[] = {AV_CODEC_ID_AC3, AV_CODEC_ID_EAC3, AV_CODEC_ID_DTS};

// The source of Windows for broadcasts only looks at streams that are announced with one of these types. In short files
// it takes the type at its word, as far as that is clear. In others it finds out what is there. But everything that
// could be the PCM of a Blu-ray Disc is PCM for it: with TrueHD, some programs play noise, and others nothing at all.
struct KnownType
{
    uint8_t type;
    AVCodecID codec;
    bool isClear;
};
constexpr KnownType kKnownInTransportStreams[] = {
    {0x01, AV_CODEC_ID_MPEG1VIDEO, true}, {0x01, AV_CODEC_ID_MPEG2VIDEO, true}, {0x02, AV_CODEC_ID_MPEG1VIDEO, true},
    {0x02, AV_CODEC_ID_MPEG2VIDEO, true}, {0x03, AV_CODEC_ID_MP1, true},        {0x03, AV_CODEC_ID_MP2, true},
    {0x03, AV_CODEC_ID_MP3, true},        {0x04, AV_CODEC_ID_MP1, true},        {0x04, AV_CODEC_ID_MP2, true},
    {0x04, AV_CODEC_ID_MP3, true},        {0x0f, AV_CODEC_ID_AAC, true},        {0x11, AV_CODEC_ID_AAC_LATM, true},
    {0x1b, AV_CODEC_ID_H264, true},       {0x24, AV_CODEC_ID_HEVC, true},       {0x81, AV_CODEC_ID_AC3, true},
    {0x82, AV_CODEC_ID_DTS, false},       {0x84, AV_CODEC_ID_EAC3, false},      {0x85, AV_CODEC_ID_DTS, false},
    {0x86, AV_CODEC_ID_DTS, false},       {0x87, AV_CODEC_ID_EAC3, true},       {0xa1, AV_CODEC_ID_EAC3, false},
    {0xa2, AV_CODEC_ID_DTS, false},
};

bool IsKnownToWindows(const Announcement& announcement, AVCodecID codec, bool isShort) noexcept
{
    constexpr uint8_t kPrivate = 0x06;
    if (announcement.type == kPrivate)
    {
        return announcement.isDolby && !isShort && (codec == AV_CODEC_ID_AC3 || codec == AV_CODEC_ID_EAC3);
    }
    return std::ranges::any_of(kKnownInTransportStreams, [&](const KnownType& known) {
        return known.type == announcement.type && known.codec == codec && (known.isClear || !isShort);
    });
}

// The only pictures its source for DVDs knows.
constexpr AVCodecID kPicturesInProgramStreams[] = {AV_CODEC_ID_MPEG1VIDEO, AV_CODEC_ID_MPEG2VIDEO};

template <typename T, size_t size>
bool Contains(const T (&all)[size], T wanted) noexcept
{
    return std::ranges::find(all, wanted) != std::end(all);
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

// Programs of Microsoft put one more byte in front of the headers of VC-1. FFmpeg does not, and without it the decoder
// of Windows refuses them.
bool HasBareVc1Headers(const AVCodecParameters& parameters) noexcept
{
    constexpr uint8_t kStart[] = {0, 0, 1};
    const std::span<const uint8_t> headers(parameters.extradata,
                                           static_cast<size_t>(std::max(0, parameters.extradata_size)));
    return parameters.codec_id == AV_CODEC_ID_VC1 && headers.size() > std::size(kStart) &&
           std::ranges::equal(headers.first(std::size(kStart)), kStart);
}

// The sources of Windows for these containers were not made for formats that hardly anybody has. That for AVI files
// does not see some at all, and stops at the wrong time with others. As nobody else decodes them either, nothing is
// lost.
bool IsRare(AVCodecID codec, Container container) noexcept
{
    const Codec* known = FindCodec(codec);
    return known && known->isRare &&
           (container == Container::Matroska || container == Container::Mp4 || container == Container::Avi);
}

// The names in MP4 and QuickTime files for which the source of Windows has another one, that of a format it knows.
constexpr uint32_t kWellKnownInMp4[] = {
    MKTAG('m', 'p', '4', 'v'), MKTAG('m', 'p', '4', 'a'), MKTAG('a', 'c', '-', '3'), MKTAG('e', 'c', '-', '3'),
    MKTAG('a', 'c', '-', '4'), MKTAG('a', 'l', 'a', 'c'), MKTAG('f', 'L', 'a', 'C'), MKTAG('O', 'p', 'u', 's'),
    MKTAG('m', 'l', 'p', 'a'), MKTAG('d', 't', 's', 'c'), MKTAG('d', 't', 's', 'h'), MKTAG('d', 't', 's', 'l'),
    MKTAG('d', 't', 's', 'e'), MKTAG('a', 'l', 'a', 'w'), MKTAG('u', 'l', 'a', 'w'), MKTAG('t', 'w', 'o', 's'),
    MKTAG('s', 'o', 'w', 't'), MKTAG('l', 'p', 'c', 'm'), MKTAG('i', 'n', '2', '4'), MKTAG('i', 'n', '3', '2'),
    MKTAG('f', 'l', '3', '2'), MKTAG('f', 'l', '6', '4'), MKTAG('r', 'a', 'w', ' '), MKTAG('N', 'O', 'N', 'E'),
};

// Uncompressed pictures in AVI files that Windows can show. Without a name, they are red, green and blue.
constexpr uint32_t kWellKnownPixels[] = {
    MKTAG('Y', 'U', 'Y', '2'), MKTAG('U', 'Y', 'V', 'Y'), MKTAG('Y', 'V', 'Y', 'U'), MKTAG('Y', 'V', '1', '2'),
    MKTAG('I', '4', '2', '0'), MKTAG('I', 'Y', 'U', 'V'), MKTAG('N', 'V', '1', '2'), MKTAG('A', 'Y', 'U', 'V'),
    MKTAG('Y', '2', '1', '0'), MKTAG('Y', '2', '1', '6'), MKTAG('Y', '4', '1', '0'), MKTAG('Y', '4', '1', '6'),
    MKTAG('v', '4', '1', '0'),
};

// Those that have one number for the colour of four pixels. If their lines are longer than the picture is wide, as
// after a multiple of four bytes, Windows does not notice.
constexpr uint32_t kSharedColors[] = {MKTAG('N', 'V', '1', '2'), MKTAG('Y', 'V', '1', '2'), MKTAG('I', '4', '2', '0'),
                                      MKTAG('I', 'Y', 'U', 'V')};

// How the sources of Windows call a format that they do not know.
GUID SubtypeOf(const AVCodecParameters& parameters, Container container) noexcept
{
    const bool isMp4 = container == Container::Mp4;
    const bool isVideo = parameters.codec_type == AVMEDIA_TYPE_VIDEO;
    GUID subtype = isMp4 ? MFMPEG4Format_Base : isVideo ? MFVideoFormat_Base : MFAudioFormat_Base;
    subtype.Data1 = isMp4 ? _byteswap_ulong(parameters.codec_tag) : parameters.codec_tag;
    return subtype;
}

// The sources of Windows for these containers hand the name of the format on as it is, unless they know it. There are
// some for which nobody would find a decoder, or the wrong one. If that happens to the sound of a film, most players
// do not show its pictures either.
bool HasUnknownName(const AVCodecParameters& parameters, Container container) noexcept
{
    const bool isVideo = parameters.codec_type == AVMEDIA_TYPE_VIDEO;
    const bool isMp4 = container == Container::Mp4;
    const uint32_t name = parameters.codec_tag;
    if (name == 0 || !FindCodec(parameters.codec_id) || (isMp4 && Contains(kWellKnownInMp4, name)))
    {
        return false;
    }
    if (parameters.codec_id == AV_CODEC_ID_RAWVIDEO)
    {
        return container == Container::Avi && !Contains(kWellKnownPixels, name);
    }
    const Subtype* known = FindSubtype(isVideo ? MediaKind::Video : MediaKind::Audio, SubtypeOf(parameters, container));
    // Flash took the name of H.263 for something else.
    return !known || (isMp4 && known->codec->avCodecId != parameters.codec_id);
}

// These have headers that a decoder needs before the first frame, and MP4 files have a place for them. If there are
// none, the source of Windows leaves the stream out, or does not say what it is. FFmpeg finds them in the stream.
bool LacksHeaders(const AVCodecParameters& parameters) noexcept
{
    constexpr AVCodecID kWithHeaders[] = {AV_CODEC_ID_H264, AV_CODEC_ID_HEVC, AV_CODEC_ID_MPEG4, AV_CODEC_ID_AAC};
    return Contains(kWithHeaders, parameters.codec_id) && parameters.extradata_size == 0;
}

// Cameras leave the headers of AVC-Intra out, because there are only a few kinds. FFmpeg knows them by heart.
bool IsAvcIntra(const AVCodecParameters& parameters) noexcept
{
    return parameters.codec_id == AV_CODEC_ID_H264 && (parameters.codec_tag & 0xffff) == MKTAG('a', 'i', 0, 0);
}

bool FailsInWindows(const AVStream& stream, const File& file) noexcept
{
    const AVCodecParameters& parameters = *stream.codecpar;
    const AVCodecID codec = parameters.codec_id;
    const uint32_t name = parameters.codec_tag;
    if (IsRare(codec, file.container))
    {
        return true;
    }
    switch (file.container)
    {
    case Container::Matroska:
    {
        // Windows takes the samples of PCM for little-endian, and forgets that ALAC begins with the centre.
        const bool isBigEndian =
            codec == AV_CODEC_ID_PCM_S16BE || codec == AV_CODEC_ID_PCM_S24BE || codec == AV_CODEC_ID_PCM_S32BE;
        const bool isSurroundAlac = codec == AV_CODEC_ID_ALAC && parameters.ch_layout.nb_channels > 2;
        if (isBigEndian || isSurroundAlac || HasBareVc1Headers(parameters) || Contains(kNamelessInMatroska, codec) ||
            codec == kNoiseInWindows || HasUnknownName(parameters, file.container))
        {
            return true;
        }
        break;
    }
    case Container::Mp4:
    {
        const bool isPcm = name == MKTAG('i', 'p', 'c', 'm') || name == MKTAG('f', 'p', 'c', 'm');
        // MPEG-4 lends its name to others.
        const bool isPicture =
            name == MKTAG('m', 'p', '4', 'v') &&
            (codec == AV_CODEC_ID_MJPEG || codec == AV_CODEC_ID_JPEG2000 || codec == AV_CODEC_ID_PNG);
        // Windows does not see ALAC when more is said about it than Apple does. Everything that comes from FFmpeg also
        // has the bit rate there, unless it is for the programs of Apple.
        const bool isQuickTime = file.brand == "qt  ";
        const bool isVerboseAlac = codec == AV_CODEC_ID_ALAC && !isQuickTime && !file.brand.starts_with("M4");
        if (isPcm || isPicture || isVerboseAlac || Contains(kNamelessInMp4, codec) || Contains(kCutUpInMp4, codec) ||
            (isQuickTime && Contains(kRefusedInQuickTime, codec)) || LacksHeaders(parameters) ||
            IsAvcIntra(parameters) || HasUnknownName(parameters, file.container))
        {
            return true;
        }
        break;
    }
    case Container::TransportStream:
    {
        const auto found = file.announcements.find(stream.id);
        if (found == file.announcements.end() || !FindCodec(codec))
        {
            break;
        }
        // The second eye of stereoscopic films and what discs add for Dolby Vision are of no use alone.
        constexpr uint8_t kSecondEye = 0x20;
        const Announcement& announcement = found->second;
        const bool isAddition = announcement.type == kSecondEye || IsSecondDolbyVisionLayer(parameters);
        if (!isAddition && !IsKnownToWindows(announcement, codec, file.isShort))
        {
            return true;
        }
        break;
    }
    case Container::ProgramStream:
        if (parameters.codec_type == AVMEDIA_TYPE_VIDEO && codec != AV_CODEC_ID_NONE &&
            !Contains(kPicturesInProgramStreams, codec))
        {
            return true;
        }
        break;
    case Container::Avi:
    {
        // Windows does not find the frames of FLAC, and waits for them forever. Uncompressed pictures begin a new line
        // after a multiple of four bytes, which its converters forget sometimes.
        const bool isCrooked = codec == AV_CODEC_ID_RAWVIDEO && name == 0 && parameters.bits_per_coded_sample == 24 &&
                               parameters.width % 4 != 0;
        if (codec == AV_CODEC_ID_FLAC || codec == kNoiseInWindows || isCrooked || HasBareVc1Headers(parameters) ||
            HasUnknownName(parameters, file.container))
        {
            return true;
        }
        break;
    }
    default:
        break;
    }
    switch (codec)
    {
    case AV_CODEC_ID_AAC:
        return IsUnusualAac(parameters);
    case AV_CODEC_ID_FLAC:
        return HasMoreThan24Bits({parameters.extradata, static_cast<size_t>(std::max(0, parameters.extradata_size))});
    case AV_CODEC_ID_AMR_WB:
        // The source of Windows for the recordings of phones accepts these, and fails at the first sound. It only
        // knows the older kind.
        return file.container == Container::Other;
    default:
        return IsUnusualProfile(codec, ProfileInHeaders(parameters));
    }
}

// The headers do not tell everything. MP4 files and broadcasts have one name for MP3 and its predecessor MP2. Windows
// always takes it for MP3 in the first, and in short ones of the others for MP2. Only the pictures of MPEG-2 say how
// much chroma they have, those of H.264 whether some are predicted from later ones, and those of Motion JPEG of what
// kind they are. And in broadcasts the headers are in the stream, where they are repeated for those who have just
// switched on.
bool HasToBeRead(const AVCodecParameters& parameters, const File& file) noexcept
{
    const bool isMp4 = file.container == Container::Mp4;
    const bool isBroadcast = file.container == Container::TransportStream;
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_MPEG2VIDEO:
        return true;
    case AV_CODEC_ID_MJPEG:
        return isMp4 || file.container == Container::Avi || file.container == Container::Matroska;
    case AV_CODEC_ID_RAWVIDEO:
        return file.container == Container::Avi && Contains(kSharedColors, uint32_t{parameters.codec_tag});
    case AV_CODEC_ID_MP1:
    case AV_CODEC_ID_MP2:
        return isBroadcast && !file.isShort;
    case AV_CODEC_ID_MP3:
        return isMp4 || isBroadcast;
    case AV_CODEC_ID_H264:
        return parameters.extradata_size == 0 || file.container == Container::Avi;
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

// The source of Windows takes everything in the private streams of a broadcast for Dolby Digital, also AAC.
bool IsPrivateAac(const AVCodecParameters& parameters, const AVPacket& packet) noexcept
{
    constexpr uint8_t kPrivateStream = 0xbd;
    const uint8_t* stream = av_packet_get_side_data(&packet, AV_PKT_DATA_MPEGTS_STREAM_ID, nullptr);
    return parameters.codec_id == AV_CODEC_ID_AAC && stream && *stream == kPrivateStream;
}

// Whether the decoder of Windows cannot do anything with a picture of Motion JPEG. It does not know those that come
// into view little by little, as on web pages, those without colours, and those in the four of a printer. If there are
// two fields in a picture, one after the other, it only shows the first. Nothing when this is not the beginning of a
// picture.
std::optional<bool> IsUnusualJpeg(std::span<const uint8_t> picture, int height) noexcept
{
    constexpr uint8_t kMark = 0xff;
    constexpr uint8_t kOtherTables[] = {0xc4, 0xc8, 0xcc};
    constexpr size_t kNeeded = 17; // up to the third component
    for (size_t i = 2; i + kNeeded <= picture.size();)
    {
        const uint8_t kind = picture[i + 1];
        if (picture[i] != kMark || kind == kMark)
        {
            ++i; // something is in between
            continue;
        }
        if (kind < 0xc0 || kind > 0xcf || Contains(kOtherTables, kind))
        {
            const bool isAlone = kind == 0 || kind == 1 || (kind >= 0xd0 && kind <= 0xd9);
            i += isAlone ? 2 : size_t{2} + (picture[i + 2] << 8 | picture[i + 3]);
            continue;
        }
        const auto frame = picture.subspan(i + 4);
        const int lines = frame[1] << 8 | frame[2];
        const int components = frame[5];
        const bool isSequential = kind <= 0xc1 && frame[0] == 8;
        const bool isRgb = components == 3 && frame[6] == 'R' && frame[9] == 'G' && frame[12] == 'B';
        return !isSequential || isRgb || components != 3 || lines * 3 / 2 < height;
    }
    return std::nullopt;
}

// The same for the data of such a stream. Nothing when they do not tell yet.
std::optional<bool> FailsInWindows(const AVCodecParameters& parameters, std::span<const uint8_t> data,
                                   const File& file) noexcept
{
    const AVCodecID codec = parameters.codec_id;
    const bool isBroadcast = file.container == Container::TransportStream;
    switch (codec)
    {
    case AV_CODEC_ID_MP1:
    case AV_CODEC_ID_MP2:
    case AV_CODEC_ID_MP3:
    {
        // Every frame begins with eleven bits that are set. The layers are counted backwards.
        const bool isFrame = data.size() >= 2 && data[0] == 0xff && (data[1] & 0xe0) == 0xe0;
        if (isBroadcast && !file.isShort)
        {
            // In a recording that begins with half a frame, Windows may take MP2 for MP3, and is silent.
            return !isFrame;
        }
        if (!isFrame)
        {
            return std::nullopt;
        }
        const bool isLayer3 = (data[1] >> 1 & 3) == 1;
        return isLayer3 == isBroadcast;
    }
    case AV_CODEC_ID_MJPEG:
        return IsUnusualJpeg(data, parameters.height);
    case AV_CODEC_ID_RAWVIDEO:
    {
        const int size = av_image_get_buffer_size(AV_PIX_FMT_YUV420P, parameters.width, parameters.height, 1);
        return size > 0 && data.size() != static_cast<size_t>(size);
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
        if (file.container == Container::Avi && !isUnusual)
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

// The older kind is a Windows Media file, and only the name of its pictures is different.
bool IsFromMediaCenter(const AVFormatContext& context) noexcept
{
    const std::string_view name = context.iformat->name;
    const auto isRecorded = [](const AVStream* stream) {
        return stream->codecpar->codec_tag == MKTAG('D', 'V', 'R', ' ');
    };
    return name == "wtv" ||
           (name == "asf" && std::ranges::any_of(std::span(context.streams, context.nb_streams), isRecorded));
}

File Describe(const AVFormatContext& context, bool isSlow)
{
    const std::string_view name = context.iformat->name;
    const AVDictionaryEntry* brand = av_dict_get(context.metadata, "major_brand", nullptr, 0);
    File file{
        .container = name.starts_with("matroska") ? Container::Matroska
                     : name.starts_with("mov")    ? Container::Mp4
                     : name == "mpegts"           ? Container::TransportStream
                     : name == "mpeg"             ? Container::ProgramStream
                     : name == "avi"              ? Container::Avi
                     : name == "wav"              ? Container::Wave
                     : IsFromMediaCenter(context) ? Container::MediaCenter
                     : name == "asf"              ? Container::WindowsMedia
                                                  : Container::Other,
        .brand = brand ? brand->value : std::string_view(),
    };
    switch (file.container)
    {
    case Container::Matroska:
        file.isUnreadable = IsUnusualMatroska(context);
        break;
    case Container::Mp4:
        file.isUnreadable = IsUnusualMp4(context);
        break;
    case Container::TransportStream:
    {
        // Some receivers leave out the tables, and Windows refuses the file. Or they leave out the clock, and it plays
        // nothing.
        file.announcements = ReadAnnouncements(context);
        const TableChanges changes = isSlow ? TableChanges{} : FindTableChanges(context);
        file.isUnreadable = file.announcements.empty() || !HasClock(context) || IsUnusualBroadcast(context) ||
                            changes.hasOtherPrograms || changes.pictures > 0;
        break;
    }
    case Container::ProgramStream:
        file.isUnreadable = IsUnusualDvd(context, isSlow);
        break;
    case Container::Avi:
        file.isUnreadable = IsUnusualAvi(context, isSlow);
        break;
    case Container::Wave:
        file.isUnreadable = IsUnusualWave(context);
        break;
    case Container::MediaCenter:
        // The program is gone. What it has left in Windows does not open recordings that were interrupted, and does not
        // find the pictures in some of the others.
        file.isUnreadable = true;
        break;
    case Container::WindowsMedia:
    case Container::Other:
        break;
    }
    // How far the sources of Windows read to find out what there is. That for broadcasts needs all of it.
    constexpr int64_t kSearchedInBroadcasts = 257 * 1024;
    constexpr int64_t kSearchedOnDvds = 3 * 1024 * 1024;
    const int64_t size = avio_size(context.pb);
    file.isShort = size >= 0 && ((file.container == Container::TransportStream && size < kSearchedInBroadcasts) ||
                                 (file.container == Container::ProgramStream && size < kSearchedOnDvds));
    return file;
}

// Whether the source of Windows that is responsible for a name can read this kind of file.
bool FitsName(const AVInputFormat& format, Container container, const wchar_t* url) noexcept
{
    const wchar_t* extension = url ? PathFindExtensionW(url) : L"";
    const auto isOneOf = [&](std::initializer_list<const wchar_t*> names) {
        return std::ranges::any_of(names, [&](const wchar_t* name) { return _wcsicmp(name, extension) == 0; });
    };
    if (isOneOf({L".mp4", L".m4v", L".m4a", L".mov", L".3gp", L".3gpp", L".3g2", L".3gp2"}))
    {
        return container == Container::Mp4;
    }
    if (isOneOf({L".mkv", L".mk3d", L".mka", L".webm"}))
    {
        return container == Container::Matroska;
    }
    if (isOneOf({L".avi"}))
    {
        return container == Container::Avi;
    }
    if (isOneOf({L".ts", L".m2ts", L".mts", L".m2t", L".tod", L".mpg", L".mpeg", L".vob", L".mod"}))
    {
        return container == Container::TransportStream || container == Container::ProgramStream;
    }
    if (isOneOf({L".wmv", L".asf", L".wma"}))
    {
        return container == Container::WindowsMedia;
    }
    if (isOneOf({L".wtv", L".dvr-ms"}))
    {
        return container == Container::MediaCenter;
    }
    if (isOneOf({L".wav"}))
    {
        return container == Container::Wave;
    }
    if (isOneOf({L".aac", L".adts"}))
    {
        return std::string_view(format.name) == "aac";
    }
    if (isOneOf({L".amr"}))
    {
        return std::string_view(format.name) == "amr";
    }
    return !isOneOf({L".flac"}) || std::string_view(format.name) == "flac";
}

bool HasSideData(const AVCodecParameters& parameters, AVPacketSideDataType type) noexcept
{
    return av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, type) != nullptr;
}

bool IsPlayed(const AVStream& stream) noexcept
{
    const bool isPicture = (stream.disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
    return (stream.codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !isPicture) ||
           stream.codecpar->codec_type == AVMEDIA_TYPE_AUDIO;
}

// Some files are not taken from Windows if it knows something about them that we do not: how to look around in a film,
// for example.
bool DoesWindowsKnowMore(std::span<AVStream* const> streams) noexcept
{
    return std::ranges::any_of(streams, [](const AVStream* stream) {
        const AVCodecParameters& parameters = *stream->codecpar;
        const bool isKnown = FindCodec(parameters.codec_id) || av_get_bits_per_sample(parameters.codec_id) > 0;
        const bool isSpecial = HasSideData(parameters, AV_PKT_DATA_SPHERICAL) ||
                               HasSideData(parameters, AV_PKT_DATA_STEREO3D) ||
                               HasSideData(parameters, AV_PKT_DATA_DOVI_CONF);
        return IsPlayed(*stream) && (!isKnown || isSpecial);
    });
}

// The sources of Windows leave out the text in MP4 files, which most programs for downloading and converting films put
// there, that of web pages, and all subtitles of broadcasts and discs.
bool IsLeftOut(AVCodecID codec, Container container) noexcept
{
    switch (codec)
    {
    case AV_CODEC_ID_MOV_TEXT:
        return container == Container::Mp4;
    case AV_CODEC_ID_WEBVTT:
        return container == Container::Matroska;
    case AV_CODEC_ID_HDMV_PGS_SUBTITLE:
    case AV_CODEC_ID_DVB_TELETEXT:
        return container == Container::TransportStream;
    case AV_CODEC_ID_DVB_SUBTITLE:
        return container == Container::TransportStream || container == Container::Matroska;
    default:
        return false;
    }
}

bool LosesSubtitles(const AVFormatContext& context, std::span<AVStream* const> streams, Container container)
{
    const bool hasVideo = std::ranges::any_of(streams, [](const AVStream* stream) {
        return IsPlayed(*stream) && stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO;
    });
    if (!hasVideo || DoesWindowsKnowMore(streams) || !SubtitleFeed::IsSupported())
    {
        return false;
    }
    if (container == Container::ProgramStream)
    {
        return !SearchDvdSubtitles(context).empty();
    }
    return std::ranges::any_of(streams, [&](const AVStream* stream) {
        const AVCodecID codec = stream->codecpar->codec_id;
        return IsLeftOut(codec, container) &&
               (!ReadLanguages(*stream, SIZE{}).empty() ||
                (codec == AV_CODEC_ID_DVB_TELETEXT && !SearchTeletext(context, *stream).empty()));
    });
}

// Whether somebody else has installed a decoder for a format.
bool HasDecoder(const AVCodecParameters& parameters, Container container)
{
    const bool isVideo = parameters.codec_type == AVMEDIA_TYPE_VIDEO;
    const MFT_REGISTER_TYPE_INFO input{isVideo ? MFMediaType_Video : MFMediaType_Audio,
                                       SubtypeOf(parameters, container)};
    wil::unique_cotaskmem_array_ptr<wil::com_ptr<IMFActivate>> decoders;
    const HRESULT result =
        MFTEnumEx(isVideo ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER, MFT_ENUM_FLAG_ALL, &input, nullptr,
                  decoders.put(), decoders.size_address<UINT32>());
    return SUCCEEDED(result) && !decoders.empty();
}

// Players show nothing at all of a film whose sound nobody can decode, and the other way round. With several sounds,
// Windows takes one that it knows, and leaves out what has no name in a Matroska file.
bool HasOnlyUnknown(std::span<AVStream* const> streams, Container container)
{
    if (container != Container::Avi && container != Container::Mp4 && container != Container::WindowsMedia)
    {
        return false;
    }
    bool isSomethingKnown = false;
    bool isSomethingUnknown = false;
    for (const AVMediaType kind : {AVMEDIA_TYPE_VIDEO, AVMEDIA_TYPE_AUDIO})
    {
        const auto isOfKind = [&](const AVStream* stream) {
            return IsPlayed(*stream) && stream->codecpar->codec_type == kind;
        };
        const auto isKnown = [&](const AVStream* stream) {
            const AVCodecParameters& parameters = *stream->codecpar;
            return isOfKind(stream) &&
                   (FindCodec(parameters.codec_id) || av_get_bits_per_sample(parameters.codec_id) > 0 ||
                    HasDecoder(parameters, container));
        };
        const bool hasKnown = std::ranges::any_of(streams, isKnown);
        isSomethingKnown = isSomethingKnown || hasKnown;
        isSomethingUnknown = isSomethingUnknown || (!hasKnown && std::ranges::any_of(streams, isOfKind));
    }
    return isSomethingKnown && isSomethingUnknown;
}

// How many bits a sound has in a second. The headers of uncompressed sound do not say it. Zero if nobody knows.
int64_t RateOf(const AVCodecParameters& sound) noexcept
{
    const int64_t bits = av_get_bits_per_sample(sound.codec_id);
    return bits > 0 ? bits * sound.sample_rate * sound.ch_layout.nb_channels : sound.bit_rate;
}

// Files in several languages say which one is meant for most people, and people have told Windows which ones they
// understand. Its sources do not look at that. Most play the first sound, and the one for MP4 files that with the most
// data, or the last of those with as much. In the recordings of large cameras, nothing was connected to that one.
bool PlaysAnotherSound(std::span<AVStream* const> streams, Container container)
{
    std::vector<const AVCodecParameters*> sounds;
    std::vector<Demuxer::Stream> descriptions;
    for (const AVStream* stream : streams)
    {
        if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
        {
            sounds.push_back(stream->codecpar);
            descriptions.push_back(Demuxer::Describe(*stream));
        }
    }
    if (sounds.size() < 2 || DoesWindowsKnowMore(streams))
    {
        return false;
    }
    const size_t best = DefaultStream(descriptions, MediaKind::Audio, PreferredLanguages()).value_or(0);
    if (container != Container::Mp4)
    {
        return best > 0 && (container == Container::Matroska || container == Container::TransportStream);
    }
    const auto maybeWins = [&](size_t i) {
        const bool isSimilar = sounds[i]->codec_id == sounds[best]->codec_id &&
                               sounds[i]->ch_layout.nb_channels == sounds[best]->ch_layout.nb_channels;
        const bool isTranslated = descriptions[i].language != descriptions[best].language;
        const int64_t rate = RateOf(*sounds[i]);
        const bool hasEnough = rate == 0 || rate * 10 > RateOf(*sounds[best]) * 9; // its numbers may be a bit different
        return i != best && hasEnough && (isSimilar || isTranslated); // others may be for better amplifiers
    };
    return std::ranges::any_of(std::views::iota(size_t{0}, sounds.size()), maybeWins);
}

// Recordings that nobody has finished. Windows shows them without a length, or with a wrong one, and then nobody can
// jump to a place in them.
bool HasWrongLength(const AVFormatContext& context, const File& file)
{
    switch (file.container)
    {
    case Container::Mp4:
        return HasFragments(context);
    case Container::Matroska:
        return ClusterFinder::Create(context).has_value();
    case Container::WindowsMedia:
        return WasLive(context);
    default:
        return std::string_view(context.iformat->name) == "flac" && context.nb_streams > 0 &&
               context.streams[0]->duration == AV_NOPTS_VALUE;
    }
}

// What was cut out of a film, or recorded from a station, may have the times it had there. Some sources of Windows hand
// them on, and players show nothing until then, also if that takes days.
bool StartsLate(const AVPacket& first, const AVStream& stream) noexcept
{
    constexpr int64_t kPatience = 2; // seconds
    const int64_t time = first.pts != AV_NOPTS_VALUE ? first.pts : first.dts;
    return time != AV_NOPTS_VALUE && av_compare_ts(time, stream.time_base, kPatience, {1, 1}) > 0;
}

} // namespace

bool NeedsRescue(InputStream& input, const wchar_t* url, bool onlyName)
{
    const FormatContextPtr context = OpenContainer(input, url);
    const File file = Describe(*context, input.IsSlow());
    const auto streams = [&] { return PlayedStreams(*context); }; // there may be more later
    if (IsLocked(*context) || std::ranges::any_of(streams(), [](const AVStream* stream) { return IsLocked(*stream); }))
    {
        return false;
    }
    if (file.isUnreadable || (onlyName && !FitsName(*context->iformat, file.container, url)))
    {
        return true;
    }

    const auto hasFailing = [&] {
        return std::ranges::any_of(streams(), [&](const AVStream* stream) { return FailsInWindows(*stream, file); });
    };
    // From DVDs, the source of Windows refuses most files that are too short, unless there is a lot of both pictures
    // and sound in them.
    const bool isProgramStream = file.container == Container::ProgramStream;
    const auto losesSubtitles = [&] { return LosesSubtitles(*context, streams(), file.container); };
    if (hasFailing() || (isProgramStream && file.isShort) || (!isProgramStream && losesSubtitles()) ||
        PlaysAnotherSound(streams(), file.container) || HasOnlyUnknown(streams(), file.container))
    {
        return true;
    }

    // Broadcasts do not always say what their streams are. FFmpeg finds out by looking at them.
    const bool isBroadcast = file.container == Container::TransportStream;
    const auto isUnknown = [&](const AVStream* stream) {
        const AVCodecID codec = stream->codecpar->codec_id;
        return isBroadcast && (codec == AV_CODEC_ID_NONE || codec == AV_CODEC_ID_BIN_DATA);
    };
    std::set<int> judged;
    const auto hasToBeRead = [&](const AVStream* stream) {
        return !judged.contains(stream->index) && (isUnknown(stream) || HasToBeRead(*stream->codecpar, file));
    };
    const auto isPicture = [](const AVStream* stream) {
        return Contains(kPicturesInProgramStreams, stream->codecpar->codec_id);
    };
    const bool mayStartLate = file.container == Container::Matroska || file.container == Container::WindowsMedia;
    const PacketPtr packet = AllocatePacket();
    const int maxPackets = file.container == Container::Avi ? 100 : 300;
    for (int i = 0; i < maxPackets; ++i)
    {
        // The streams of a DVD only turn up while it is being read.
        const bool isWaiting = isProgramStream && std::ranges::none_of(streams(), isPicture);
        const bool isFirst = i == 0 && mayStartLate && !DoesWindowsKnowMore(streams());
        if ((!isFirst && !isWaiting && std::ranges::none_of(streams(), hasToBeRead)) ||
            av_read_frame(context.get(), packet.get()) < 0)
        {
            break;
        }
        const auto unref = wil::scope_exit([&] { av_packet_unref(packet.get()); });
        const AVStream* stream = context->streams[packet->stream_index];
        if (isFirst && StartsLate(*packet, *stream))
        {
            return true;
        }
        if ((isBroadcast || isProgramStream) && hasFailing()) // FFmpeg may know more now, not only about this one
        {
            return true;
        }
        if (isUnknown(stream))
        {
            judged.insert(stream->index); // it stays unknown
            continue;
        }
        if (!hasToBeRead(stream))
        {
            continue;
        }
        const auto fails = FailsInWindows(*stream->codecpar, {packet->data, static_cast<size_t>(packet->size)}, file);
        if (fails.value_or(false) || IsPrivateAac(*stream->codecpar, *packet))
        {
            return true;
        }
        if (fails)
        {
            judged.insert(stream->index);
        }
    }
    return (isProgramStream && losesSubtitles()) ||
           (!DoesWindowsKnowMore(streams()) && (ClockStartsOver(*context) || HasWrongLength(*context, file)));
}

} // namespace lc
