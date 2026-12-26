#include "pch.h"

#include "source/demuxer.h"
#include "codecs/dolby_vision.h"
#include "common/log.h"
#include "common/text.h"
#include "source/language.h"
#include "source/program_map.h"
#include "source/stream_type.h"
#include "subtitles/subtitle_search.h"

#include <chrono>

namespace lc
{
namespace
{

std::wstring TagOf(const AVStream& stream, const char* key)
{
    const AVDictionaryEntry* entry = av_dict_get(stream.metadata, key, nullptr, 0);
    return entry ? ToWide(entry->value) : std::wstring();
}

int64_t TimeOf(const AVPacket& packet) noexcept
{
    return packet.pts != AV_NOPTS_VALUE ? packet.pts : packet.dts;
}

bool IsDvd(const AVFormatContext& context) noexcept
{
    return std::string_view(context.iformat->name) == "mpeg";
}

// The sounds and the subtitles of a DVD have numbers, in the order in which its menu has them. FFmpeg has the one in
// which it came across them. The kind of sound is in the other bits of the identifier.
int NumberOnDvd(const AVStream* stream) noexcept
{
    constexpr int kMostSounds = 8;
    switch (stream->codecpar->codec_type)
    {
    case AVMEDIA_TYPE_VIDEO:
        return -1; // there is only one
    case AVMEDIA_TYPE_AUDIO:
        return stream->id % kMostSounds;
    default:
        return stream->id;
    }
}

// FFmpeg makes a stream of a DVD when it comes across something that belongs to it. This leads it there.
void FindSubtitlesOfDvd(AVFormatContext& context)
{
    constexpr int kMostPackets = 50; // until it sees what is at the place where it was sent
    const std::map<int, int64_t> places = SearchDvdSubtitles(context);
    const PacketPtr packet = AllocatePacket();
    bool hasMoved = false;
    for (const auto& [number, place] : places)
    {
        const auto isKnown = [&] {
            const std::span streams(context.streams, context.nb_streams);
            return std::ranges::any_of(streams, [&](const AVStream* stream) { return stream->id == number; });
        };
        if (isKnown() || av_seek_frame(&context, -1, place, AVSEEK_FLAG_BYTE) < 0)
        {
            continue;
        }
        hasMoved = true;
        for (int i = 0; i < kMostPackets && !isKnown() && av_read_frame(&context, packet.get()) >= 0; ++i)
        {
            av_packet_unref(packet.get());
        }
    }
    THROW_HR_IF(E_FAIL, hasMoved && av_seek_frame(&context, -1, 0, AVSEEK_FLAG_BYTE) < 0);
}

// What two formats say about their length, and FFmpeg does not understand.
void CorrectDuration(AVFormatContext& context)
{
    if (context.nb_streams == 0)
    {
        return;
    }
    AVStream& stream = *context.streams[0];
    if (std::string_view(context.iformat->name) == "ivf")
    {
        // It counts the pictures, and FFmpeg takes that for units of time. Often they are the same, but not always. If
        // nobody has written the number, it is far too large.
        constexpr int64_t kFrameHeader = 12;
        const bool isCounted = stream.nb_frames > 0 && stream.nb_frames < avio_size(context.pb) / kFrameHeader;
        const bool isMeasured = stream.avg_frame_rate.num > 0 && stream.avg_frame_rate.den > 0;
        const AVRational rate = isMeasured ? stream.avg_frame_rate : av_guess_frame_rate(&context, &stream, nullptr);
        const bool isKnown = isCounted && rate.num > 0 && rate.den > 0;
        context.duration = isKnown ? av_rescale_q(stream.nb_frames, av_inv_q(rate), AV_TIME_BASE_Q) : AV_NOPTS_VALUE;
    }
    if (stream.codecpar->codec_id == AV_CODEC_ID_AMV && context.duration == AV_NOPTS_VALUE)
    {
        // The format for cheap players is an AVI file without anything that is not needed. It has a clock instead.
        constexpr int64_t kClock = 84;
        const int64_t position = avio_tell(context.pb);
        if (avio_seek(context.pb, kClock, SEEK_SET) == kClock)
        {
            const int64_t seconds = avio_r8(context.pb);
            const int64_t minutes = avio_r8(context.pb);
            const int64_t hours = avio_rl16(context.pb);
            context.duration = (seconds + 60 * minutes + 3600 * hours) * AV_TIME_BASE;
        }
        THROW_HR_IF(E_FAIL, avio_seek(context.pb, position, SEEK_SET) < 0);
    }
}

// Opens a container and finds out what is in it.
FormatContextPtr Open(InputStream& input, const wchar_t* url, Demuxer::Purpose purpose)
{
    FormatContextPtr context = OpenContainer(input, url);
    THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, avformat_find_stream_info(context.get(), nullptr) < 0);
    if ((context->iformat->flags & AVFMT_NOTIMESTAMPS) != 0)
    {
        // Without a container the pictures just follow each other. FFmpeg calculates how long each one is seen, but
        // from a rate that is wrong by far when the stream does not tell any. It has a better one.
        for (AVStream* stream : std::span(context->streams, context->nb_streams))
        {
            const AVRational rate = av_guess_frame_rate(context.get(), stream, nullptr);
            if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && rate.num > 0 && rate.den > 0)
            {
                stream->r_frame_rate = rate;
            }
        }
    }
    if (input.IsSeekable())
    {
        CorrectDuration(*context);
    }
    if (IsDvd(*context) && purpose == Demuxer::Purpose::Playback && input.IsSeekable() && !input.IsSlow())
    {
        FindSubtitlesOfDvd(*context);
    }
    return context;
}

