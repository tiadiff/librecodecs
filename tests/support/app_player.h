#pragma once

// Plays files with MediaPlayer, the class of Windows for apps. The media player of Windows 11 is built on it. It uses
// the media engine, but does more: it shows subtitles, for example.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lctest
{

struct SeenSubtitle
{
    size_t track = 0;
    std::wstring text; // empty for a picture
    double start = 0;  // in seconds
    double seenAt = 0;
};

struct AppPlayback
{
    HRESULT result = E_FAIL;             // S_OK when the file has been played to its end
    std::vector<std::wstring> languages; // of the subtitles
    std::vector<SeenSubtitle> subtitles; // in the order in which they appeared
};

// Opens the file with the media source of LibreCodecs, or with the one of Windows. While it plays, it jumps from one
// place to another, in seconds, if that is asked for.
AppPlayback PlayInApp(const std::filesystem::path& path, bool ourSource,
                      std::optional<std::pair<double, double>> jump = std::nullopt);

// Computers without the parts of Windows for media have no such class.
bool HasAppPlayer();

} // namespace lctest
