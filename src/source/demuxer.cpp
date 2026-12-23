#include "pch.h"

#include "source/demuxer.h"
#include "common/log.h"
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

} // namespace

Demuxer::Demuxer(std::unique_ptr<InputStream> input, const wchar_t* url)
    : m_input(std::move(input)), m_context(OpenContainer(*m_input, url))
{
    AVFormatContext* context = m_context.get();
    THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, avformat_find_stream_info(context, nullptr) < 0);

    for (unsigned i = 0; i < context->nb_streams; ++i)
    {
        AddTrack(*context->streams[i]);
    }
    THROW_HR_IF_MSG(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, m_tracks.empty(), "no stream that can be played");

    if (context->duration != AV_NOPTS_VALUE && context->duration > 0)
    {
        m_duration = av_rescale_q(context->duration, AV_TIME_BASE_Q, kTimeBase);
    }
    if (context->start_time != AV_NOPTS_VALUE)
    {
        m_startTime = av_rescale_q(context->start_time, AV_TIME_BASE_Q, kTimeBase);
    }
    Log(LogLevel::Info, "opened a %s file with %zu streams", context->iformat->name, m_tracks.size());
}

void Demuxer::AddTrack(AVStream& stream)
{
    stream.discard = AVDISCARD_ALL;
    const AVMediaType kind = stream.codecpar->codec_type;
    const bool isPicture = (stream.disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
    if ((kind != AVMEDIA_TYPE_VIDEO && kind != AVMEDIA_TYPE_AUDIO) || isPicture)
    {
        return;
    }

    Track track;
    track.index = stream.index;
    track.filter = CreateBitstreamFilter(stream);
    const AVCodecParameters& parameters = track.filter ? *track.filter->par_out : *stream.codecpar;
    wil::com_ptr<IMFMediaType> type = CreateStreamType(*m_context, stream, parameters);
    if (!type)
    {
        Log(LogLevel::Info, "skipping a stream with the codec %s", avcodec_get_name(parameters.codec_id));
        return;
    }
    m_streams.push_back({
        .kind = kind == AVMEDIA_TYPE_VIDEO ? MediaKind::Video : MediaKind::Audio,
        .type = std::move(type),
        .language = TagOf(stream, "language"),
        .title = TagOf(stream, "title"),
        .isDefault = (stream.disposition & AV_DISPOSITION_DEFAULT) != 0,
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

std::optional<size_t> Demuxer::SelectedVideo() const
{
    for (size_t i = 0; i < m_tracks.size(); ++i)
    {
        if (m_streams[i].kind == MediaKind::Video && m_context->streams[m_tracks[i].index]->discard != AVDISCARD_ALL)
        {
            return i;
        }
    }
    return std::nullopt;
}

void Demuxer::Seek(int64_t position)
{
    // Broadcast formats have no index: in them FFmpeg finds the time, but not the key frame before it.
    // Then it takes some attempts further back.
    constexpr int64_t kMillisecondsBack[] = {0, 500, 1500, 4000, 10000};
    const std::optional<size_t> video = SelectedVideo();
    for (const int64_t milliseconds : kMillisecondsBack)
    {
        const int64_t start = std::max<int64_t>(position - milliseconds * kTicksPerSecond / 1000, 0);
        MoveTo(start);
        if (start == 0 || !video || FindKeyFrame(*video, position))
        {
            break;
        }
    }
}

void Demuxer::MoveTo(int64_t position)
{
    // Only video has few key frames, so the search goes by it if there is some.
    int streamIndex = -1;
    int64_t target = av_rescale_q(position + m_startTime, kTimeBase, AV_TIME_BASE_Q);
    if (const auto video = SelectedVideo())
    {
        const AVStream& stream = *m_context->streams[m_tracks[*video].index];
        streamIndex = stream.index;
        target = av_rescale_q(position + m_startTime, kTimeBase, stream.time_base);
    }
    int result = avformat_seek_file(m_context.get(), streamIndex, INT64_MIN, target, target, 0);
    if (result < 0)
    {
        result = av_seek_frame(m_context.get(), streamIndex, target, AVSEEK_FLAG_BACKWARD);
    }
    if (result < 0 && position == 0)
    {
        // Formats that cannot seek can at least start over.
        result = av_seek_frame(m_context.get(), -1, 0, AVSEEK_FLAG_BYTE);
    }
    ThrowIfAvFailed(result);

    m_endReached = false;
    m_readAhead.clear();
    for (const Track& track : m_tracks)
    {
        if (track.filter)
        {
            av_bsf_flush(track.filter.get());
        }
    }
}

// Reads ahead to see whether a key frame comes before the position.
bool Demuxer::FindKeyFrame(size_t video, int64_t position)
{
    while (std::optional<Unit> unit = ReadUnit())
    {
        const AVPacket& packet = *unit->packet;
        const bool isVideo = unit->stream == video;
        const bool isKeyFrame = (packet.flags & AV_PKT_FLAG_KEY) != 0;
        const int64_t time = packet.pts != AV_NOPTS_VALUE ? packet.pts : packet.dts;
        m_readAhead.push_back(std::move(*unit));
        if (isVideo && time != AV_NOPTS_VALUE && time > position)
        {
            return false;
        }
        if (isVideo && isKeyFrame)
        {
            return true;
        }
    }
    return false;
}

void Demuxer::ConvertTimes(AVPacket& packet, const AVStream& stream) const noexcept
{
    const auto convert = [&](int64_t time) {
        return time == AV_NOPTS_VALUE ? time : av_rescale_q(time, stream.time_base, kTimeBase) - m_startTime;
    };
    packet.pts = convert(packet.pts);
    packet.dts = convert(packet.dts);
    packet.duration = av_rescale_q(packet.duration, stream.time_base, kTimeBase);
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
        return Unit{trackIndex, std::move(packet)};
    }
    return std::nullopt;
}

} // namespace lc
