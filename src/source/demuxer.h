#pragma once

// Splits a container into its streams and describes them the way Media Foundation does.

#include "codecs/codec_table.h"
#include "common/input_stream.h"
#include "source/subtitle_feed.h"
#include "source/timeline.h"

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

    // A compressed frame, or what a subtitle shows. Its times are in units of 100 ns and start at zero with the
    // presentation.
    struct Unit
    {
        size_t stream = 0;
        PacketPtr packet;
    };

    // Throws MF_E_UNSUPPORTED_BYTESTREAM_TYPE when the data is not a format we know, or has nothing to play.
    Demuxer(std::unique_ptr<InputStream> input, const wchar_t* url);

    const std::vector<Stream>& Streams() const noexcept { return m_streams; }
    // Wherever a stream is meant by its number, these are counted behind the others.
    const std::vector<SubtitleTrack>& Subtitles() const noexcept { return m_subtitles; }
    int64_t Duration() const noexcept { return m_duration; } // 0 when unknown
    bool CanSeek() const noexcept;
    const char* FormatName() const noexcept;

    // Frames of streams that are not selected are skipped.
    void Select(size_t stream, bool selected);

    // Continues with the last key frame at or before the position. A subtitle that is seen there may have been on the
    // screen before: when somebody is watching them, that one comes first, if the file says where it is.
    void Seek(int64_t position, std::span<const size_t> watchedSubtitles = {});

    // The next frame in the order of the file, or nothing at the end.
    std::optional<Unit> Read();

private:
    // How the times of a stream go on after they have started over. See ContinueTimes().
    struct Continuation
    {
        struct Doubt
        {
            int64_t time = 0;
            int64_t shift = 0;
        };

        int64_t shift = 0;               // what is added to them
        std::optional<int64_t> lastTime; // of the packet before
        std::optional<Doubt> doubt;      // the packet before had a time that does not fit
    };

    struct Track
    {
        int index = 0; // in AVFormatContext::streams
        BitstreamFilterPtr filter;
        std::optional<SubtitleConverter> subtitles;
        std::optional<int64_t> firstTime; // of the first frame in the file, once it was read
        Continuation continuation;
    };

    struct Place
    {
        size_t stream = 0;
        int64_t timestamp = 0; // as the file counts
    };

    void AddTrack(AVStream& stream);
    void AddSubtitles(AVStream& stream);
    void MeasureTime();
    std::optional<size_t> Guide() const;
    void SeekWith(size_t guide, int64_t position);
    std::vector<Place> FindEarlierSubtitles(std::span<const size_t> streams, int64_t position) const;
    std::optional<Unit> ReadSubtitle(const Place& place, int64_t end);
    bool MoveTo(size_t guide, int64_t position);
    bool FindStart(size_t guide, int64_t position);
    void Forget();
    void StartOver();
    void SkipTo(size_t guide, int64_t position);
    std::optional<Unit> ReadUnit();
    void ConvertTimes(AVPacket& packet, const AVStream& stream) const noexcept;
    std::optional<int64_t> Now() const noexcept;
    std::optional<int64_t> FindShift(const Continuation& continuation, int64_t time) const noexcept;
    void ContinueTimes(Track& track, AVPacket& packet) noexcept;
    bool ReadFiltered(size_t trackIndex, AVPacket* packet);

    std::unique_ptr<InputStream> m_input;
    const std::wstring m_url;
    FormatContextPtr m_context; // destroyed before m_input
    std::vector<Stream> m_streams;
    std::vector<SubtitleTrack> m_subtitles;
    std::vector<Track> m_tracks;  // of the streams, and then of the subtitles
    std::deque<Unit> m_readAhead; // what Seek() has read while looking for a key frame
    int64_t m_duration = 0;
    int64_t m_startTime = 0;               // of the presentation, in units of 100 ns
    std::optional<Timeline> m_timeline;    // if the times start over somewhere
    int64_t m_latestShift = 0;             // since they have started over in one of the streams
    std::optional<int64_t> m_jumpTime = 0; // of what comes next after a jump, if that is known
    bool m_isAtBeginning = true;           // as long as nothing was skipped
    bool m_endReached = false;
};

} // namespace lc
