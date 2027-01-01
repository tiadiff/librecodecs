#include "pch.h"

#include "codecs/stream_format.h"
#include "codecs/dolby_vision.h"
#include "common/guids.h"

extern "C"
{
#include <libavutil/intreadwrite.h>
}

namespace lc
{
namespace
{

// No format sorts more pictures than H.264 and those after it.
constexpr UINT32 kMaxVideoDelay = 16;

std::vector<uint8_t> ReadBlob(IMFAttributes* attributes, const GUID& key)
{
    UINT32 size = 0;
    if (FAILED(attributes->GetBlobSize(key, &size)) || size == 0)
    {
        return {};
    }
    std::vector<uint8_t> blob(size);
    THROW_IF_FAILED(attributes->GetBlob(key, blob.data(), size, nullptr));
    return blob;
}

AVRational ReadRatio(IMFAttributes* attributes, const GUID& key)
{
    UINT32 numerator = 0;
    UINT32 denominator = 0;
    if (FAILED(MFGetAttributeRatio(attributes, key, &numerator, &denominator)) || numerator == 0 || denominator == 0)
    {
        return {0, 1};
    }
    AVRational ratio{};
    av_reduce(&ratio.num, &ratio.den, numerator, denominator, INT_MAX);
    return ratio;
}

uint32_t ReadBigEndian32(const uint8_t* data) noexcept
{
    return uint32_t{data[0]} << 24 | uint32_t{data[1]} << 16 | uint32_t{data[2]} << 8 | data[3];
}

// The TS source of Windows announces HEVC streams with a sequence header made of zeros.
bool IsMeaningful(const std::vector<uint8_t>& header) noexcept
{
    return std::ranges::any_of(header, [](uint8_t byte) { return byte != 0; });
}

std::vector<uint8_t> ReadVideoExtradata(IMFMediaType* type, std::span<const uint8_t> sampleEntry)
{
    if (auto header = ReadBlob(type, MF_MT_MPEG_SEQUENCE_HEADER); IsMeaningful(header))
    {
        return header;
    }
    auto userData = ReadBlob(type, MF_MT_USER_DATA);
    if (IsMeaningful(userData))
    {
        return userData;
    }
    // The four bytes of a Bink video can all be zero, but its decoder does not start without them.
    auto boxes = ExtractSampleEntryBoxes(sampleEntry);
    return boxes.empty() ? userData : boxes;
}

// Every packet of PCM on a DVD starts with a description. The source of Windows removes it, after it has put what it
// says into the type.
std::vector<uint8_t> MakeDvdPcmHeader(const StreamFormat& format)
{
    constexpr int kBits[] = {16, 20, 24};
    constexpr int kRates[] = {48000, 96000, 44100, 32000};
    const auto bits = std::ranges::find(kBits, format.bitsPerCodedSample);
    const auto rate = std::ranges::find(kRates, format.sampleRate);
    THROW_HR_IF(MF_E_INVALIDMEDIATYPE,
                bits == std::end(kBits) || rate == std::end(kRates) || format.channels < 1 || format.channels > 8);
    const auto description = (bits - std::begin(kBits)) << 6 | (rate - std::begin(kRates)) << 4 | (format.channels - 1);
    return {0, static_cast<uint8_t>(description), 0x80};
}

// How many bits a pixel has, and what they mean if there are too few for a colour.
void ReadColors(IMFMediaType* type, std::span<const uint8_t> sampleEntry, StreamFormat& format)
{
    if (!sampleEntry.empty())
    {
        QuickTimeColors colors = ReadQuickTimeColors(sampleEntry, format.codec->avCodecId);
        format.palette = std::move(colors.palette);
        if (format.bitsPerCodedSample == 0)
        {
            format.bitsPerCodedSample = colors.depth;
        }
    }
    if (format.bitsPerCodedSample == 0)
    {
        // {C496F370-2F8B-4F51-AE46-9CFC1BC82A47}: undocumented, biBitCount of the AVI source.
        constexpr GUID kAviBitCount = {0xc496f370, 0x2f8b, 0x4f51, 0xae, 0x46, 0x9c, 0xfc, 0x1b, 0xc8, 0x2a, 0x47};
        format.bitsPerCodedSample = static_cast<int>(MFGetAttributeUINT32(type, kAviBitCount, 0));
    }
    if (format.palette.empty() && format.bitsPerCodedSample > 0 && format.bitsPerCodedSample <= 8)
    {
        // The AVI source uses the first one for uncompressed video, and the second for everything else.
        format.palette = ReadAviPalette(ReadBlob(type, MF_MT_PALETTE));
        if (format.palette.empty())
        {
            format.palette = ReadAviPalette(ReadBlob(type, MF_MT_USER_DATA));
        }
    }
    const auto pixelFormat = ReadBlob(type, MT_PIXEL_FORMAT);
    format.pixelFormat = av_get_pix_fmt(std::string(pixelFormat.begin(), pixelFormat.end()).c_str());
}

// The MP4 source of Windows says for which kind of Dolby Vision the renderer needs an extension.
bool ReadDolbyVisionColors(IMFMediaType* type)
{
    wil::unique_cotaskmem_string profile;
    UINT32 length = 0;
    return SUCCEEDED(type->GetAllocatedString(MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE, &profile, &length)) &&
           std::wstring_view(profile.get(), length) == kDolbyVisionProfile5;
}

// {9668DDE5-C869-4D6A-B02E-463B7C231B53}: undocumented, the name of the format in a Matroska file.
constexpr GUID kMatroskaName = {0x9668dde5, 0xc869, 0x4d6a, 0xb0, 0x2e, 0x46, 0x3b, 0x7c, 0x23, 0x1b, 0x53};

// WAV and AVI files have no times for sound. The sources of Windows calculate them with a rate from the headers, and
// that is often wrong. The types of other sources, and of ours, have at least one of these.
bool HasCalculatedTimes(IMFMediaType* type)
{
    return std::ranges::none_of(
        std::initializer_list<GUID>{MF_MT_ALL_SAMPLES_INDEPENDENT, MF_MT_MPEG4_SAMPLE_DESCRIPTION, kMatroskaName},
        [&](const GUID& key) { return SUCCEEDED(type->GetItem(key, nullptr)); });
}

// Nobody needs a decoder for PCM, except when the type is wrong. The Matroska source of Windows counts only one channel
// in the bytes per second, and then nothing else takes the stream. Everything else is refused, so that ours does not
// get in the way.
AVCodecID IdentifyPcm(IMFMediaType* type, bool isFloat)
{
    const UINT32 bits = MFGetAttributeUINT32(type, MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
    const UINT32 bytesPerSecond = MFGetAttributeUINT32(type, MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0);
    const bool isConsistent = bytesPerSecond == MFGetAttributeUINT32(type, MF_MT_AUDIO_BLOCK_ALIGNMENT, 0) *
                                                    MFGetAttributeUINT32(type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
    THROW_HR_IF(MF_E_INVALIDMEDIATYPE, isConsistent && bits <= 32);

    wil::unique_cotaskmem_string name;
    UINT32 length = 0;
    const bool isBigEndian = SUCCEEDED(type->GetAllocatedString(kMatroskaName, &name, &length)) &&
                             std::wstring_view(name.get(), length) == L"A_PCM/INT/BIG";
    switch (bits)
    {
    case 8:
        return AV_CODEC_ID_PCM_U8;
    case 16:
        return isBigEndian ? AV_CODEC_ID_PCM_S16BE : AV_CODEC_ID_PCM_S16LE;
    case 24:
        return isBigEndian ? AV_CODEC_ID_PCM_S24BE : AV_CODEC_ID_PCM_S24LE;
    case 32:
        return isFloat ? AV_CODEC_ID_PCM_F32LE : isBigEndian ? AV_CODEC_ID_PCM_S32BE : AV_CODEC_ID_PCM_S32LE;
    case 64:
        THROW_HR_IF(MF_E_INVALIDMEDIATYPE, !isFloat);
        return AV_CODEC_ID_PCM_F64LE;
    default:
        THROW_HR(MF_E_INVALIDMEDIATYPE);
    }
}

// AAC has one name for several wrappings. In two of them the stream has headers of its own, and what the sources of
// Windows make of those is not always right: with eight channels, it is not even valid.
void ReadAacWrapping(IMFMediaType* type, StreamFormat& format)
{
    constexpr UINT32 kAdts = 1;
    constexpr UINT32 kLoas = 3;
    const UINT32 wrapping = MFGetAttributeUINT32(type, MF_MT_AAC_PAYLOAD_TYPE, 0);
    if (wrapping == kAdts || wrapping == kLoas)
    {
        format.codec = FindCodec(wrapping == kAdts ? AV_CODEC_ID_AAC : AV_CODEC_ID_AAC_LATM);
        format.framing = Framing::Stream;
        format.extradata.clear();
    }
}

std::vector<uint8_t> ReadAudioExtradata(IMFMediaType* type, const Codec& codec, const GUID& subtype)
{
    auto userData = ReadBlob(type, MF_MT_USER_DATA);
    if (codec.avCodecId == AV_CODEC_ID_VORBIS)
    {
        if (auto laced = VorbisHeadersToXiphLacing(userData); !laced.empty())
        {
            return laced;
        }
    }
    if (codec.avCodecId == AV_CODEC_ID_AAC && subtype == MFAudioFormat_AAC)
    {
        // HEAACWAVEINFO has 12 bytes after the WAVEFORMATEX part; the AudioSpecificConfig follows them.
        constexpr size_t kHeaderSize = 12;
        userData.erase(userData.begin(), userData.begin() + std::min(kHeaderSize, userData.size()));
    }
    if (codec.avCodecId == AV_CODEC_ID_ALAC && userData.size() >= 24)
    {
        // The sources of Windows deliver what is in the box of the MP4 file, but FFmpeg wants the whole box. That
        // begins with its size, and what is in it with the number of samples in a frame, which is far more. The name of
        // the box tells less, because it is backwards in some old files. Programs of Apple add which loudspeakers there
        // are.
        constexpr uint8_t kBoxHeader[] = {0, 0, 0, 36, 'a', 'l', 'a', 'c', 0, 0, 0, 0};
        if (AV_RB32(userData.data()) > userData.size())
        {
            userData.insert(userData.begin(), std::begin(kBoxHeader), std::end(kBoxHeader));
        }
    }
    return userData;
}

} // namespace

std::vector<uint8_t> VorbisHeadersToXiphLacing(std::span<const uint8_t> userData)
{
    // struct VORBISFORMAT2 { DWORD Channels, SamplesPerSec, BitsPerSample, HeaderSize[3]; } + the headers
    constexpr size_t kFixedSize = 6 * sizeof(uint32_t);
    if (userData.size() < kFixedSize)
    {
        return {};
    }
    uint32_t sizes[3];
    memcpy(sizes, userData.data() + 3 * sizeof(uint32_t), sizeof(sizes));
    const uint64_t total = uint64_t{sizes[0]} + sizes[1] + sizes[2];
    if (sizes[0] == 0 || sizes[2] == 0 || total != userData.size() - kFixedSize)
    {
        return {};
    }

    std::vector<uint8_t> result;
    result.push_back(2); // number of packets, minus one
    for (int i = 0; i < 2; ++i)
    {
        result.insert(result.end(), sizes[i] / 255, uint8_t{255});
        result.push_back(static_cast<uint8_t>(sizes[i] % 255));
    }
    result.insert(result.end(), userData.begin() + kFixedSize, userData.end());
    return result;
}

std::span<const uint8_t> FindSampleEntry(std::span<const uint8_t> sampleDescription, uint32_t entryIndex)
{
    // 'stsd': size, type, version and flags, entry count; then the entries, each one a box.
    constexpr size_t kDescriptionHeader = 16;
    size_t position = kDescriptionHeader;
    for (uint32_t index = 0;; ++index)
    {
        if (sampleDescription.size() < position + 8)
        {
            return {};
        }
        const size_t size = ReadBigEndian32(sampleDescription.data() + position);
        if (size < 8 || size > sampleDescription.size() - position)
        {
            return {};
        }
        if (index == entryIndex)
        {
            return sampleDescription.subspan(position, size);
        }
        position += size;
    }
}

std::vector<uint8_t> ExtractSampleEntryBoxes(std::span<const uint8_t> sampleEntry)
{
    constexpr size_t kVisualSampleEntry = 86;
    if (sampleEntry.size() <= kVisualSampleEntry)
    {
        return {};
    }
    const auto boxes = sampleEntry.subspan(kVisualSampleEntry);
    return {boxes.begin(), boxes.end()};
}

StreamFormat ReadStreamFormat(IMFMediaType* type)
{
    GUID major{};
    GUID subtypeGuid{};
    THROW_IF_FAILED_MSG(type->GetMajorType(&major), "media type without major type");
    THROW_IF_FAILED_MSG(type->GetGUID(MF_MT_SUBTYPE, &subtypeGuid), "media type without subtype");
    THROW_HR_IF(MF_E_INVALIDMEDIATYPE, major != MFMediaType_Video && major != MFMediaType_Audio);

    const MediaKind kind = major == MFMediaType_Video ? MediaKind::Video : MediaKind::Audio;
    const Subtype* subtype = FindSubtype(kind, subtypeGuid);
    THROW_HR_IF_NULL(MF_E_INVALIDMEDIATYPE, subtype);

    StreamFormat format;
    format.codec = subtype->codec;
    format.framing = subtype->framing;
    format.codecTag = MFGetAttributeUINT32(type, MF_MT_ORIGINAL_4CC, 0);
    format.bitsPerCodedSample = static_cast<int>(MFGetAttributeUINT32(type, MT_BITS_PER_CODED_SAMPLE, 0));

    GUID base = subtypeGuid;
    base.Data1 = 0;
    if (format.codecTag == 0 && base == MFVideoFormat_Base)
    {
        format.codecTag = subtypeGuid.Data1;
    }
    else if (format.codecTag == 0 && base == MFMPEG4Format_Base)
    {
        format.codecTag = _byteswap_ulong(subtypeGuid.Data1);
    }

    if (kind == MediaKind::Audio && (subtypeGuid == MFAudioFormat_PCM || subtypeGuid == MFAudioFormat_Float))
    {
        format.codec = FindCodec(IdentifyPcm(type, subtypeGuid == MFAudioFormat_Float));
    }

    if (kind == MediaKind::Video)
    {
        UINT32 width = 0;
        UINT32 height = 0;
        if (SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)))
        {
            THROW_HR_IF(MF_E_INVALIDMEDIATYPE, av_image_check_size(width, height, 0, nullptr) < 0);
        }
        format.width = format.codedWidth = static_cast<int>(width);
        format.height = format.codedHeight = static_cast<int>(height);
        // The frame size may include padding that is not meant to be seen.
        MFVideoArea aperture{};
        if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&aperture),
                                    sizeof(aperture), nullptr)) &&
            aperture.Area.cx > 0 && aperture.Area.cy > 0 && aperture.OffsetX.value >= 0 &&
            aperture.OffsetY.value >= 0 && aperture.Area.cx <= format.codedWidth - aperture.OffsetX.value &&
            aperture.Area.cy <= format.codedHeight - aperture.OffsetY.value)
        {
            format.width = aperture.Area.cx;
            format.height = aperture.Area.cy;
            format.left = aperture.OffsetX.value;
            format.top = aperture.OffsetY.value;
        }
        format.frameRate = ReadRatio(type, MF_MT_FRAME_RATE);
        format.pixelAspect = ReadRatio(type, MF_MT_PIXEL_ASPECT_RATIO);
        format.rotation = MFGetAttributeUINT32(type, MF_MT_VIDEO_ROTATION, 0);
        format.videoDelay = static_cast<int>(std::min(MFGetAttributeUINT32(type, MT_VIDEO_DELAY, 0), kMaxVideoDelay));
        format.hasDecodingTimes = MFGetAttributeUINT32(type, MT_HAS_DECODING_TIMES, FALSE) != FALSE;
        format.profile = MFGetAttributeUINT32(type, MF_MT_VIDEO_PROFILE, 0);
        format.color = ReadColor(type);
        format.hasDolbyVisionColors = ReadDolbyVisionColors(type);
        format.hdr = ReadHdr(type);
        const auto description = ReadBlob(type, MF_MT_MPEG4_SAMPLE_DESCRIPTION);
        const auto sampleEntry =
            FindSampleEntry(description, MFGetAttributeUINT32(type, MF_MT_MPEG4_CURRENT_SAMPLE_ENTRY, 0));
        format.extradata = ReadVideoExtradata(type, sampleEntry);
        ReadColors(type, sampleEntry, format);
    }
    else
    {
        format.sampleRate = static_cast<int>(MFGetAttributeUINT32(type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0));
        format.channels = static_cast<int>(MFGetAttributeUINT32(type, MF_MT_AUDIO_NUM_CHANNELS, 0));
        format.channelMask = MFGetAttributeUINT32(type, MF_MT_AUDIO_CHANNEL_MASK, 0);
        format.blockAlign = static_cast<int>(MFGetAttributeUINT32(type, MF_MT_AUDIO_BLOCK_ALIGNMENT, 0));
        format.bitRate = int64_t{MFGetAttributeUINT32(type, MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0)} * 8;
        format.hasCalculatedTimes = HasCalculatedTimes(type);
        if (format.bitsPerCodedSample == 0)
        {
            format.bitsPerCodedSample = static_cast<int>(MFGetAttributeUINT32(type, MF_MT_AUDIO_BITS_PER_SAMPLE, 0));
        }
        THROW_HR_IF(MF_E_INVALIDMEDIATYPE, format.sampleRate < 0 || format.channels < 0 || format.channels > 64);
        format.extradata = ReadAudioExtradata(type, *format.codec, subtypeGuid);
        if (subtypeGuid == MFAudioFormat_AAC)
        {
            ReadAacWrapping(type, format);
        }
        if (format.codec->avCodecId == AV_CODEC_ID_PCM_DVD && !IsPrivate(*subtype))
        {
            format.packetHeader = MakeDvdPcmHeader(format);
        }
    }
    return format;
}