// Some subtitles end after a while, even if nothing else comes.
int64_t LongestDuration(const AVPacket& subtitle) noexcept
{
    return subtitle.duration > 0 ? subtitle.duration : INT64_MAX;
}

void Shift(AVPacket& packet, int64_t time) noexcept
{
    packet.pts += packet.pts != AV_NOPTS_VALUE ? time : 0;
    packet.dts += packet.dts != AV_NOPTS_VALUE ? time : 0;
}

// Whether the pictures that come after a key frame of MPEG-1 or MPEG-2, and are shown before it, need no others.
bool IsClosedGroup(std::span<const uint8_t> keyFrame) noexcept
{
    constexpr std::array<uint8_t, 4> kGroup = {0, 0, 1, 0xb8};
    constexpr ptrdiff_t kFlags = 7; // after 25 bits with a time
    constexpr uint8_t kIsClosed = 0x40;
    const auto group = std::ranges::search(keyFrame, kGroup).begin();
    return keyFrame.end() - group > kFlags && (group[kFlags] & kIsClosed) != 0;
}

constexpr int64_t kLongestStep = 5 * kTicksPerSecond; // how far to read ahead for the end of a subtitle
constexpr int64_t kShortestStep = kTicksPerSecond / 2;
constexpr int64_t kShortestSubtitle = kTicksPerSecond / 10;
constexpr auto kPatience = std::chrono::milliseconds(50); // the player is waiting for the next picture

} // namespace

Demuxer::Demuxer(std::unique_ptr<InputStream> input, const wchar_t* url, Purpose purpose)
    : m_purpose(purpose), m_input(std::move(input)), m_url(url ? url : L""),
      m_context(Open(*m_input, m_url.c_str(), purpose))
{
    if (const int64_t beginning = FindBeginning(*m_context))
    {
        m_context.reset();
        m_input->StartAt(beginning);
        m_context = Open(*m_input, m_url.c_str(), purpose);
    }
    for (AVStream* stream : std::span(m_context->streams, m_context->nb_streams))
    {
        stream->discard = AVDISCARD_ALL;
    }
    std::vector<AVStream*> streams = PlayedStreams(*m_context);
    if (IsDvd(*m_context))
    {
        std::ranges::stable_sort(streams, {}, NumberOnDvd);
    }
    for (AVStream* stream : streams)
    {
        AddTrack(*stream);
    }
    THROW_HR_IF_MSG(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, m_tracks.empty(), "no stream that can be played");
    if (purpose == Purpose::Playback)
    {
        for (AVStream* stream : streams)
        {
            AddSubtitles(*stream);
        }
    }
    MeasureTime();
    Log(LogLevel::Info, "opened a %s file with %zu streams and %zu subtitles", FormatName(), m_streams.size(),
        m_subtitles.size());
}

// Finds out when the presentation starts, and how long it takes.
void Demuxer::MeasureTime()
{
    int64_t start = 0;
    if (m_context->start_time != AV_NOPTS_VALUE)
    {
        start = av_rescale_q(m_context->start_time, AV_TIME_BASE_Q, kTimeBase);
    }
    int64_t end = start;
    if (m_context->duration != AV_NOPTS_VALUE && m_context->duration > 0)
    {
        end += av_rescale_q(m_context->duration, AV_TIME_BASE_Q, kTimeBase);
    }
    if (FindProgram(*m_context))
    {
        // That was from the first beginning to the last end of all programs, whose clocks have nothing in common.
        // FFmpeg even believes that some of them have started over.
        std::optional<int64_t> first;
        for (const Track& track : m_tracks)
        {
            const AVStream& stream = *m_context->streams[track.index];
            if (track.subtitles || stream.start_time == AV_NOPTS_VALUE)
            {
                continue;
            }
            const int64_t time = Timeline::OnTheClock(av_rescale_q(stream.start_time, stream.time_base, kTimeBase));
            if (!first)
            {
                first = start = end = time;
            }
            const int64_t later = Timeline::OnTheClock(time - *first);
            const int64_t beginning = *first + later - (later < Timeline::kTurn / 2 ? 0 : Timeline::kTurn);
            const int64_t duration = stream.duration != AV_NOPTS_VALUE ? stream.duration : 0;
            start = std::min(start, beginning);
            end = std::max(end, beginning + av_rescale_q(duration, stream.time_base, kTimeBase));
        }
    }
    m_startTime = start;
    m_duration = end - start;

    m_timeline = Timeline::Create(*m_context);
    if (m_timeline)
    {
        m_startTime = Timeline::OnTheClock(start);
        m_timeline->BeginWith(m_startTime);
        m_duration = m_timeline->Duration();
        // The last pictures are shown some time after the last thing the clock says.
        const int64_t last = Timeline::OnTheClock(end) + m_timeline->Shifts().back() - m_startTime;
        m_duration = last > m_duration && last < m_duration + 10 * kTicksPerSecond ? last : m_duration;
    }
}

