#include "pch.h"

#include "source/demuxer.h"
#include "codecs/dolby_vision.h"
#include "common/log.h"
#include "common/text.h"
#include "midi/performance.h"
#include "source/language.h"
#include "source/program_map.h"
#include "source/stream_type.h"
#include "subtitles/subtitle_search.h"

#include <chrono>
#include <set>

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

bool IsRealMedia(const AVFormatContext& context) noexcept
{
    return std::string_view(context.iformat->name) == "rm";
}

// Whether the times may start over or jump in the middle. FFmpeg does not say that of RealMedia.
bool HasUncertainTimes(const AVFormatContext& context) noexcept
{
    return (context.iformat->flags & AVFMT_TS_DISCONT) != 0 || IsRealMedia(context);
}

// Where to begin with a recording, if not at its beginning.
int64_t FindFilm(const AVFormatContext& context)
{
    if (const int64_t beginning = FindBeginning(context))
    {
        return beginning;
    }
    // FFmpeg knows about pictures that were announced too late, but not what is in them.
    const auto isFilm = [](const AVStream* stream) {
        return stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && stream->codecpar->width > 0;
    };
    const bool isBroadcast = std::string_view(context.iformat->name) == "mpegts";
    const bool hasFilm = std::ranges::any_of(std::span(context.streams, context.nb_streams), isFilm);
    return isBroadcast && !hasFilm ? FindTableChanges(context).pictures : 0;
}

// A Flash file is a program with drawings, and only a film if there is one in it. FFmpeg gives the number of the file
// to films and to noises, and negative ones to everything else: -1 to the sound that goes with the film. A film that
// nobody can show is none.
std::vector<AVStream*> FindFilmInFlash(const AVFormatContext& context)
{
    std::vector<AVStream*> streams;
    bool hasFilm = false;
    for (AVStream* stream : std::span(context.streams, context.nb_streams))
    {
        const bool isFilm = stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && stream->id >= 0 &&
                            FindCodec(stream->codecpar->codec_id) != nullptr;
        const bool isItsSound = stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && stream->id == -1;
        if (isFilm || isItsSound)
        {
            streams.push_back(stream);
        }
        hasFilm = hasFilm || isFilm;
    }
    return hasFilm ? streams : std::vector<AVStream*>();
}

// RealMedia files for slow and for fast connections have the film once for each of them. What people have downloaded
// with one of these still lists the others, but there is nothing in them. The best one that is there is enough.
std::vector<AVStream*> FindBestFilm(const AVFormatContext& context, const std::set<int>& filled)
{
    std::vector<AVStream*> streams;
    for (const AVMediaType kind : {AVMEDIA_TYPE_VIDEO, AVMEDIA_TYPE_AUDIO})
    {
        AVStream* best = nullptr;
        for (AVStream* stream : std::span(context.streams, context.nb_streams))
        {
            const AVCodecParameters& parameters = *stream->codecpar;
            const bool isBetter = !best || parameters.bit_rate > best->codecpar->bit_rate;
            if (parameters.codec_type == kind && isBetter && filled.contains(stream->index))
            {
                best = stream;
            }
        }
        if (best)
        {
            streams.push_back(best);
        }
    }
    return streams;
}

// Whether a RealMedia file has more than one film or sound.
bool HasChoice(const AVFormatContext& context) noexcept
{
    const auto count = [&](AVMediaType kind) {
        const auto isSuch = [&](const AVStream* stream) { return stream->codecpar->codec_type == kind; };
        return std::ranges::count_if(std::span(context.streams, context.nb_streams), isSuch);
    };
    return IsRealMedia(context) && (count(AVMEDIA_TYPE_VIDEO) > 1 || count(AVMEDIA_TYPE_AUDIO) > 1);
}

