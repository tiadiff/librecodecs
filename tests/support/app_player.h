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
    std::wstring text;       // empty for a picture
    uint32_t color = 0;      // in the middle of a picture, or of the last letter: opacity, red, green and blue
    uint32_t background = 0; // behind the letters
    double start = 0;        // in seconds
    double duration = 0;
    double seenAt = 0;
};

struct AppPlayback
{
    HRESULT result = E_FAIL;             // S_OK when the file has been played to its end
    std::vector<std::wstring> languages; // of the subtitles
    std::vector<std::wstring> names;     // under which people can choose them
    std::vector<SeenSubtitle> subtitles; // in the order in which they appeared
};

struct AppPlaybackOptions
{
    bool ourSource = false;    // open the file with the media source of LibreCodecs, and not with the one of Windows
    size_t tracks = 0;         // of subtitles to wait for before it starts: they may turn up later than the film
    bool showsPictures = true; // without a place for them, a film without sound sometimes ends too early
    std::optional<std::pair<double, double>> jump; // from one place to another while it plays, in seconds
};

AppPlayback PlayInApp(const std::filesystem::path& path, const AppPlaybackOptions& options);

// Computers without the parts of Windows for media have no such class.
bool HasAppPlayer();

} // namespace lctest