void Demuxer::AddTrack(AVStream& stream)
{
    const AVMediaType kind = stream.codecpar->codec_type;
    const bool isPicture = (stream.disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
    if ((kind != AVMEDIA_TYPE_VIDEO && kind != AVMEDIA_TYPE_AUDIO) || isPicture ||
        IsSecondDolbyVisionLayer(*stream.codecpar))
    {
        return;
    }

    Track track;
    track.index = stream.index;
    track.filter = CreateBitstreamFilter(stream);
    wil::com_ptr<IMFMediaType> type = CreateStreamType(*m_context, stream, track.filter.get());
    if (!type)
    {
        Log(LogLevel::Info, "skipping a stream with the codec %s", avcodec_get_name(stream.codecpar->codec_id));
        return;
    }
    if (kind == AVMEDIA_TYPE_VIDEO && m_film.cx == 0)
    {
        m_film = {stream.codecpar->width, stream.codecpar->height};
    }
    // In the United Kingdom, "NAR" is not a language, but the voice of a narrator.
    const std::wstring language = TagOf(stream, "language");
    const bool isNarrator = language == L"NAR";
    constexpr int kDescribed = AV_DISPOSITION_VISUAL_IMPAIRED | AV_DISPOSITION_DESCRIPTIONS;
    m_streams.push_back({
        .kind = kind == AVMEDIA_TYPE_VIDEO ? MediaKind::Video : MediaKind::Audio,
        .type = std::move(type),
        .language = isNarrator ? std::wstring() : LanguageTag(language),
        .title = TagOf(stream, "title"),
        .isDefault = (stream.disposition & AV_DISPOSITION_DEFAULT) != 0,
        .describesPictures = isNarrator || (stream.disposition & kDescribed) != 0,
    });
    m_tracks.push_back(std::move(track));
}

void Demuxer::AddSubtitles(AVStream& stream)
{
    const bool isForPrograms = (stream.disposition & AV_DISPOSITION_METADATA) != 0;
    if (stream.codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE || isForPrograms)
    {
        return;
    }
    std::vector<SubtitleLanguage> languages = ReadLanguages(stream, m_film);
    const bool canSearch = m_input->IsSeekable() && !m_input->IsSlow();
    if (languages.empty() && stream.codecpar->codec_id == AV_CODEC_ID_DVB_TELETEXT && canSearch)
    {
        languages = SearchTeletext(*m_context, stream);
    }
    if (languages.empty())
    {
        Log(LogLevel::Info, "skipping subtitles with the codec %s", avcodec_get_name(stream.codecpar->codec_id));
    }
    for (SubtitleLanguage& language : languages)
    {
        m_subtitles.push_back({
            .format = language.converter->Format(),
            .header = language.converter->Header(),
            .language = LanguageTag(ToWide(language.code.c_str())),
            .title = TagOf(stream, "title"),
            .note = std::move(language.note),
        });
        Track track;
        track.index = stream.index;
        track.subtitles = std::move(language.converter);
        m_tracks.push_back(std::move(track));
    }
}

const char* Demuxer::FormatName() const noexcept
{
    return m_context->iformat->name;
}

const AVStream& Demuxer::Source(size_t stream) const
{
    return *m_context->streams[m_tracks.at(stream).index];
}

bool Demuxer::CanSeek() const noexcept
{
    return m_input->IsSeekable() && m_duration > 0;
}

void Demuxer::Select(size_t stream, bool selected)
{
    m_tracks.at(stream).isSelected = selected;
    // Subtitles in several languages may be in the same one.
    const int index = m_tracks[stream].index;
    const bool isNeeded =
        std::ranges::any_of(m_tracks, [&](const Track& track) { return track.index == index && track.isSelected; });
    m_context->streams[index]->discard = isNeeded ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
}

// The stream that decides where to start. Only video has few key frames, so it is the one if there is some.
std::optional<size_t> Demuxer::Guide() const
{
    std::optional<size_t> guide;
    for (size_t i = 0; i < m_streams.size(); ++i)
    {
        if (m_context->streams[m_tracks[i].index]->discard == AVDISCARD_ALL)
        {
            continue;
        }
        if (m_streams[i].kind == MediaKind::Video)
        {
            return i;
        }
        if (!guide)
        {
            guide = i;
        }
    }
    return guide;
}

void Demuxer::Seek(int64_t position)
{
    const std::optional<size_t> guide = Guide();
    if (!guide)
    {
        return;
    }
    position = std::clamp<int64_t>(position, 0, m_duration);
    SeekWith(*guide, position);

    const std::vector<Place> places = FindEarlierSubtitles(position);
    if (places.empty())
    {
        return;
    }
    const auto isFrame = [&](const Unit& unit) { return unit.stream < m_streams.size(); };
    const auto first = std::ranges::find_if(m_readAhead, isFrame);
    const int64_t end = first != m_readAhead.end() ? first->packet->pos : INT64_MAX;
    std::vector<Unit> subtitles;
    for (const Place& place : places)
    {
        if (std::optional<Unit> subtitle = ReadSubtitle(place, end))
        {
            subtitles.push_back(std::move(*subtitle));
        }
    }
    SeekWith(*guide, position);
    m_readAhead.insert(m_readAhead.begin(), std::make_move_iterator(subtitles.begin()),
                       std::make_move_iterator(subtitles.end()));
}

// Where the last subtitles before the position are, unless they were found together with the frames. The index of a
// Matroska file knows that. In MP4 files every stream has an index of its own, so FFmpeg goes to the right place in
// each.
std::vector<Demuxer::Place> Demuxer::FindEarlierSubtitles(int64_t position) const
{
    constexpr int64_t kLongest = 60 * kTicksPerSecond; // that somebody needs to read one
    std::vector<Place> places;
    if (!std::string_view(FormatName()).starts_with("matroska"))
    {
        return places;
    }
    for (const size_t index : m_watched)
    {
        AVStream& stream = *m_context->streams[m_tracks.at(index).index];
        const int64_t target = av_rescale_q(position + m_startTime, kTimeBase, stream.time_base);
        const AVIndexEntry* entry =
            avformat_index_get_entry_from_timestamp(&stream, target, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
        if (!entry)
        {
            continue;
        }
        const int64_t time = av_rescale_q(entry->timestamp, stream.time_base, kTimeBase) - m_startTime;
        const bool isKnown = std::ranges::any_of(
            m_readAhead, [&](const Unit& unit) { return unit.stream == index && unit.packet->pts == time; });
        if (!isKnown && position - time < kLongest)
        {
            places.push_back({index, entry->timestamp});
        }
    }
    return places;
}

// The subtitle at a place, if it is before the given position in the file.
std::optional<Demuxer::Unit> Demuxer::ReadSubtitle(const Place& place, int64_t end)
{
    const int index = m_tracks[place.stream].index;
    if (av_seek_frame(m_context.get(), index, place.timestamp, AVSEEK_FLAG_BACKWARD) < 0)
    {
        return std::nullopt;
    }
    Forget();
    const int64_t time = av_rescale_q(place.timestamp, m_context->streams[index]->time_base, kTimeBase) - m_startTime;
    while (std::optional<Unit> unit = ReadUnit())
    {
        if (unit->packet->pos >= end)
        {
            break;
        }
        if (unit->stream == place.stream && unit->packet->pts == time)
        {
            return unit;
        }
    }
    return std::nullopt;
}

void Demuxer::SeekWith(size_t guide, int64_t position)
{
    // Sound often starts before zero, with something that only prepares the decoder.
    const int64_t beginning = std::min<int64_t>(m_tracks[guide].firstTime.value_or(0), 0);

    // Broadcast formats have no index: in them FFmpeg finds the time, but not the key frame before it.
    // Then it takes some attempts further back. They also help at the very end, where the index of some
    // files knows nothing.
    constexpr int64_t kMillisecondsBack[] = {0, 500, 1500, 4000, 10000, 25000};
    bool moved = false;
    for (const int64_t milliseconds : kMillisecondsBack)
    {
        const int64_t start = position - milliseconds * kTicksPerSecond / 1000;
        const bool isBeginning = start <= 0;
        moved = MoveTo(guide, isBeginning ? beginning : start);
        if (moved && FindStart(guide, position))
        {
            return;
        }
        if (isBeginning)
        {
            moved = false; // this close to the beginning it takes no time to read everything
            break;
        }
    }
    if (!moved)
    {
        // FFmpeg cannot find a time in every format, above all not in old ones for sound and in bare streams.
        SkipTo(guide, position);
    }
}

bool Demuxer::MoveTo(size_t guide, int64_t position)
{
    if (m_timeline)
    {
        const Timeline::Position target = m_timeline->Find(position);
        const int result = av_seek_frame(m_context.get(), -1, target.place, AVSEEK_FLAG_BYTE);
        Forget();
        m_isAtBeginning = false;
        m_latestShift = target.shift;
        m_jumpTime = target.time;
        return result >= 0;
    }
    // The units of some formats are longer than a second, and what comes after the position would be too late. The
    // times of the frames were rounded before, by less than one unit of ours.
    const int index = m_tracks[guide].index;
    const int64_t target =
        av_rescale_q_rnd(position + m_startTime + 1, kTimeBase, m_context->streams[index]->time_base, AV_ROUND_DOWN);
    int result = avformat_seek_file(m_context.get(), index, INT64_MIN, target, target, 0);
    if (result < 0)
    {
        result = av_seek_frame(m_context.get(), index, target, AVSEEK_FLAG_BACKWARD);
    }
    Forget();
    m_isAtBeginning = false;
    return result >= 0;
}

// What was read before a jump does not matter any more.
void Demuxer::Forget()
{
    m_endReached = false;
    m_readAhead.clear();
    m_converted.clear();
    m_read.Clear();
    m_delivered.Clear();
    m_latestShift = 0;
    m_jumpTime.reset();
    for (Track& track : m_tracks)
    {
        track.keyTime.reset();
        track.continuation = {};
        if (track.filter)
        {
            av_bsf_flush(track.filter.get());
        }
        if (track.subtitles)
        {
            track.subtitles->Flush();
        }
        track.seen.reset();
    }
}

// Opens the container once more, as if nothing had been read. Unlike jumping, this works with every format.
void Demuxer::StartOver()
{
    THROW_HR_IF(E_FAIL, avio_seek(m_input->Context(), 0, SEEK_SET) < 0);
    FormatContextPtr context = Open(*m_input, m_url.c_str(), m_purpose);
    for (unsigned i = 0; i < context->nb_streams; ++i)
    {
        context->streams[i]->discard = AVDISCARD_ALL;
    }
    for (const Track& track : m_tracks)
    {
        const AVStream& before = *m_context->streams[track.index];
        THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, static_cast<unsigned>(track.index) >= context->nb_streams);
        AVStream& stream = *context->streams[track.index];
        THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, stream.codecpar->codec_id != before.codecpar->codec_id);
        stream.discard = before.discard;
    }
    m_context = std::move(context);
    Forget();
    m_isAtBeginning = true;
    m_jumpTime = 0;
}

