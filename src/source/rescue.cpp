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
// worse, accept it and fail. The headers of the newer ones have a form in which the version and the profile come first.
bool IsUnusual(const AVCodecParameters& parameters) noexcept
{
    const std::span<const uint8_t> headers(parameters.extradata,
                                           static_cast<size_t>(std::max(0, parameters.extradata_size)));
    const uint8_t profile = headers.size() > 1 && (headers[0] & 0x7f) == 1 ? headers[1] : 0;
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

// The headers do not tell everything. MP4 files have one name for MP3 and its predecessor MP2, which comes from
// television, but Windows only knows MP3 there. And only the pictures of MPEG-2 say how much chroma they have.
bool HasToBeRead(const AVCodecParameters& parameters, bool isMatroska) noexcept
{
    return parameters.codec_id == AV_CODEC_ID_MPEG2VIDEO || (parameters.codec_id == AV_CODEC_ID_MP3 && !isMatroska);
}

// The same for the beginning of such a stream.
bool FailsInWindows(AVCodecID codec, std::span<const uint8_t> data) noexcept
{
    if (codec == AV_CODEC_ID_MP3)
    {
        constexpr int kLayer3 = 1; // the layers of MPEG audio are counted backwards
        return data.size() > 1 && (data[1] >> 1 & 3) != kLayer3;
    }
    // The sequence extension of MPEG-2: four bits say what it is, then there are eight for the profile, one for
    // interlacing and two for the chroma.
    for (size_t i = 0; i + 6 <= data.size(); ++i)
    {
        const bool isExtension = data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && data[i + 3] == 0xb5;
        if (isExtension && data[i + 4] >> 4 == 1)
        {
            constexpr int k420 = 1;
            return (data[i + 5] >> 1 & 3) != k420;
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
    std::vector<const AVStream*> toRead;
    for (const AVStream* stream : streams)
    {
        if (FailsInWindows(*stream->codecpar, isMatroska))
        {
            return true;
        }
        if (HasToBeRead(*stream->codecpar, isMatroska))
        {
            toRead.push_back(stream);
        }
    }
    const PacketPtr packet = AllocatePacket();
    for (int i = 0; i < 100 && !toRead.empty() && av_read_frame(context.get(), packet.get()) >= 0; ++i)
    {
        const auto unref = wil::scope_exit([&] { av_packet_unref(packet.get()); });
        const auto found = std::ranges::find(toRead, packet->stream_index, &AVStream::index);
        if (found != toRead.end())
        {
            if (FailsInWindows((*found)->codecpar->codec_id, {packet->data, static_cast<size_t>(packet->size)}))
            {
                return true;
            }
            toRead.erase(found);
        }
    }
    return false;
}

} // namespace lc
