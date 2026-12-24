#pragma once

// Plays files with the media engine of Windows: the part that Store apps and newer desktop programs play with, among
// them the media player of Windows 11. It is stricter than the source reader, which the other tests use.

#include <mfmediaengine.h>

#include <filesystem>

namespace lctest
{

struct Playback
{
    HRESULT result = E_FAIL; // S_OK when the file has been played to its end
    int pictures = 0;
    bool hasAudio = false; // that can be decoded; a film whose sound cannot be still plays
};

// Opens the file with the media source of LibreCodecs, or lets Windows choose. Before it plays to the end, it jumps to
// other places as often as asked.
Playback Play(const std::filesystem::path& path, bool ourSource, int jumps = 0);

} // namespace lctest
