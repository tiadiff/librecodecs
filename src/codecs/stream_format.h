#pragma once

// What a decoder has to know about a compressed stream, read from the media type of its source.

#include "codecs/codec_table.h"
#include "codecs/color.h"
#include "codecs/palette.h"

namespace lc
{

struct StreamFormat
{
    const Codec* codec = nullptr;
    Framing framing = Framing::Units;
    uint32_t codecTag = 0;
    int bitsPerCodedSample = 0;
    std::vector<uint8_t> extradata; // in the layout FFmpeg expects

    // Video. The values are those of the container, which are not always right: the bitstream decides.
    int width = 0; // of what is meant to be seen
    int height = 0;
    int codedWidth = 0; // of the whole pictures, which may be larger
    int codedHeight = 0;
    int left = 0; // where in them the visible part begins
    int top = 0;
    AVRational frameRate{0, 1};
    AVRational pixelAspect{0, 1};
    uint32_t rotation = 0;
    AVPixelFormat pixelFormat = AV_PIX_FMT_NONE; // only known when the stream comes from our own source
    int videoDelay = 0;                          // the same; how many pictures wait for others to be sorted
    bool hasDecodingTimes = false;               // the same; the times only say in which order they are decoded
    UINT32 profile = 0;                          // what the decoder has to master; 0: the source does not tell
    ColorDescription color;
    bool hasDolbyVisionColors = false; // see dolby_vision.h; not every source knows it
    HdrMetadata hdr;
    Palette palette;

    // All sources of films know a frame rate. Programs that open photos do not give one.
    bool IsStillImage() const noexcept { return frameRate.num == 0 && pixelFormat == AV_PIX_FMT_NONE; }

    // Audio
    int sampleRate = 0;
    int channels = 0;
    uint32_t channelMask = 0;
    int blockAlign = 0;
    int64_t bitRate = 0;
    std::vector<uint8_t> packetHeader; // belongs in front of every sample
    bool hasCalculatedTimes = false;   // only the first sample has one that is worth something
};

// Throws MF_E_INVALIDMEDIATYPE when the type is not one LibreCodecs can decode.
StreamFormat ReadStreamFormat(IMFMediaType* type);

// Fills a decoder context, whose codec has been chosen already.
void ApplyStreamFormat(const StreamFormat& format, AVCodecContext& context);

// Turns the header layout of MF_MT_USER_DATA for Vorbis (VORBISFORMAT2) into Xiph lacing.
// Returns an empty vector when the data does not have that layout.
std::vector<uint8_t> VorbisHeadersToXiphLacing(std::span<const uint8_t> userData);

// An entry of an MP4 sample description box ('stsd'); empty when there is none.
std::span<const uint8_t> FindSampleEntry(std::span<const uint8_t> sampleDescription, uint32_t entryIndex);

// The configuration boxes of an entry for video.
std::vector<uint8_t> ExtractSampleEntryBoxes(std::span<const uint8_t> sampleEntry);

} // namespace lc
