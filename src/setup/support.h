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

// The decoder an application gets when it asks for a format; none if nothing usable is installed. Decoders are not
// only looked up but created: Windows lists some that refuse to work, like the MPEG-2 decoder in the Home editions,
// and "decoders" that only repack surround sound for digital outputs.
std::optional<DecoderInfo> FindActiveDecoder(const Codec& codec);

// The subtypes Windows needs us for: those that nobody decodes, or not every stream. Where the Store has provided a
// decoder, that is still asked first, and ours takes over when it is gone.
std::vector<Subtype> SubtypesToAdd();

// The ones among them that the current user has no decoder from the Store for.
std::vector<Subtype> SubtypesToApprove();

struct GpuSupport
{
    std::wstring adapter;
    std::vector<std::string> formats; // identifiers of Codec, with a suffix for the bit depth
};

// The formats each graphics adapter decodes.
std::vector<GpuSupport> QueryGpuSupport();

} // namespace lc
