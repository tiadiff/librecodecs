#pragma once

// Finds out which formats this computer can decode, and by whom.

#include "codecs/codec_table.h"

namespace lc
{

struct DecoderInfo
{
    std::wstring name;
    bool isOurs = false;
};

struct FormatSupport
{
    // The decoder an application gets when it asks for the format; none if nothing usable is installed.
    std::optional<DecoderInfo> active;
    // Whether a decoder that does not belong to LibreCodecs works.
    bool otherWorks = false;
};

// Decoders are not only looked up but created: Windows lists some that refuse to work, like the MPEG-2
// decoder in the Home editions, and "decoders" that only repack surround sound for digital outputs.
FormatSupport QuerySupport(const Codec& codec);

// The codecs Windows needs us for: those it does not have, or whose decoder does not take every stream.
std::vector<const Codec*> CodecsToAdd();

struct GpuSupport
{
    std::wstring adapter;
    std::vector<std::string> formats; // identifiers of Codec, with a suffix for the bit depth
};

// The formats each graphics adapter decodes.
std::vector<GpuSupport> QueryGpuSupport();

} // namespace lc
