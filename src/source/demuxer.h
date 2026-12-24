#pragma once

// Splits a container into its streams and describes them the way Media Foundation does.

#include "codecs/codec_table.h"
#include "common/input_stream.h"

namespace lc
{

class Demuxer
{
public:
    struct Stream
    {
        MediaKind kind = MediaKind::Video;
        wil::com_ptr<IMFMediaType> type;
        std::wstring language; // RFC 1766
        std::wstring title;
        bool isDefault = false;
    };

    // A compressed frame. Its times are in units of 100 ns and start at zero with the presentation.
    struct Unit
    {
        size_t stream = 0;
        PacketPtr packet;
    };

    // Throws MF_E_UNSUPPORTED_BYTESTREAM_TYPE when the data is not a format we know, or has nothing to play.
    Demuxer(std::unique_ptr<InputStream> input, const wchar_t* url);

    const std::vector<Stream>& Streams() const noexcept { return m_streams; }
    int64_t Duration() const noexcept { return m_duration; } // 0 when unknown
    bool CanSeek() const noexcept;
    const char* FormatName() const noexcept;

    // Frames of streams that are not selected are skipped.
    void Select(size_t stream, bool selected);

    // Continues with the last key frame at or before the position.
    void Seek(int64_t position);

    // The next frame in the order of the file, or nothing at the end.
    std::optional<Unit> Read();

private:
    struct Track
    {
        int index = 0; // in AVFormatContext::streams
        BitstreamFilterPtr filter;
        std::optional<int64_t> firstTime; // of the first frame in the file, once it was read
    };

    void AddTrack(AVStream& stream);
    std::optional<size_t> Guide() const;
    bool MoveTo(size_t guide, int64_t position);
    bool FindStart(size_t guide, int64_t position);
    void Forget();
    void StartOver();
    void SkipTo(size_t guide, int64_t position);
    std::optional<Unit> ReadUnit();
    void ConvertTimes(AVPacket& packet, const AVStream& stream) const noexcept;
    bool ReadFiltered(size_t trackIndex, AVPacket* packet);

    std::unique_ptr<InputStream> m_input;
    const std::wstring m_url;
    FormatContextPtr m_context; // destroyed before m_input
    std::vector<Stream> m_streams;
    std::vector<Track> m_tracks;  // same order as m_streams
    std::deque<Unit> m_readAhead; // what Seek() has read while looking for a key frame
    int64_t m_duration = 0;
    int64_t m_startTime = 0;     // of the presentation, in units of 100 ns
    bool m_isAtBeginning = true; // as long as nothing was skipped
    bool m_endReached = false;
};

} // namespace lc