// Reads everything from the beginning, and keeps what follows the last key frame before the position.
void Demuxer::SkipTo(size_t guide, int64_t position)
{
    StartOver();
    while (std::optional<Unit> unit = ReadUnit())
    {
        const int64_t time = TimeOf(*unit->packet);
        const bool isBefore = time != AV_NOPTS_VALUE && time <= position;
        const bool isKeyFrame = (unit->packet->flags & AV_PKT_FLAG_KEY) != 0;
        if (isBefore && isKeyFrame && unit->stream == guide)
        {
            m_readAhead.clear();
        }
        m_readAhead.push_back(std::move(*unit));
        if (!isBefore)
        {
            break;
        }
    }
}

// Reads ahead to see whether everything needed for the position is there: a key frame of the pictures before it, or
// sound that starts not much later.
bool Demuxer::FindStart(size_t guide, int64_t position)
{
    const bool isVideo = m_streams[guide].kind == MediaKind::Video;
    const int64_t latest =
        std::max(isVideo ? position : position + kTicksPerSecond / 2, m_tracks[guide].firstTime.value_or(position));
    while (std::optional<Unit> unit = ReadUnit())
    {
        const bool isGuide = unit->stream == guide;
        const bool isKeyFrame = (unit->packet->flags & AV_PKT_FLAG_KEY) != 0;
        const int64_t time = TimeOf(*unit->packet);
        const bool isTooLate = isGuide && time != AV_NOPTS_VALUE && time > latest;
        const bool isStart = isGuide && isKeyFrame && !isTooLate;
        if (isStart)
        {
            // The pictures before this one need others that were skipped.
            std::erase_if(m_readAhead, [&](const Unit& each) { return each.stream == guide; });
        }
        m_readAhead.push_back(std::move(*unit));
        if (isTooLate || isStart)
        {
            return isStart;
        }
    }
    return false;
}

