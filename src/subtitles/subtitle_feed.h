#pragma once

// Offers the subtitles of a file to the players of Windows.
//
// Media Foundation does not say how a media source can do that. Its players ask for a service that only the sources of
// Windows know. But Windows also has a class for apps that read files themselves, MediaStreamSource. It accepts
// subtitles, and it has this service. So our source keeps such an object at its side, which offers nothing else, and
// lets it answer the players.

#include "subtitles/subtitle_converter.h"

namespace lc
{

struct SubtitleTrack
{
    SubtitleFormat format = SubtitleFormat::Srt;
    std::vector<uint8_t> header;
    std::wstring language; // RFC 1766
    std::wstring title;
    std::wstring note; // what distinguishes it from others in the same language, if it has no title
};

// How they are called where somebody can choose them, in the language of the computer.
std::vector<std::wstring> LabelsOf(std::span<const SubtitleTrack> tracks);

class SubtitleFeed
{
public:
    // What players ask a source for to find its subtitles.
    // {9BAB4243-E655-4C99-8B02-5CF3656126C0}
    static constexpr GUID kService = {0x9bab4243, 0xe655, 0x4c99, {0x8b, 0x02, 0x5c, 0xf3, 0x65, 0x61, 0x26, 0xc0}};

    // Windows can do this since version 2004 of Windows 10. The constructor throws when it cannot.
    static bool IsSupported() noexcept;
    explicit SubtitleFeed(std::span<const SubtitleTrack> tracks);
    ~SubtitleFeed();

    SubtitleFeed(const SubtitleFeed&) = delete;
    SubtitleFeed& operator=(const SubtitleFeed&) = delete;

    HRESULT GetService(REFIID iid, void** object);

    // Called when the playback begins somewhere, which can be the beginning of the file or the end of a jump. What was
    // added before does not matter any more.
    void Start(int64_t position);

    // The next one in a track. Its times are in units of 100 ns.
    void Add(size_t track, PacketPtr subtitle);

    // The tracks that somebody is watching.
    std::vector<size_t> Watched() const;

    // Ends the connection to the player.
    void Close() noexcept;

private:
    struct State;
    const std::shared_ptr<State> m_state; // shared with the handlers of events
};

} // namespace lc