// The streams with something at the beginning. This reads on.
std::set<int> FindFilledStreams(AVFormatContext& context)
{
    constexpr int kMostPackets = 1000; // the sound comes in large pieces, and each is split into many
    std::set<int> streams;
    const PacketPtr packet = AllocatePacket();
    for (int i = 0; i < kMostPackets && av_read_frame(&context, packet.get()) >= 0; ++i)
    {
        streams.insert(packet->stream_index);
        av_packet_unref(packet.get());
    }
    return streams;
}

// Whether a picture needs others. An AVI file without an index does not say that, and FFmpeg only finds it out for
// MPEG-4. In what Microsoft has made of it, and in H.264, it is not hard to see.
bool NeedsOthers(AVCodecID codec, std::span<const uint8_t> picture) noexcept
{
    constexpr std::array<uint8_t, 3> kStart = {0, 0, 1};
    constexpr int kIndependent = 5;
    if (picture.empty())
    {
        return true;
    }
    switch (codec)
    {
    case AV_CODEC_ID_MSMPEG4V2:
    case AV_CODEC_ID_MSMPEG4V3:
    case AV_CODEC_ID_WMV1:
        return picture[0] >> 6 != 0;
    case AV_CODEC_ID_WMV2:
        return picture[0] >> 7 != 0;
    case AV_CODEC_ID_H264:
        for (auto rest = std::span(std::ranges::search(picture, kStart).end(), picture.end()); !rest.empty();
             rest = std::span(std::ranges::search(rest, kStart).end(), rest.end()))
        {
            const int kind = rest[0] & 0x1f;
            if (kind >= 1 && kind <= kIndependent)
            {
                return kind != kIndependent;
            }
        }
        return true;
    default:
        return false;
    }
}

// Whether a decoder accepts the headers of a stream. Players show nothing at all of a film whose sound cannot be
// decoded. FFmpeg has already looked into those with pictures, unless there was something wrong.
bool CanBeDecoded(const AVCodecParameters& parameters)
{
    const AVCodec* decoder = avcodec_find_decoder(parameters.codec_id);
    const bool wasSeen = parameters.codec_type == AVMEDIA_TYPE_VIDEO && parameters.format != -1;
    if (wasSeen || !decoder)
    {
        return true;
    }
    const CodecContextPtr context(avcodec_alloc_context3(decoder));
    THROW_IF_NULL_ALLOC(context.get());
    context->thread_count = 1;
    return avcodec_parameters_to_context(context.get(), &parameters) >= 0 &&
           avcodec_open2(context.get(), decoder, nullptr) >= 0;
}

// Uncompressed sound that can be put together byte by byte.
bool IsPlainSound(const AVCodecParameters& parameters) noexcept
{
    const bool isPcm = parameters.codec_id >= AV_CODEC_ID_FIRST_AUDIO && parameters.codec_id < AV_CODEC_ID_ADPCM_IMA_QT;
    return isPcm && av_get_bits_per_sample(parameters.codec_id) > 0 &&
           !av_sample_fmt_is_planar(static_cast<AVSampleFormat>(parameters.format));
}