void Demuxer::ConvertTimes(AVPacket& packet, const AVStream& stream) const noexcept
{
    av_packet_rescale_ts(&packet, stream.time_base, kTimeBase);
    const int64_t time = packet.dts != AV_NOPTS_VALUE ? packet.dts : packet.pts;
    const bool isOnClock = m_timeline && time != AV_NOPTS_VALUE;
    Shift(packet, (isOnClock ? Timeline::OnTheClock(time) - time : 0) - m_startTime);
}

// How far the presentation has come. Nothing when that is not known after a jump.
std::optional<int64_t> Demuxer::Now() const noexcept
{
    std::optional<int64_t> now;
    for (const Track& track : m_tracks)
    {
        now = std::max(now, track.continuation.lastTime);
    }
    return now ? now : m_jumpTime;
}

// What has to be added to the time of a packet so that it goes on from the one before, or from the other streams if
// there was none. Nothing when it does not fit to anything.
std::optional<int64_t> Demuxer::FindShift(const Continuation& continuation, int64_t time) const noexcept
{
    const std::optional<int64_t> now = Now();
    const bool isFirst = !continuation.lastTime;
    const int64_t shift = isFirst ? m_latestShift : continuation.shift;
    if (isFirst && !now)
    {
        return shift;
    }
    // Streams that belong together are never far from each other in a file, and one that has paused comes back where
    // the others are.
    const auto fits = [&](int64_t candidate) {
        const bool goesOn = !isFirst && candidate == shift;
        const int64_t earliest = goesOn ? *continuation.lastTime - kTicksPerSecond / 2 : *now - 5 * kTicksPerSecond;
        const int64_t latest = *now + 10 * kTicksPerSecond;
        return time + candidate > earliest && time + candidate < latest;
    };

    // Another stream may have been the first to start over, or the clock has used all of its bits.
    for (const int64_t candidate : {shift, m_latestShift, shift + Timeline::kTurn})
    {
        if (fits(candidate))
        {
            return candidate;
        }
    }
    if (isFirst && m_timeline)
    {
        // Close to the end of a part, not all streams are in the same one.
        const auto other = std::ranges::find_if(m_timeline->Shifts(), fits);
        return other != m_timeline->Shifts().end() ? std::optional(*other) : std::nullopt;
    }
    return std::nullopt;
}

