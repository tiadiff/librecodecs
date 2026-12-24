#include "pch.h"

#include "source/rescue.h"
#include "codecs/codec_table.h"

namespace lc
{
namespace
{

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
    AV_CODEC_ID_GSM_MS, AV_CODEC_ID_ADPCM_SWF,
};

template <size_t size>
bool Contains(const AVCodecID (&codecs)[size], AVCodecID codec) noexcept
{
    return std::ranges::find(codecs, codec) != std::end(codecs);
}

// Whether a stream has a well-known format, but of a kind that most decoders do not know. They refuse it or, what is
// worse, accept it and fail. The headers are those of MP4 files, which begin with the version and the profile.
bool IsUnusual(const AVCodecParameters& parameters) noexcept
{
    const bool hasProfile = parameters.extradata_size > 1 && (parameters.extradata[0] & 0x7f) == 1;
    const uint8_t profile = hasProfile ? parameters.extradata[1] : 0;
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_H264:
        return profile == 110 || profile == 122 || profile == 244 || profile == 44; // 10 bits, 4:2:2, 4:4:4
    case AV_CODEC_ID_HEVC:
        return (profile & 0x1f) > 3; // the first three have 4:2:0 and up to 10 bits
    case AV_CODEC_ID_AV1:
        return profile >> 5 != 0;
    case AV_CODEC_ID_AAC:
        return parameters.ch_layout.nb_channels > 6;
    default:
        return false;
    }
}

bool FailsInWindows(const AVCodecParameters& parameters, bool isMatroska)
{
    if (isMatroska)
    {
        if (Contains(kNamelessInMatroska, parameters.codec_id))
        {
            return true;
        }
    }
    else
    {
        const uint32_t name = parameters.codec_tag;
        const bool isPcm = name == MKTAG('i', 'p', 'c', 'm') || name == MKTAG('f', 'p', 'c', 'm');
        const bool isJpeg = name == MKTAG('m', 'p', '4', 'v') && parameters.codec_id == AV_CODEC_ID_MJPEG;
        if (isPcm || isJpeg || Contains(kNamelessInMp4, parameters.codec_id))
        {
            return true;
        }
    }
    return IsUnusual(parameters);
}

// MP4 files have one name for MP3 and its predecessor MP2, which comes from television. Windows only knows MP3 there,
// and nothing but the sound itself tells which one it is.
bool IsMp2InDisguise(AVFormatContext& context, const AVStream& stream)
{
    if (stream.codecpar->codec_id != AV_CODEC_ID_MP3)
    {
        return false;
    }
    const PacketPtr packet = AllocatePacket();
    for (int i = 0; i < 100 && av_read_frame(&context, packet.get()) >= 0; ++i)
    {
        const auto unref = wil::scope_exit([&] { av_packet_unref(packet.get()); });
        if (packet->stream_index == stream.index && packet->size > 1)
        {
            constexpr int kLayer3 = 1; // the layers of MPEG audio are counted backwards
            return (packet->data[1] >> 1 & 3) != kLayer3;
        }
    }
    return false;
}

} // namespace

bool NeedsRescue(InputStream& input, const wchar_t* url)
{
    const FormatContextPtr context = OpenContainer(input, url);
    const std::span<AVStream*> streams(context->streams, context->nb_streams);
    const bool isProtected = std::ranges::any_of(streams, [](const AVStream* stream) {
        const uint32_t name = stream->codecpar->codec_tag;
        return name == MKTAG('e', 'n', 'c', 'v') || name == MKTAG('e', 'n', 'c', 'a');
    });
    if (isProtected)
    {
        return false;
    }
    const bool isMatroska = std::string_view(context->iformat->name).starts_with("matroska");
    return std::ranges::any_of(streams, [&](const AVStream* stream) {
        return FailsInWindows(*stream->codecpar, isMatroska) || (!isMatroska && IsMp2InDisguise(*context, *stream));
    });
}

} // namespace lc
