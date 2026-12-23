#pragma once

// The formats LibreCodecs can decode and the identifiers Windows uses for them.

#include "common/ffmpeg.h"

namespace lc
{

enum class MediaKind : uint8_t
{
    Video,
    Audio,
};

// How the samples of a stream relate to the units a decoder consumes.
enum class Framing : uint8_t
{
    Units,  // every sample holds exactly one frame
    Stream, // samples are arbitrary pieces of an elementary stream, which has to be parsed
};

struct Codec
{
    const char* id;          // stable name, used on the command line and in the registry
    const char* displayName; // shown to people
    MediaKind kind;
    AVCodecID avCodecId;
    bool canBeInterlaced;
    // Windows decodes the format, but not every stream: its Opus decoder knows no surround sound, for
    // example. Ours is then added behind the one of Windows.
    bool isLimitedInWindows;
};

struct Subtype
{
    GUID guid;
    const Codec* codec;
    Framing framing;
};

// All codecs, in the order they are shown.
std::span<const Codec> Codecs();

const Codec* FindCodec(std::string_view id) noexcept;
const Codec* FindCodec(AVCodecID id) noexcept;

// Finds the codec behind a compressed media subtype; null when it is not one of ours.
const Subtype* FindSubtype(MediaKind kind, const GUID& guid) noexcept;

// All subtypes of a codec. The first one is the subtype Windows components use most. The last one is private: only
// our media source delivers it, and only our decoders take it.
std::vector<Subtype> SubtypesOf(const Codec& codec);

bool IsPrivate(const Subtype& subtype) noexcept;

// The subtype Windows itself uses for the codec, or a private one when there is none.
GUID PreferredSubtype(const Codec& codec) noexcept;

inline const GUID& MajorType(MediaKind kind) noexcept
{
    return kind == MediaKind::Video ? MFMediaType_Video : MFMediaType_Audio;
}

} // namespace lc