// The times of a broadcast may start over in the middle: when somebody has put two recordings together, or when a
// station switches to another studio. Players take that for something from long ago, and wait forever. So here they go
// on as if nothing had happened, also where they jump ahead by hours. A few minutes are no problem for players.
void Demuxer::ContinueTimes(Track& track, AVPacket& packet) noexcept
{
    Continuation& continuation = track.continuation;
    // No picture waits long after it was decoded. If one seems to, the reception was bad, and one of its times is
    // wrong.
    constexpr int64_t kLongestWait = 5 * kTicksPerSecond;
    if (packet.pts != AV_NOPTS_VALUE && packet.dts != AV_NOPTS_VALUE &&
        std::abs(packet.pts - packet.dts) > kLongestWait)
    {
        (FindShift(continuation, packet.dts) ? packet.pts : packet.dts) = AV_NOPTS_VALUE;
    }
    const int64_t time = packet.dts != AV_NOPTS_VALUE ? packet.dts : packet.pts;
    if (time == AV_NOPTS_VALUE)
    {
        return;
    }
    std::optional<int64_t> shift = FindShift(continuation, time);
    if (track.subtitles)
    {
        // There are too few of them to know more than the other streams do. One that does not fit has no time that
        // means anything, and the ones after it would wait for it.
        Shift(packet, shift.value_or(0));
        packet.pts = shift ? packet.pts : AV_NOPTS_VALUE;
        return;
    }
    if (!shift && continuation.doubt && std::abs(time - continuation.doubt->time) < kTicksPerSecond)
    {
        shift = continuation.doubt->shift;
    }
    if (!shift)
    {
        // Perhaps this one is just damaged. The next will tell.
        const int64_t now = Now().value_or(0);
        const int64_t step = time + continuation.shift - now;
        const bool isPause = continuation.lastTime && step >= 0 && step < Timeline::kLongestPause;
        const int64_t next = continuation.lastTime.value_or(now) + packet.duration;
        continuation.doubt = {time, isPause ? continuation.shift : next - time};
        Shift(packet, continuation.doubt->shift);
        return;
    }
    if (continuation.lastTime && *shift != continuation.shift)
    {
        m_latestShift = *shift;
    }
    continuation = {.shift = *shift, .lastTime = time + *shift};
    Shift(packet, *shift);
}

