#pragma once

// Media types for the streams of a container.

#include "codecs/codec_table.h"

namespace lc
{

// Media Foundation wants H.264, HEVC and VVC with start codes. Returns the filter that converts a stream
// from the form used in MP4, Matroska and FLV files, or null when it is not needed.
BitstreamFilterPtr CreateBitstreamFilter(const AVStream& stream);

// The decoder of Windows takes everything that is called AAC. This is what it then fails with, some of it silently.
bool IsUnusualAac(const AVCodecParameters& parameters) noexcept;

// The part of that which is about the loudspeakers. AAC has numbers for the common arrangements, and zero for others,
// which the stream describes itself. FFmpeg does so for 5.1 with speakers at the side, as in every film that had
// Dolby Digital before.
bool IsUnusualAacLayout(int layout) noexcept;

// Whether a stream is only for those who have the key. Windows knows how to ask for it. Everybody else would show
// nonsense.
bool IsLocked(const AVStream& stream) noexcept;

// The same for files that say it of everything in them.
bool IsLocked(const AVFormatContext& context) noexcept;

// The type of a stream after the filter, if there is one. Null when neither Windows nor LibreCodecs can decode it.
wil::com_ptr<IMFMediaType> CreateStreamType(AVFormatContext& context, AVStream& stream, const AVBSFContext* filter);

} // namespace lc
