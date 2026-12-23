#pragma once

// Media types for the streams of a container.

#include "codecs/codec_table.h"

namespace lc
{

// Media Foundation wants H.264, HEVC and VVC with start codes. Returns the filter that converts a stream
// from the form used in MP4, Matroska and FLV files, or null when it is not needed.
BitstreamFilterPtr CreateBitstreamFilter(const AVStream& stream);

// The type of a stream, or null when neither Windows nor LibreCodecs can decode it.
wil::com_ptr<IMFMediaType> CreateStreamType(AVFormatContext& context, AVStream& stream,
                                            const AVCodecParameters& parameters);

// The inverse of VorbisHeadersToXiphLacing().
std::vector<uint8_t> XiphLacingToVorbisHeaders(std::span<const uint8_t> extradata, uint32_t channels,
                                               uint32_t sampleRate);

} // namespace lc