// After a jump, some pictures cannot be decoded, because they need one from before. The decoder of Windows for MPEG-2
// leaves them out, but gives their time to the next picture that has none. Few files have a time for each.
void Demuxer::ForgetTime(Track& track, AVPacket& packet) const noexcept
{
    const AVCodecID codec = m_context->streams[track.index]->codecpar->codec_id;
    if (codec != AV_CODEC_ID_MPEG1VIDEO && codec != AV_CODEC_ID_MPEG2VIDEO)
    {
        return;
    }
    if (!track.keyTime && (packet.flags & AV_PKT_FLAG_KEY) != 0)
    {
        const std::span data(packet.data, static_cast<size_t>(packet.size));
        track.keyTime = IsClosedGroup(data) ? AV_NOPTS_VALUE : packet.pts;
    }
    else if (track.keyTime && packet.pts < *track.keyTime)
    {
        packet.pts = AV_NOPTS_VALUE;
    }
}

bool Demuxer::ReadFiltered(size_t trackIndex, AVPacket* packet)
{
    const int result = av_bsf_receive_packet(m_tracks[trackIndex].filter.get(), packet);
    if (result == AVERROR(ENOMEM))
    {
        ThrowIfAvFailed(result);
    }
    return result >= 0;
}

void Demuxer::Progress::Add(const Unit& frame)
{
    m_latest.resize(std::max(m_latest.size(), frame.stream + 1), INT64_MIN);
    m_latest[frame.stream] = std::max(m_latest[frame.stream], TimeOf(*frame.packet));
}

std::optional<int64_t> Demuxer::Progress::Time() const noexcept
{
    const auto isKnown = [](int64_t time) { return time != INT64_MIN; };
    if (std::ranges::none_of(m_latest, isKnown))
    {
        return std::nullopt;
    }
    int64_t slowest = INT64_MAX;
    for (const int64_t time : m_latest)
    {
        slowest = isKnown(time) ? std::min(slowest, time) : slowest;
    }
    return std::max(slowest, std::ranges::max(m_latest) - kLongestStep);
}

bool Demuxer::IsWatched(size_t stream) const noexcept
{
    return std::ranges::find(m_watched, stream) != m_watched.end();
}

// Windows has to know how long a subtitle is seen, but many are just there until something else comes. So those that
// somebody is watching wait until that has been read, together with everything after them. The others are delivered
// afterwards.
std::optional<Demuxer::Unit> Demuxer::Read()
{
    for (size_t i = m_streams.size(); i < m_tracks.size(); ++i)
    {
        if (m_tracks[i].seen && IsWatched(i)) // somebody has just begun to watch them
        {
            m_readAhead.push_front({i, std::move(m_tracks[i].seen)});
        }
    }
    while (std::optional<Unit> unit = Next())
    {
        Track& track = m_tracks[unit->stream];
        if (!track.subtitles)
        {
            m_delivered.Add(*unit);
            ForgetTime(track, *unit->packet);
        }
        if (!track.subtitles || track.subtitles->End() == SubtitleEnd::Known)
        {
            return unit;
        }
        if (track.seen && EndWith(*track.subtitles, *track.seen, *unit->packet))
        {
            Unit before{unit->stream, std::move(track.seen)};
            m_readAhead.push_front(std::move(*unit));
            return before;
        }
        track.seen.reset();
        if (IsWatched(unit->stream))
        {
            FindEnd(*unit);
        }
        if (unit->packet->size == 0)
        {
            continue; // it was only the end of the one before
        }
        if (IsWatched(unit->stream))
        {
            return unit;
        }
        track.seen = std::move(unit->packet);
    }
    for (size_t i = m_streams.size(); i < m_tracks.size(); ++i)
    {
        if (PacketPtr last = std::move(m_tracks[i].seen))
        {
            last->duration = std::min(LongestDuration(*last), std::max(m_duration - last->pts, kTicksPerSecond));
            return Unit{i, std::move(last)};
        }
    }
    return std::nullopt;
}

// The next one in the order of the file.
std::optional<Demuxer::Unit> Demuxer::Next()
{
    if (m_readAhead.empty())
    {
        return ReadUnit();
    }
    Unit unit = std::move(m_readAhead.front());
    m_readAhead.pop_front();
    return unit;
}

bool Demuxer::ReadAhead()
{
    const std::optional<int64_t> read = m_read.Time();
    const std::optional<int64_t> delivered = m_delivered.Time();
    if (m_watched.empty() || !read || !delivered || *read - *delivered >= kLongestStep)
    {
        return false;
    }
    std::optional<Unit> unit = ReadUnit();
    if (!unit)
    {
        return false;
    }
    m_readAhead.push_back(std::move(*unit));
    return true;
}