// The sounds and the subtitles of a DVD have numbers, in the order in which its menu has them. FFmpeg has the one in
// which it came across them. The kind of sound is in the other bits of the identifier. The film comes first. A Video CD
// also has photos, which are pictures with higher numbers.
int NumberOnDvd(const AVStream* stream) noexcept
{
    constexpr int kMostSounds = 8;
    constexpr int kBehindAllPictures = 0x200;
    switch (stream->codecpar->codec_type)
    {
    case AVMEDIA_TYPE_VIDEO:
        return stream->id - kBehindAllPictures;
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

// What some formats say about their length, and FFmpeg does not understand.
void CorrectDuration(AVFormatContext& context)
{
    if (context.nb_streams == 0)
    {
        return;
    }
    AVStream& stream = *context.streams[0];
    const int64_t size = avio_size(context.pb);
    const bool isSizeKnown = size > 0;
    if (isSizeKnown && std::string_view(context.iformat->name) == "avi")
    {
        // Programs write a number that is far too large, and the right one when a recording is finished.
        constexpr int64_t kFrameHeader = 8;
        const auto isImpossible = [&](const AVStream* each) {
            return each->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && each->nb_frames > size / kFrameHeader;
        };
        if (std::ranges::any_of(std::span(context.streams, context.nb_streams), isImpossible))
        {
            context.duration = AV_NOPTS_VALUE;
        }
    }
    if (isSizeKnown && std::string_view(context.iformat->name) == "rm")
    {
        // Who has recorded something live may have got a moment from the beginning and the rest from hours later.
        int64_t bitsPerSecond = 0;
        for (const AVStream* each : std::span(context.streams, context.nb_streams))
        {
            bitsPerSecond = std::max(bitsPerSecond, each->codecpar->bit_rate);
        }
        constexpr int64_t kImpossible = 10;
        const int64_t longest = bitsPerSecond > 0 ? kImpossible * 8 * size / bitsPerSecond : INT64_MAX;
        if (context.duration != AV_NOPTS_VALUE && context.duration / AV_TIME_BASE > longest)
        {
            context.duration = AV_NOPTS_VALUE;
        }
    }
    if (std::string_view(context.iformat->name) == "asf" && context.duration < AV_TIME_BASE / 10)
    {
        context.duration = AV_NOPTS_VALUE; // the header was written before the film
    }
    if (std::string_view(context.iformat->name) == "ivf")
    {
        // It counts the pictures, and FFmpeg takes that for units of time. Often they are the same, but not always. If
        // nobody has written the number, it is far too large. With AV2 there can be several pictures in a packet, and
        // some programs count these and others those.
        constexpr int64_t kFrameHeader = 12;
        const bool isCounted = stream.nb_frames > 0 && stream.nb_frames < size / kFrameHeader &&
                               stream.codecpar->codec_id != AV_CODEC_ID_AV2;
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

// The pictures of Dirac have numbers, and FFmpeg takes them for times.
bool HasOnlyNumbers(const AVStream& stream) noexcept
{
    return stream.codecpar->codec_id == AV_CODEC_ID_DIRAC;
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

// Some pictures of MPEG-2 are seen for three fields instead of two.
AVRational FieldOf(AVRational rate) noexcept
{
    return av_inv_q(av_mul_q(rate, {2, 1}));
}

// Formats in which every picture begins with something that is nowhere else. In others, whoever starts to read in the
// middle does not find the next one.
bool CanBeginAnywhere(AVCodecID codec) noexcept
{
    switch (codec)
    {
    case AV_CODEC_ID_H264:
    case AV_CODEC_ID_HEVC:
    case AV_CODEC_ID_VVC:
    case AV_CODEC_ID_MPEG1VIDEO:
    case AV_CODEC_ID_MPEG2VIDEO:
    case AV_CODEC_ID_MPEG4:
    case AV_CODEC_ID_VC1:
    case AV_CODEC_ID_CAVS:
    case AV_CODEC_ID_MJPEG:
        return true;
    default:
        return false;
    }
}

constexpr int64_t kLongestStep = 5 * kTicksPerSecond; // how far to read ahead for the end of a subtitle
constexpr int64_t kShortestStep = kTicksPerSecond / 2;
constexpr int64_t kShortestSubtitle = kTicksPerSecond / 10;
constexpr auto kPatience = std::chrono::milliseconds(50); // the player is waiting for the next picture

} // namespace

Demuxer::Demuxer(std::unique_ptr<InputStream> input, const wchar_t* url, Purpose purpose)
    : m_purpose(purpose), m_input(PerformNotes(std::move(input), purpose == Purpose::Playback)), m_url(url ? url : L""),
      m_context(Open(*m_input, m_url.c_str(), purpose))
{
    THROW_HR_IF_MSG(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, IsLocked(*m_context), "the file is protected");
    if (const int64_t beginning = FindFilm(*m_context))
    {
        m_context.reset();
        m_input->StartAt(beginning);
        m_context = Open(*m_input, m_url.c_str(), purpose);
    }
    std::set<int> filled;
    if (m_input->IsSeekable() && HasChoice(*m_context))
    {
        filled = FindFilledStreams(*m_context);
        StartOver();
    }
    for (AVStream* stream : std::span(m_context->streams, m_context->nb_streams))
    {
        stream->discard = AVDISCARD_ALL;
    }
    const bool isFlash = std::string_view(m_context->iformat->name) == "swf";
    std::vector<AVStream*> streams = isFlash           ? FindFilmInFlash(*m_context)
                                     : !filled.empty() ? FindBestFilm(*m_context, filled)
                                                       : PlayedStreams(*m_context);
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
    const bool canLookAround = m_input->IsSeekable() && !m_input->IsSlow();
    const bool isPiece = std::string_view(FormatName()) == "asf" && m_startTime > kTicksPerSecond;
    if (canLookAround && (isPiece || WasLive(*m_context)))
    {
        MeasureByTheEnd();
    }
    else if (canLookAround && (IsLengthGuessed() || LacksIndex()))
    {
        MeasureByReading();
    }
    else if (m_tracks.front().rate.num > 0 && IsLengthGuessed())
    {
        m_duration = 0; // A film without a container often says how much data it needs, but that is only a limit.
    }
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
    // What was cut out of a film may still have the length of all of it.
    const bool isPiece = start > kTicksPerSecond;
    if ((end == start || isPiece) && m_input->IsSeekable() && !m_input->IsSlow())
    {
        if (auto clusters = ClusterFinder::Create(*m_context, isPiece))
        {
            const bool hasLength = end > start; // and with that an index
            const AVRational unit = m_context->streams[m_tracks.front().index]->time_base;
            end = std::max(start, av_rescale_q(clusters->End(), unit, kTimeBase));
            m_clusters = hasLength ? std::nullopt : std::move(clusters);
        }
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

// Whoever records a broadcast writes the header before he knows how long it takes. But the last packets have times.
void Demuxer::MeasureByTheEnd()
{
    constexpr int64_t kEnd = 1024 * 1024;
    const int64_t place = std::max<int64_t>(avio_size(m_context->pb) - kEnd, 0);
    const PacketPtr packet = AllocatePacket();
    int64_t end = 0;
    SkipAll(false);
    if (av_seek_frame(m_context.get(), -1, place, AVSEEK_FLAG_BYTE) >= 0)
    {
        while (av_read_frame(m_context.get(), packet.get()) >= 0)
        {
            const auto unref = wil::scope_exit([&] { av_packet_unref(packet.get()); });
            const auto track = std::ranges::find(m_tracks, packet->stream_index, &Track::index);
            if (track != m_tracks.end())
            {
                SetTimes(*track, *packet);
                const int64_t time = TimeOf(*packet);
                end = std::max(end, time != AV_NOPTS_VALUE ? time + packet->duration : 0);
            }
        }
    }
    SkipAll(true);
    StartOver();
    m_duration = end > 0 ? end : m_duration;
}

// Whether the file does not say how long it takes. FFmpeg then calculates that from the data that the first seconds
// need, and is often wrong.
bool Demuxer::IsLengthGuessed() const noexcept
{
    return m_duration == 0 || m_context->duration_estimation_method == AVFMT_DURATION_FROM_BITRATE;
}

// Whether nobody has finished an AVI file, or its end is missing. There would be the index. That of FFmpeg ends where
// it has stopped to look at the beginning.
bool Demuxer::LacksIndex() const
{
    const auto film = std::ranges::find(m_streams, MediaKind::Video, &Stream::kind);
    if (std::string_view(FormatName()) != "avi" || film == m_streams.end())
    {
        return false;
    }
    AVStream* stream = m_context->streams[m_tracks[static_cast<size_t>(film - m_streams.begin())].index];
    const int count = avformat_index_get_entries_count(stream);
    const int64_t last = count > 0 ? avformat_index_get_entry(stream, count - 1)->timestamp : 0;
    return av_rescale_q(last, stream->time_base, kTimeBase) < m_duration / 2;
}

// For some files there is no other way to know how long they are, or where something is in them. FFmpeg makes an index
// of what it comes across, which helps to find the way later. If it takes too long, the length stays what the file
// says, or is calculated from the part that was read.
void Demuxer::MeasureByReading()
{
    constexpr int64_t kPartHeader = 8; // the packets of an AVI file begin behind it
    constexpr int64_t kLongestGap = 3600 * kTicksPerSecond;
    using Clock = std::chrono::steady_clock;
    const bool isGuessed = IsLengthGuessed();
    const bool isOnlyFilm = m_tracks.size() == 1 && m_tracks.front().rate.num > 0;
    const auto patience = std::chrono::milliseconds(m_purpose != Purpose::Playback ? 100 : isGuessed ? 500 : 1000);
    const auto limit = Clock::now() + patience;
    SkipAll(false);
    const PacketPtr packet = AllocatePacket();
    const bool isAvi = std::string_view(FormatName()) == "avi";
    std::set<int64_t> dependent; // the places of pictures that need others
    std::vector<KeyFrame> keyFrames;
    int64_t end = 0;
    int64_t place = 0;
    bool isComplete = false; // or as far as a damaged file can be read
    while (!isComplete && Clock::now() < limit)
    {
        const int result = av_read_frame(m_context.get(), packet.get());
        const auto unref = wil::scope_exit([&] { av_packet_unref(packet.get()); });
        isComplete = result < 0 && result != AVERROR(EAGAIN);
        const auto track = std::ranges::find(m_tracks, packet->stream_index, &Track::index);
        if (result < 0 || track == m_tracks.end())
        {
            continue;
        }
        SetTimes(*track, *packet);
        const int64_t time = TimeOf(*packet);
        if (isAvi && NeedsOthers(m_context->streams[track->index]->codecpar->codec_id,
                                 {packet->data, static_cast<size_t>(packet->size)}))
        {
            dependent.insert(packet->pos - kPartHeader);
        }
        const bool isDamaged = time == AV_NOPTS_VALUE || time > end + kLongestGap;
        end = std::max(end, isDamaged ? 0 : time + packet->duration);
        place = std::max(place, packet->pos + packet->size);
        if (isOnlyFilm && (packet->flags & AV_PKT_FLAG_KEY) != 0 && time != AV_NOPTS_VALUE && packet->pos >= 0)
        {
            keyFrames.push_back({time, packet->pos});
        }
    }
    SkipAll(true);
    const FormatContextPtr read = StartOver();
    if (isComplete && end > 0)
    {
        m_duration = end;
    }
    else if (isGuessed && end > 0 && place > 0)
    {
        m_duration = av_rescale(end, avio_size(m_context->pb), place);
    }
    if (isOnlyFilm)
    {
        m_keyFrames = std::move(keyFrames);
        m_knownTime = isComplete ? INT64_MAX : end;
    }
    for (const Track& track : m_tracks)
    {
        AVStream* stream = read->streams[track.index];
        for (int i = 0; i < avformat_index_get_entries_count(stream); ++i)
        {
            const AVIndexEntry& entry = *avformat_index_get_entry(stream, i);
            const int flags = dependent.contains(entry.pos) ? entry.flags & ~AVINDEX_KEYFRAME : entry.flags;
            av_add_index_entry(m_context->streams[track.index], entry.pos, entry.timestamp, entry.size,
                               entry.min_distance, flags);
        }
    }
}

// Whether FFmpeg leaves out the packets of all streams.
void Demuxer::SkipAll(bool skipped) noexcept
{
    for (const Track& track : m_tracks)
    {
        m_context->streams[track.index]->discard = skipped ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
    }
}

Demuxer::Stream Demuxer::Describe(const AVStream& stream)
{
    // In the United Kingdom, "NAR" is not a language, but the voice of a narrator.
    const std::wstring language = TagOf(stream, "language");
    const bool isNarrator = language == L"NAR";
    constexpr int kDescribed = AV_DISPOSITION_VISUAL_IMPAIRED | AV_DISPOSITION_DESCRIPTIONS;
    return {
        .kind = stream.codecpar->codec_type == AVMEDIA_TYPE_VIDEO ? MediaKind::Video : MediaKind::Audio,
        .language = isNarrator ? std::wstring() : LanguageTag(language),
        .title = TagOf(stream, "title"),
        .isDefault = (stream.disposition & AV_DISPOSITION_DEFAULT) != 0,
        .describesPictures = isNarrator || (stream.disposition & kDescribed) != 0,
    };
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
    try
    {
        track.filter = CreateBitstreamFilter(stream);
    }
    catch (const wil::ResultException&) // The headers are damaged. Perhaps the other streams are not.
    {
        Log(LogLevel::Info, "skipping a stream with damaged headers");
        return;
    }
    if (kind == AVMEDIA_TYPE_VIDEO && (m_context->iformat->flags & AVFMT_NOTIMESTAMPS) != 0)
    {
        track.rate = stream.r_frame_rate.den > 0 ? stream.r_frame_rate : AVRational{};
        track.isCounted = HasOnlyNumbers(stream);
    }
    wil::com_ptr<IMFMediaType> type = CreateStreamType(*m_context, stream, track.filter.get());
    if (!type || !CanBeDecoded(*stream.codecpar))
    {
        Log(LogLevel::Info, "skipping a stream with the codec %s", avcodec_get_name(stream.codecpar->codec_id));
        return;
    }
    if (kind == AVMEDIA_TYPE_VIDEO && m_film.cx == 0)
    {
        m_film = {stream.codecpar->width, stream.codecpar->height};
    }
    m_streams.push_back(Describe(stream));
    m_streams.back().type = std::move(type);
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

bool Demuxer::HasOnlyNotes() const noexcept
{
    return IsPerformance(*m_input);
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
    const bool hasPalette = m_context->streams[m_tracks[*guide].index]->codecpar->format == AV_PIX_FMT_PAL8;
    if (hasPalette && m_tracks[*guide].palette.empty())
    {
        // It comes with the first picture, so somebody has to see that one before it is skipped.
        for (auto unit = ReadUnit(); unit && unit->stream != *guide; unit = ReadUnit())
        {
        }
    }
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

    if (JumpToKeyFrame(guide, position))
    {
        return;
    }
    if (m_tracks[guide].fields > 0)
    {
        SkipTo(guide, position); // FFmpeg does not know the times that we have counted
        return;
    }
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
    if (m_clusters)
    {
        // As if there were an index, with an entry for this place. FFmpeg looks for the key frame from there on.
        const ClusterFinder::Cluster cluster = m_clusters->Find(target);
        av_add_index_entry(m_context->streams[index], cluster.place, cluster.time, 0, 0, AVINDEX_KEYFRAME);
    }
    int result = avformat_seek_file(m_context.get(), index, INT64_MIN, target, target, 0);
    if (result < 0)
    {
        result = av_seek_frame(m_context.get(), index, target, AVSEEK_FLAG_BACKWARD);
    }
    Forget();
    m_isAtBeginning = false;
    return result >= 0;
}

// A film without a container has no index but the one that was made while it was opened. What comes later is looked for
// where it should be if there were as much data for every second.
bool Demuxer::JumpToKeyFrame(size_t guide, int64_t position)
{
    const auto next = std::ranges::upper_bound(m_keyFrames, position, {}, &KeyFrame::time);
    if (next == m_keyFrames.begin())
    {
        return false;
    }
    const KeyFrame known = *std::prev(next);
    if (position < m_knownTime)
    {
        return MoveTo(guide, known) && FindKeyFrame(guide);
    }
    if (CanBeginAnywhere(Source(guide).codecpar->codec_id))
    {
        constexpr int64_t kSecondsBack[] = {0, 1, 4, 16, 64}; // near the end there may be no key frame any more
        for (const int64_t seconds : kSecondsBack)
        {
            const int64_t time = std::max<int64_t>(position - seconds * kTicksPerSecond, 0);
            const KeyFrame guess{time, av_rescale(time, avio_size(m_context->pb), m_duration)};
            if (guess.place <= known.place || !MoveTo(guide, guess))
            {
                break;
            }
            if (FindKeyFrame(guide))
            {
                return true;
            }
        }
    }
    if (!MoveTo(guide, known))
    {
        return false;
    }
    ReadTo(guide, position);
    return true;
}

// Goes on at a place in the file. From there, the pictures are counted.
bool Demuxer::MoveTo(size_t guide, const KeyFrame& frame)
{
    const bool hasMoved = av_seek_frame(m_context.get(), -1, frame.place, AVSEEK_FLAG_BYTE) >= 0;
    Forget();
    m_isAtBeginning = false;
    Track& track = m_tracks[guide];
    track.fields = av_rescale_q(frame.time, kTimeBase, FieldOf(track.rate));
    track.isCounted = true;
    return hasMoved;
}

// Leaves out what cannot be decoded, without counting it.
bool Demuxer::FindKeyFrame(size_t guide)
{
    constexpr int kMostPictures = 1000;
    const int64_t fields = m_tracks[guide].fields;
    for (int i = 0; i < kMostPictures; ++i)
    {
        m_tracks[guide].fields = fields;
        std::optional<Unit> unit = ReadUnit();
        if (!unit)
        {
            return false;
        }
        if ((unit->packet->flags & AV_PKT_FLAG_KEY) != 0)
        {
            m_readAhead.push_back(std::move(*unit));
            return true;
        }
    }
    return false;
}

// What was read before a jump does not matter any more.
void Demuxer::Forget()
{
    m_endReached = false;
    m_readAhead.clear();
    m_converted.clear();
    m_next.reset();
    m_read.Clear();
    m_delivered.Clear();
    m_latestShift = 0;
    m_jumpTime.reset();
    for (Track& track : m_tracks)
    {
        track.keyTime.reset();
        track.continuation = {};
        track.hasJumped = true;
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

// Opens the container once more, as if nothing had been read. Unlike jumping, this works with every format. Returns the
// one before.
FormatContextPtr Demuxer::StartOver()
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
    std::swap(m_context, context);
    Forget();
    for (Track& track : m_tracks)
    {
        track.fields = 0;
        track.isCounted = track.rate.num > 0 && HasOnlyNumbers(*m_context->streams[track.index]);
    }
    m_isAtBeginning = true;
    m_jumpTime = 0;
    return context;
}

// Reads everything from the beginning.
void Demuxer::SkipTo(size_t guide, int64_t position)
{
    StartOver();
    ReadTo(guide, position);
}

// Keeps what follows the last key frame before the position.
void Demuxer::ReadTo(size_t guide, int64_t position)
{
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

void Demuxer::SetTimes(Track& track, AVPacket& packet) noexcept
{
    ConvertTimes(packet, *m_context->streams[track.index]);
    CountTime(track, packet);
    if (HasUncertainTimes(*m_context))
    {
        ContinueTimes(track, packet);
    }
}

void Demuxer::ConvertTimes(AVPacket& packet, const AVStream& stream) const noexcept
{
    av_packet_rescale_ts(&packet, stream.time_base, kTimeBase);
    const int64_t time = packet.dts != AV_NOPTS_VALUE ? packet.dts : packet.pts;
    const bool isOnClock = m_timeline && time != AV_NOPTS_VALUE;
    Shift(packet, (isOnClock ? Timeline::OnTheClock(time) - time : 0) - m_startTime);
}

// In a film without a container the pictures just follow each other in the order in which they are decoded. As in an
// AVI file, that is all that is known about when they are shown, unless they never change places.
void Demuxer::CountTime(Track& track, AVPacket& packet) const noexcept
{
    if (track.rate.num <= 0 || (TimeOf(packet) != AV_NOPTS_VALUE && !track.isCounted))
    {
        return;
    }
    const AVCodecParameters& parameters = *m_context->streams[track.index]->codecpar;
    const AVRational field = FieldOf(track.rate);
    const bool isMpeg2 = parameters.codec_id == AV_CODEC_ID_MPEG2VIDEO && packet.duration > 0;
    const int64_t fields = isMpeg2 ? std::clamp<int64_t>(av_rescale_q(packet.duration, kTimeBase, field), 1, 6) : 2;
    packet.dts = av_rescale_q(track.fields, field, kTimeBase);
    track.fields += fields;
    packet.duration = av_rescale_q(track.fields, field, kTimeBase) - packet.dts;
    packet.pts = parameters.video_delay == 0 ? packet.dts : AV_NOPTS_VALUE;
}

// A file with pictures of 256 colours says what these are when it begins, and when they change. After a jump the
// decoder has to be told again, because it may be a new one.
void Demuxer::KeepPalette(Track& track, AVPacket& packet) const
{
    size_t size = 0;
    if (const uint8_t* palette = av_packet_get_side_data(&packet, AV_PKT_DATA_PALETTE, &size))
    {
        track.palette.assign(palette, palette + size);
    }
    else if (track.hasJumped && !track.palette.empty())
    {
        uint8_t* copy = av_packet_new_side_data(&packet, AV_PKT_DATA_PALETTE, track.palette.size());
        THROW_IF_NULL_ALLOC(copy);
        std::ranges::copy(track.palette, copy);
    }
    track.hasJumped = false;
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
// on as if nothing had happened, also where they jump ahead by hours. In a broadcast there may have been nothing for a
// few minutes, but a recording of web radio does not wait.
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
        const bool isBroadcast = IsDvd(*m_context) || std::string_view(FormatName()) == "mpegts";
        // Perhaps this one is just damaged. The next will tell.
        const int64_t now = Now().value_or(0);
        const int64_t step = time + continuation.shift - now;
        const bool isPause = isBroadcast && continuation.lastTime && step >= 0 && step < Timeline::kLongestPause;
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

// Some old QuickTime files have a frame for every single sample of uncompressed sound. Nobody could deliver so many in
// time, so they are put together here.
std::optional<Demuxer::Unit> Demuxer::ReadUnit()
{
    constexpr int64_t kShort = kTicksPerSecond / 1000;
    constexpr int64_t kLong = kTicksPerSecond / 20;
    constexpr int64_t kRounding = 10;
    std::optional<Unit> unit = m_next ? std::exchange(m_next, std::nullopt) : ReadPacket();
    if (!unit || unit->packet->duration >= kShort || unit->packet->pts == AV_NOPTS_VALUE ||
        !IsPlainSound(*m_context->streams[m_tracks[unit->stream].index]->codecpar))
    {
        return unit;
    }
    AVPacket& sound = *unit->packet;
    while (sound.duration < kLong)
    {
        m_next = ReadPacket();
        if (!m_next || m_next->stream != unit->stream ||
            std::abs(m_next->packet->pts - sound.pts - sound.duration) > kRounding)
        {
            break;
        }
        const AVPacket& more = *m_next->packet;
        const int size = sound.size;
        ThrowIfAvFailed(av_grow_packet(&sound, more.size));
        std::copy_n(more.data, more.size, sound.data + size);
        sound.duration = more.pts + more.duration - sound.pts;
        m_next.reset();
    }
    return unit;
}

std::optional<Demuxer::Unit> Demuxer::ReadPacket()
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
            // It has put new headers into the stream. In the other place, they would only confuse the decoder.
            av_packet_side_data_remove(packet->side_data, &packet->side_data_elems, AV_PKT_DATA_NEW_EXTRADATA);
        }
        SetTimes(*track, *packet);
        if (track->subtitles)
        {
            ConvertSubtitles(*packet);
            av_packet_unref(packet.get());
            if (!m_converted.empty())
            {
                return ReadPacket();
            }
            continue;
        }
        if (m_isAtBeginning && !track->firstTime && TimeOf(*packet) != AV_NOPTS_VALUE)
        {
            track->firstTime = TimeOf(*packet);
        }
        KeepPalette(*track, *packet);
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
