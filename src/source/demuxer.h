#pragma once

// Splits a container into its streams and describes them the way Media Foundation does.

#include "codecs/codec_table.h"
#include "common/input_stream.h"
#include "source/recording.h"
#include "source/timeline.h"
#include "subtitles/subtitle_feed.h"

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
        bool describesPictures = false; // for those who do not see them
    };

    // Everything but the type.
    static Stream Describe(const AVStream& stream);

    // A compressed frame, or what a subtitle shows. Its times are in units of 100 ns and start at zero with the
    // presentation.
    struct Unit
    {
        size_t stream = 0;
        PacketPtr packet;
    };

    // In some files it takes long to find the subtitles. Whoever only takes a look at the film can do without them.
    enum class Purpose
    {
        Playback,
        Inspection,
    };

    // Throws MF_E_UNSUPPORTED_BYTESTREAM_TYPE when the data is not a format we know, or has nothing to play.
    Demuxer(std::unique_ptr<InputStream> input, const wchar_t* url, Purpose purpose = Purpose::Playback);

    const std::vector<Stream>& Streams() const noexcept { return m_streams; }
    // Wherever a stream is meant by its number, these are counted behind the others.
    const std::vector<SubtitleTrack>& Subtitles() const noexcept { return m_subtitles; }
    int64_t Duration() const noexcept { return m_duration; } // 0 when unknown
    bool CanSeek() const noexcept;
    bool HasOnlyNotes() const noexcept; // and no sound, as in MIDI files. What can be heard was made for them.
    const char* FormatName() const noexcept;

    // What FFmpeg knows about the file, and about one of the streams.
    const AVFormatContext& Source() const noexcept { return *m_context; }
    const AVStream& Source(size_t stream) const;

    // Frames of streams that are not selected are skipped.
    void Select(size_t stream, bool selected);

    // Subtitles that somebody is watching come before they are seen, others when it is convenient.
    void Watch(std::vector<size_t> subtitles) { m_watched = std::move(subtitles); }

    // Continues with the last key frame at or before the position. A subtitle that is seen there may have been on the
    // screen before: when somebody is watching them, that one comes first, if the file says where it is.
    void Seek(int64_t position);

    // The next frame in the order of the file, or nothing at the end.
    std::optional<Unit> Read();

    // Reads a little more while nobody is waiting, so that the ends of subtitles are known in time. Returns false when
    // there is enough, or nobody is watching any.
    bool ReadAhead();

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
        bool isSelected = false;
        BitstreamFilterPtr filter;
        std::optional<int64_t> firstTime; // of the first frame in the file, once it was read
        std::optional<int64_t> keyTime;   // of the first key frame since the last jump. See ForgetTime().
        Continuation continuation;
        AVRational rate{};            // of the pictures, if the file has no times. Then their fields are counted.
        int64_t fields = 0;           // since the beginning of the film
        bool isCounted = false;       // also if FFmpeg believes that it knows the times
        std::vector<uint8_t> palette; // the last one that came with a picture
        bool hasJumped = false;       // since the last picture
        std::unique_ptr<SubtitleConverter> subtitles;
        PacketPtr seen; // a subtitle that nobody is watching, until it is known how long it is there
    };

    struct Place
    {
        size_t stream = 0;
        int64_t timestamp = 0; // as the file counts
    };

    struct KeyFrame
    {
        int64_t time = 0;
        int64_t place = 0; // in the file
    };

    // How far a file has been read. Its streams are not at the same moment: pictures come some seconds before the sound
    // that belongs to them, and subtitles together with the sound. So the slowest one counts, unless it has paused.
    class Progress
    {
    public:
        void Add(const Unit& frame);
        std::optional<int64_t> Time() const noexcept;
        void Clear() noexcept { m_latest.clear(); }

    private:
        std::vector<int64_t> m_latest; // of every stream
    };

    void AddTrack(AVStream& stream);
    void AddSubtitles(AVStream& stream);
    void SkipAll(bool skipped) noexcept;
    void MeasureTime();
    void MeasureByTheEnd();
    bool IsLengthGuessed() const noexcept;
    bool LacksIndex() const;
    void MeasureByReading();
    std::optional<size_t> Guide() const;
    void SeekWith(size_t guide, int64_t position);
    bool JumpToKeyFrame(size_t guide, int64_t position);
    bool MoveTo(size_t guide, const KeyFrame& frame);
    bool FindKeyFrame(size_t guide);
    std::vector<Place> FindEarlierSubtitles(int64_t position) const;
    std::optional<Unit> ReadSubtitle(const Place& place, int64_t end);
    bool MoveTo(size_t guide, int64_t position);
    bool FindStart(size_t guide, int64_t position);
    void Forget();
    FormatContextPtr StartOver();
    void SkipTo(size_t guide, int64_t position);
    void ReadTo(size_t guide, int64_t position);
    bool IsWatched(size_t stream) const noexcept;
    std::optional<Unit> Next();
    void FindEnd(Unit& subtitle);
    static bool EndWith(const SubtitleConverter& converter, AVPacket& subtitle, AVPacket& next) noexcept;
    std::optional<Unit> ReadUnit();
    std::optional<Unit> ReadPacket();
    void ConvertSubtitles(const AVPacket& packet);
    void SetTimes(Track& track, AVPacket& packet) noexcept;
    void ConvertTimes(AVPacket& packet, const AVStream& stream) const noexcept;
    void CountTime(Track& track, AVPacket& packet) const noexcept;
    void KeepPalette(Track& track, AVPacket& packet) const;
    std::optional<int64_t> Now() const noexcept;
    std::optional<int64_t> FindShift(const Continuation& continuation, int64_t time) const noexcept;
    void ContinueTimes(Track& track, AVPacket& packet) noexcept;
    void ForgetTime(Track& track, AVPacket& packet) const noexcept;
    bool ReadFiltered(size_t trackIndex, AVPacket* packet);

    const Purpose m_purpose;
    std::unique_ptr<InputStream> m_input;
    const std::wstring m_url;
    FormatContextPtr m_context; // destroyed before m_input
    std::vector<Stream> m_streams;
    std::vector<SubtitleTrack> m_subtitles;
    std::vector<Track> m_tracks;   // of the streams, and then of the subtitles
    std::vector<size_t> m_watched; // subtitles
    std::deque<Unit> m_readAhead;  // while looking for a key frame, or for the end of a subtitle
    std::deque<Unit> m_converted;  // more subtitles from the last packet
    std::optional<Unit> m_next;    // what was found behind a sound that was put together
    Progress m_read;
    Progress m_delivered;
    SIZE m_film{}; // the size of its pictures
    int64_t m_duration = 0;
    int64_t m_startTime = 0;                 // of the presentation, in units of 100 ns
    std::optional<Timeline> m_timeline;      // if the times start over somewhere
    std::optional<ClusterFinder> m_clusters; // if there is no index
    std::vector<KeyFrame> m_keyFrames;       // of a film without a container, as far as it was read before
    int64_t m_knownTime = 0;                 // up to where that is
    int64_t m_latestShift = 0;               // since they have started over in one of the streams
    std::optional<int64_t> m_jumpTime = 0;   // of what comes next after a jump, if that is known
    bool m_isAtBeginning = true;             // as long as nothing was skipped
    bool m_endReached = false;
};

} // namespace lc
