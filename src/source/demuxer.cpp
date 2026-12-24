#include "pch.h"

#include "source/demuxer.h"
#include "codecs/dolby_vision.h"
#include "common/log.h"
#include "source/language.h"
#include "source/program_map.h"
#include "source/stream_type.h"

namespace lc
{
namespace
{

std::wstring FromUtf8(const char* text)
{
    if (!text || !*text)
    {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (length <= 1)
    {
        return {};
    }
    std::wstring result(static_cast<size_t>(length) - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, result.data(), length);
    return result;
}

std::wstring TagOf(const AVStream& stream, const char* key)
{
    const AVDictionaryEntry* entry = av_dict_get(stream.metadata, key, nullptr, 0);
    return entry ? FromUtf8(entry->value) : std::wstring();
}

int64_t TimeOf(const AVPacket& packet) noexcept
{
    return packet.pts != AV_NOPTS_VALUE ? packet.pts : packet.dts;
}

// Opens a container and finds out what is in it.
FormatContextPtr Open(InputStream& input, const wchar_t* url)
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
    return context;
}

void Shift(AVPacket& packet, int64_t time) noexcept
{
    packet.pts += packet.pts != AV_NOPTS_VALUE ? time : 0;
    packet.dts += packet.dts != AV_NOPTS_VALUE ? time : 0;
}

} // namespace

Demuxer::Demuxer(std::unique_ptr<InputStream> input, const wchar_t* url)
    : m_input(std::move(input)), m_url(url ? url : L""), m_context(Open(*m_input, m_url.c_str()))
{
    if (const int64_t beginning = FindBeginning(*m_context))
    {
        m_context.reset();
        m_input->StartAt(beginning);
        m_context = Open(*m_input, m_url.c_str());
    }
    for (AVStream* stream : std::span(m_context->streams, m_context->nb_streams))
    {
        stream->discard = AVDISCARD_ALL;
    }
    const std::vector<AVStream*> streams = PlayedStreams(*m_context);
    for (AVStream* stream : streams)
    {
        AddTrack(*stream);
    }
    THROW_HR_IF_MSG(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, m_tracks.empty(), "no stream that can be played");
    for (AVStream* stream : streams)
    {
        AddSubtitles(*stream);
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
    m_streams.push_back({
        .kind = kind == AVMEDIA_TYPE_VIDEO ? MediaKind::Video : MediaKind::Audio,
        .type = std::move(type),
        .language = LanguageTag(TagOf(stream, "language")),
        .title = TagOf(stream, "title"),
        .isDefault = (stream.disposition & AV_DISPOSITION_DEFAULT) != 0,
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
    Track track;
    track.index = stream.index;
    track.subtitles = SubtitleConverter::Create(*stream.codecpar);
    if (!track.subtitles)
    {
        Log(LogLevel::Info, "skipping subtitles with the codec %s", avcodec_get_name(stream.codecpar->codec_id));
        return;
    }
    m_subtitles.push_back({
        .format = track.subtitles->Format(),
        .header = track.subtitles->Header(),
        .language = LanguageTag(TagOf(stream, "language")),
        .title = TagOf(stream, "title"),
    });
    m_tracks.push_back(std::move(track));
}

const char* Demuxer::FormatName() const noexcept
{
    return m_context->iformat->name;
}

bool Demuxer::CanSeek() const noexcept
{
    return m_input->IsSeekable() && m_duration > 0;
}

void Demuxer::Select(size_t stream, bool selected)
{
    m_context->streams[m_tracks.at(stream).index]->discard = selected ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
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

void Demuxer::Seek(int64_t position, std::span<const size_t> watchedSubtitles)
{
    const std::optional<size_t> guide = Guide();
    if (!guide)
    {
        return;
    }
    position = std::clamp<int64_t>(position, 0, m_duration);
    SeekWith(*guide, position);

    const std::vector<Place> places = FindEarlierSubtitles(watchedSubtitles, position);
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
std::vector<Demuxer::Place> Demuxer::FindEarlierSubtitles(std::span<const size_t> streams, int64_t position) const
{
    constexpr int64_t kLongest = 60 * kTicksPerSecond; // that somebody needs to read one
    std::vector<Place> places;
    if (!std::string_view(FormatName()).starts_with("matroska"))
    {
        return places;
    }
    for (const size_t index : streams)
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
    m_latestShift = 0;
    m_jumpTime.reset();
    for (Track& track : m_tracks)
    {
        track.continuation = {};
        if (track.filter)
        {
            av_bsf_flush(track.filter.get());
        }
        if (track.subtitles)
        {
            track.subtitles->Flush();
        }
    }
}

// Opens the container once more, as if nothing had been read. Unlike jumping, this works with every format.
void Demuxer::StartOver()
{
    THROW_HR_IF(E_FAIL, avio_seek(m_input->Context(), 0, SEEK_SET) < 0);
    FormatContextPtr context = Open(*m_input, m_url.c_str());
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
    const int64_t earliest = isFirst ? *now - 5 * kTicksPerSecond : *continuation.lastTime - kTicksPerSecond / 2;
    const int64_t latest = *now + 10 * kTicksPerSecond;
    const auto fits = [&](int64_t candidate) { return time + candidate > earliest && time + candidate < latest; };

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
    const int64_t time = packet.dts != AV_NOPTS_VALUE ? packet.dts : packet.pts;
    if (time == AV_NOPTS_VALUE || track.subtitles) // there are too few subtitles to know
    {
        Shift(packet, continuation.lastTime ? continuation.shift : m_latestShift);
        return;
    }
    std::optional<int64_t> shift = FindShift(continuation, time);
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
        continuation.doubt = {time, isPause ? continuation.shift : now + packet.duration - time};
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

bool Demuxer::ReadFiltered(size_t trackIndex, AVPacket* packet)
{
    const int result = av_bsf_receive_packet(m_tracks[trackIndex].filter.get(), packet);
    if (result == AVERROR(ENOMEM))
    {
        ThrowIfAvFailed(result);
    }
    return result >= 0;
}

std::optional<Demuxer::Unit> Demuxer::Read()
{
    if (!m_readAhead.empty())
    {
        Unit unit = std::move(m_readAhead.front());
        m_readAhead.pop_front();
        return unit;
    }
    return ReadUnit();
}

std::optional<Demuxer::Unit> Demuxer::ReadUnit()
{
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
            packet = track->subtitles->Convert(std::move(packet));
            if (!packet)
            {
                packet = AllocatePacket();
                continue;
            }
        }
        if (m_isAtBeginning && !track->firstTime && TimeOf(*packet) != AV_NOPTS_VALUE)
        {
            track->firstTime = TimeOf(*packet);
        }
        return Unit{trackIndex, std::move(packet)};
    }
    return std::nullopt;
}

} // namespace lc