// Looks for the end of a subtitle in what comes next. If it takes long to find out, the rest of the subtitle becomes
// another one, which comes later. The subtitle is empty afterwards if it is not worth showing.
void Demuxer::FindEnd(Unit& subtitle)
{
    const SubtitleConverter& converter = *m_tracks[subtitle.stream].subtitles;
    const auto begin = std::chrono::steady_clock::now();
    for (size_t i = 0; subtitle.packet->size > 0; ++i)
    {
        AVPacket& packet = *subtitle.packet;
        if (i == m_readAhead.size())
        {
            const int64_t longest = LongestDuration(packet);
            const int64_t passed = m_read.Time().value_or(packet.pts) - packet.pts;
            if (passed >= longest)
            {
                return;
            }
            if (passed < -2 * kLongestStep)
            {
                // Something is wrong with its time or its place. The film in between can be longer than the memory.
                packet.duration = std::min(longest, kLongestStep);
                return;
            }
            const bool isLate = std::chrono::steady_clock::now() - begin > kPatience;
            if (passed >= (isLate ? kShortestStep : kLongestStep))
            {
                PacketPtr rest = ClonePacket(packet);
                rest->pts += passed;
                rest->duration = longest != INT64_MAX ? longest - passed : 0;
                packet.duration = passed;
                m_readAhead.push_back({subtitle.stream, std::move(rest)});
                return;
            }
            std::optional<Unit> next = ReadUnit();
            if (!next)
            {
                packet.duration = std::min(longest, std::max(m_duration - packet.pts, kTicksPerSecond));
                return;
            }
            m_readAhead.push_back(std::move(*next));
        }
        Unit& later = m_readAhead[i];
        if (later.stream != subtitle.stream)
        {
            continue;
        }
        if (EndWith(converter, packet, *later.packet))
        {
            return;
        }
        subtitle.packet = std::move(later.packet);
        m_readAhead.erase(m_readAhead.begin() + static_cast<ptrdiff_t>(i));
        --i;
    }
}

// Ends a subtitle where the next one begins. Returns false if that one takes its place at once: a page of teletext is
// not complete at first, and people cannot read that fast.
bool Demuxer::EndWith(const SubtitleConverter& converter, AVPacket& subtitle, AVPacket& next) noexcept
{
    const int64_t duration = next.pts - subtitle.pts;
    if (converter.End() == SubtitleEnd::Replaced && duration < kShortestSubtitle)
    {
        next.pts = next.size > 0 ? subtitle.pts : next.pts;
        return false;
    }
    subtitle.duration = std::clamp<int64_t>(duration, 1, LongestDuration(subtitle));
    return true;
}

std::optional<Demuxer::Unit> Demuxer::ReadUnit()
{
    if (!m_converted.empty())
    {
        Unit unit = std::move(m_converted.front());
        m_converted.pop_front();
        return unit;
    }
    PacketPtr packet = AllocatePacket();
    while (!m_endReached)
    {
        const int result = av_read_frame(m_context.get(), packet.get());
        if (result == AVERROR(EAGAIN))
        {
            continue;
        }
        if (result < 0)
        {
            // The end of the file, or of what can be read of a damaged one.
            m_endReached = true;
            break;
        }
        const auto track = std::ranges::find(m_tracks, packet->stream_index, &Track::index);
        const AVStream& stream = *m_context->streams[packet->stream_index];
        if (track == m_tracks.end() || stream.discard == AVDISCARD_ALL || packet->size == 0)
        {
            av_packet_unref(packet.get());
            continue;
        }
        const auto trackIndex = static_cast<size_t>(track - m_tracks.begin());
        if (track->filter)
        {
            // The filters used here turn every packet into exactly one other.
            if (av_bsf_send_packet(track->filter.get(), packet.get()) < 0 || !ReadFiltered(trackIndex, packet.get()))
            {
                av_packet_unref(packet.get());
                continue;
            }
        }
        ConvertTimes(*packet, stream);
        if ((m_context->iformat->flags & AVFMT_TS_DISCONT) != 0)
        {
            ContinueTimes(*track, *packet);
        }
        if (track->subtitles)
        {
            ConvertSubtitles(*packet);
            av_packet_unref(packet.get());
            if (!m_converted.empty())
            {
                return ReadUnit();
            }
            continue;
        }
        if (m_isAtBeginning && !track->firstTime && TimeOf(*packet) != AV_NOPTS_VALUE)
        {
            track->firstTime = TimeOf(*packet);
        }
        Unit unit{trackIndex, std::move(packet)};
        m_read.Add(unit);
        return unit;
    }
    return std::nullopt;
}

// There may be several languages in a stream, and each has a track of its own.
void Demuxer::ConvertSubtitles(const AVPacket& packet)
{
    for (size_t i = m_streams.size(); i < m_tracks.size(); ++i)
    {
        Track& track = m_tracks[i];
        if (track.index != packet.stream_index || !track.isSelected)
        {
            continue;
        }
        for (PacketPtr& subtitle : track.subtitles->Convert(packet))
        {
            if (subtitle->pts != AV_NOPTS_VALUE)
            {
                m_converted.push_back({i, std::move(subtitle)});
            }
        }
    }
}

} // namespace lc