void ApplyStreamFormat(const StreamFormat& format, AVCodecContext& context)
{
    context.codec_tag = format.codecTag;
    context.bits_per_coded_sample = format.bitsPerCodedSample;
    // For one kind of surveillance camera, FFmpeg takes this for the time between two pictures. When they come slowly,
    // each is complete, and otherwise only every other line of one.
    const bool isCamera = format.codecTag == MKTAG('M', 'S', 'C', '2') && format.frameRate.num > 0;
    context.pkt_timebase = isCamera ? av_inv_q(format.frameRate) : kTimeBase;

    if (!format.extradata.empty())
    {
        context.extradata = static_cast<uint8_t*>(av_mallocz(format.extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        THROW_IF_NULL_ALLOC(context.extradata);
        memcpy(context.extradata, format.extradata.data(), format.extradata.size());
        context.extradata_size = static_cast<int>(format.extradata.size());
    }

    if (format.codec->kind == MediaKind::Video)
    {
        // Some decoders compare this with what the pictures say about themselves.
        context.width = format.codedWidth;
        context.height = format.codedHeight;
        context.framerate = format.frameRate;
        // Without this, a decoder that does not find the number in the stream loses pictures until it has learnt it.
        context.has_b_frames = format.videoDelay;
        if (format.codec->avCodecId == AV_CODEC_ID_RAWVIDEO)
        {
            context.pix_fmt = format.pixelFormat; // nothing in the stream says what the bytes mean
        }
    }
    else
    {
        context.sample_rate = format.sampleRate;
        context.block_align = format.blockAlign;
        context.bit_rate = format.bitRate;
        if (format.channelMask != 0 && av_popcount(format.channelMask) == format.channels)
        {
            ThrowIfAvFailed(av_channel_layout_from_mask(&context.ch_layout, format.channelMask));
        }
        else if (format.channels > 0)
        {
            av_channel_layout_default(&context.ch_layout, format.channels);
        }
    }
}

} // namespace lc
