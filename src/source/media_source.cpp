#include "pch.h"

#include "source/media_source.h"
#include "codecs/packet_reader.h"
#include "common/log.h"
#include "source/language.h"

#include <propvarutil.h>

namespace lc
{
namespace
{

constexpr float kFastestRate = 16.0f;

// Those of which nothing is known get none. Then players make one up, like "audio 2".
std::vector<std::wstring> NamesOfStreams(std::span<const Demuxer::Stream> streams, MediaKind kind)
{
    std::vector<TrackInfo> infos(streams.size());
    for (size_t i = 0; i < streams.size(); ++i)
    {
        if (streams[i].kind == kind)
        {
            infos[i] = {streams[i].language, streams[i].title, streams[i].describesPictures ? L"AD" : L""};
        }
    }
    return NamesOf(infos);
}

wil::com_ptr<IMFStreamDescriptor> DescribeStream(DWORD id, const Demuxer::Stream& stream, const std::wstring& name)
{
    IMFMediaType* type = stream.type.get();
    wil::com_ptr<IMFStreamDescriptor> descriptor;
    THROW_IF_FAILED(MFCreateStreamDescriptor(id, 1, &type, &descriptor));
    wil::com_ptr<IMFMediaTypeHandler> handler;
    THROW_IF_FAILED(descriptor->GetMediaTypeHandler(&handler));
    THROW_IF_FAILED(handler->SetCurrentMediaType(type));
    if (!stream.language.empty())
    {
        THROW_IF_FAILED(descriptor->SetString(MF_SD_LANGUAGE, stream.language.c_str()));
    }
    if (!name.empty())
    {
        THROW_IF_FAILED(descriptor->SetString(MF_SD_STREAM_NAME, name.c_str()));
    }
    return descriptor;
}

wil::com_ptr<IMFSample> CreateSample(const AVPacket& packet)
{
    wil::com_ptr<IMFMediaBuffer> buffer;
    THROW_IF_FAILED(MFCreateMemoryBuffer(packet.size, &buffer));
    BYTE* target = nullptr;
    THROW_IF_FAILED(buffer->Lock(&target, nullptr, nullptr));
    memcpy(target, packet.data, packet.size);
    THROW_IF_FAILED(buffer->Unlock());
    THROW_IF_FAILED(buffer->SetCurrentLength(packet.size));

    wil::com_ptr<IMFSample> sample;
    THROW_IF_FAILED(MFCreateSample(&sample));
    THROW_IF_FAILED(sample->AddBuffer(buffer.get()));
    if (packet.pts != AV_NOPTS_VALUE)
    {
        THROW_IF_FAILED(sample->SetSampleTime(packet.pts));
    }
    if (packet.dts != AV_NOPTS_VALUE)
    {
        THROW_IF_FAILED(sample->SetUINT64(MFSampleExtension_DecodeTimestamp, static_cast<UINT64>(packet.dts)));
    }
    if (packet.duration > 0)
    {
        THROW_IF_FAILED(sample->SetSampleDuration(packet.duration));
    }
    THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_CleanPoint, (packet.flags & AV_PKT_FLAG_KEY) != 0));
    WriteSideData(packet, sample.get());
    return sample;
}

} // namespace

std::optional<size_t> DefaultStream(std::span<const Demuxer::Stream> streams, MediaKind kind,
                                    std::span<const std::wstring> languages)
{
    const auto disadvantages = [&](const Demuxer::Stream& stream) {
        const std::wstring withoutCountry = stream.language.substr(0, stream.language.find(L'-'));
        const auto language = std::ranges::find(languages, withoutCountry);
        return std::tuple(stream.describesPictures, !stream.isDefault, language - languages.begin());
    };
    std::optional<size_t> best;
    for (size_t i = 0; i < streams.size(); ++i)
    {
        if (streams[i].kind == kind && (!best || disadvantages(streams[i]) < disadvantages(streams[*best])))
        {
            best = i;
        }
    }
    return best;
}

// --- MediaSource ---------------------------------------------------------------------------------------------

MediaSource::MediaSource(std::unique_ptr<Demuxer> demuxer) : m_demuxer(std::move(demuxer))
{
    THROW_IF_FAILED(MFCreateEventQueue(&m_events));
    THROW_IF_FAILED(MFCreateAttributes(&m_attributes, 0));

    const auto& streams = m_demuxer->Streams();
    const std::vector<std::wstring> namesOfVideos = NamesOfStreams(streams, MediaKind::Video);
    const std::vector<std::wstring> namesOfSounds = NamesOfStreams(streams, MediaKind::Audio);
    std::vector<wil::com_ptr<IMFStreamDescriptor>> descriptors;
    std::vector<IMFStreamDescriptor*> pointers;
    for (size_t i = 0; i < streams.size(); ++i)
    {
        const bool isVideo = streams[i].kind == MediaKind::Video;
        descriptors.push_back(
            DescribeStream(static_cast<DWORD>(i), streams[i], isVideo ? namesOfVideos[i] : namesOfSounds[i]));
        pointers.push_back(descriptors.back().get());
        auto stream = Microsoft::WRL::Make<MediaStream>(this, i, descriptors.back().get());
        THROW_IF_NULL_ALLOC(stream);
        m_streams.push_back(std::move(stream));
    }
    THROW_IF_FAILED(
        MFCreatePresentationDescriptor(static_cast<DWORD>(pointers.size()), pointers.data(), &m_descriptor));
    const std::vector<std::wstring> languages = PreferredLanguages();
    for (const MediaKind kind : {MediaKind::Video, MediaKind::Audio})
    {
        if (const auto index = DefaultStream(streams, kind, languages))
        {
            THROW_IF_FAILED(m_descriptor->SelectStream(static_cast<DWORD>(*index)));
        }
    }
    if (m_demuxer->Duration() > 0)
    {
        THROW_IF_FAILED(m_descriptor->SetUINT64(MF_PD_DURATION, static_cast<UINT64>(m_demuxer->Duration())));
    }
}

void MediaSource::Post(std::function<void(MediaSource&)> work)
{
    m_queue.Post([self = Microsoft::WRL::ComPtr<MediaSource>(this), work = std::move(work)] {
        try
        {
            work(*self.Get());
        }
        catch (...)
        {
            self->Fail(wil::ResultFromCaughtException());
        }
    });
}

void MediaSource::Fail(HRESULT error) noexcept
{
    Log(LogLevel::Error, "the media source failed: 0x%08lX", error);
    QueueEvent(MEError, GUID_NULL, error, nullptr);
}

IFACEMETHODIMP MediaSource::GetEvent(DWORD flags, IMFMediaEvent** event)
{
    // May block, so it must not hold the lock.
    wil::com_ptr<IMFMediaEventQueue> events;
    {
        const auto lock = m_lock.lock();
        RETURN_HR_IF(MF_E_SHUTDOWN, m_state == State::ShutDown);
        events = m_events;
    }
    return events->GetEvent(flags, event);
}

IFACEMETHODIMP MediaSource::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state)
{
    const auto lock = m_lock.lock();
    return m_state == State::ShutDown ? MF_E_SHUTDOWN : m_events->BeginGetEvent(callback, state);
}

IFACEMETHODIMP MediaSource::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event)
{
    const auto lock = m_lock.lock();
    return m_state == State::ShutDown ? MF_E_SHUTDOWN : m_events->EndGetEvent(result, event);
}

IFACEMETHODIMP MediaSource::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                                       const PROPVARIANT* data)
{
    const auto lock = m_lock.lock();
    return m_state == State::ShutDown ? MF_E_SHUTDOWN : m_events->QueueEventParamVar(type, extendedType, status, data);
}

IFACEMETHODIMP MediaSource::GetCharacteristics(DWORD* characteristics)
{
    RETURN_HR_IF_NULL(E_POINTER, characteristics);
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    *characteristics = MFMEDIASOURCE_CAN_PAUSE | (m_demuxer->CanSeek() ? MFMEDIASOURCE_CAN_SEEK : 0);
    return S_OK;
}

IFACEMETHODIMP MediaSource::CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor)
{
    RETURN_HR_IF_NULL(E_POINTER, descriptor);
    *descriptor = nullptr;
    const auto lock = m_lock.lock();
    return m_state == State::ShutDown ? MF_E_SHUTDOWN : m_descriptor->Clone(descriptor);
}

IFACEMETHODIMP MediaSource::Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat,
                                  const PROPVARIANT* position)
try
{
    RETURN_HR_IF(E_POINTER, !descriptor || !position);
    if (timeFormat && *timeFormat != GUID_NULL)
    {
        return MF_E_UNSUPPORTED_TIME_FORMAT;
    }
    std::optional<int64_t> target;
    if (position->vt == VT_I8)
    {
        target = std::max<int64_t>(position->hVal.QuadPart, 0);
    }
    else if (position->vt != VT_EMPTY)
    {
        return MF_E_UNSUPPORTED_TIME_FORMAT;
    }

    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    if (target.value_or(0) != 0 && !m_demuxer->CanSeek())
    {
        return MF_E_INVALIDREQUEST;
    }

    std::vector<bool> selection(m_streams.size(), false);
    DWORD count = 0;
    RETURN_IF_FAILED(descriptor->GetStreamDescriptorCount(&count));
    for (DWORD i = 0; i < count; ++i)
    {
        BOOL selected = FALSE;
        wil::com_ptr<IMFStreamDescriptor> stream;
        RETURN_IF_FAILED(descriptor->GetStreamDescriptorByIndex(i, &selected, &stream));
        DWORD id = 0;
        RETURN_IF_FAILED(stream->GetStreamIdentifier(&id));
        RETURN_HR_IF(E_INVALIDARG, id >= m_streams.size());
        selection[id] = selected != FALSE;
    }

    m_queue.Post([self = Microsoft::WRL::ComPtr<MediaSource>(this), selection, target] {
        try
        {
            self->DoStart(selection, target);
        }
        catch (...)
        {
            const HRESULT error = wil::ResultFromCaughtException();
            Log(LogLevel::Error, "starting the media source failed: 0x%08lX", error);
            self->QueueEvent(MESourceStarted, GUID_NULL, error, nullptr);
        }
        const auto lock = self->m_lock.lock();
        --self->m_waitingStarts;
    });
    ++m_waitingStarts;
    m_requestedState = State::Started;
    return S_OK;
}
CATCH_RETURN();

void MediaSource::DoStart(const std::vector<bool>& selection, std::optional<int64_t> position)
{
    State before = State::Stopped;
    {
        const auto lock = m_lock.lock();
        before = m_state;
    }
    if (before == State::ShutDown)
    {
        return;
    }
    // Resuming after a pause continues where the source is. After Stop() the position is lost.
    const bool restart = before == State::Stopped && !position;
    const bool seek = m_everStarted && (position.has_value() || restart);
    const bool announceSeek = seek && before != State::Stopped;
    const int64_t start = position.value_or(0);

    // This may have to read from the file, which takes time, so it happens without the lock.
    for (size_t i = 0; i < selection.size(); ++i)
    {
        m_demuxer->Select(i, selection[i]);
    }
    const std::shared_ptr<SubtitleFeed> subtitles = Subtitles();
    if (subtitles)
    {
        for (size_t i = 0; i < m_demuxer->Subtitles().size(); ++i)
        {
            m_demuxer->Select(selection.size() + i, true);
        }
        WatchSubtitles(*subtitles);
    }
    if (seek || start != 0)
    {
        m_demuxer->Seek(start);
        m_fileEnded = false;
    }
    if (subtitles && (seek || !m_everStarted))
    {
        subtitles->Start(start);
    }
    m_everStarted = true;

    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return;
    }
    m_state = State::Started;

    wil::unique_prop_variant time;
    if (position || restart)
    {
        THROW_IF_FAILED(InitPropVariantFromInt64(start, &time));
    }
    for (size_t i = 0; i < m_streams.size(); ++i)
    {
        MediaStream& stream = *m_streams[i].Get();
        const bool wasSelected = stream.m_selected;
        stream.m_selected = selection[i];
        if (seek || !selection[i])
        {
            stream.Clear();
        }
        if (selection[i])
        {
            // Whoever goes on after a pause has to hear once more that there is nothing left. Players would wait for
            // it.
            stream.m_ended = false;
            THROW_IF_FAILED(m_events->QueueEventParamUnk(wasSelected ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK,
                                                         static_cast<IMFMediaStream*>(&stream)));
        }
    }
    THROW_IF_FAILED(
        m_events->QueueEventParamVar(announceSeek ? MESourceSeeked : MESourceStarted, GUID_NULL, S_OK, &time));
    for (const auto& stream : m_streams)
    {
        if (stream->m_selected)
        {
            THROW_IF_FAILED(
                stream->QueueEvent(announceSeek ? MEStreamSeeked : MEStreamStarted, GUID_NULL, S_OK, &time));
        }
    }
    Post(&MediaSource::DoDeliver);
}

IFACEMETHODIMP MediaSource::Stop()
try
{
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    Post(&MediaSource::DoStop);
    m_requestedState = State::Stopped;
    return S_OK;
}
CATCH_RETURN();

void MediaSource::DoStop()
{
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return;
    }
    m_state = State::Stopped;
    for (const auto& stream : m_streams)
    {
        if (stream->m_selected)
        {
            stream->Clear();
            THROW_IF_FAILED(stream->QueueEvent(MEStreamStopped, GUID_NULL, S_OK, nullptr));
        }
    }
    THROW_IF_FAILED(m_events->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr));
}

IFACEMETHODIMP MediaSource::Pause()
try
{
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    if (m_requestedState != State::Started)
    {
        return MF_E_INVALID_STATE_TRANSITION;
    }
    Post(&MediaSource::DoPause);
    m_requestedState = State::Paused;
    return S_OK;
}
CATCH_RETURN();

void MediaSource::DoPause()
{
    const auto lock = m_lock.lock();
    if (m_state != State::Started)
    {
        return;
    }
    m_state = State::Paused;
    for (const auto& stream : m_streams)
    {
        if (stream->m_selected)
        {
            THROW_IF_FAILED(stream->QueueEvent(MEStreamPaused, GUID_NULL, S_OK, nullptr));
        }
    }
    THROW_IF_FAILED(m_events->QueueEventParamVar(MESourcePaused, GUID_NULL, S_OK, nullptr));
}

IFACEMETHODIMP MediaSource::Shutdown()
{
    std::vector<Microsoft::WRL::ComPtr<MediaStream>> streams;
    std::shared_ptr<SubtitleFeed> subtitles;
    {
        const auto lock = m_lock.lock();
        if (m_state == State::ShutDown)
        {
            return MF_E_SHUTDOWN;
        }
        m_state = State::ShutDown;
        LOG_IF_FAILED(m_events->Shutdown());
        streams = std::move(m_streams);
        m_streams.clear();
        subtitles = std::move(m_subtitles);
    }
    for (const auto& stream : streams)
    {
        stream->Close();
    }
    if (subtitles)
    {
        subtitles->Close();
    }
    // The queue may be reading right now, so the file is closed there. The source itself goes away with the
    // last reference, which may be the one held by that function.
    try
    {
        m_queue.Post([self = Microsoft::WRL::ComPtr<MediaSource>(this)] { self->m_demuxer.reset(); });
    }
    CATCH_LOG();
    return S_OK;
}

HRESULT MediaSource::RequestSample(size_t index, IUnknown* token)
try
{
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    const MediaStream& stream = *m_streams.at(index).Get();
    const bool isPlaying = m_state != State::Stopped && stream.m_selected;
    if (isPlaying && stream.m_ended && m_waitingStarts == 0)
    {
        return MF_E_END_OF_STREAM;
    }
    // Requests wait for their turn like all other calls. The pipeline does not wait for the end of a jump before it
    // makes the first one for the new place, and that must not be forgotten together with the older ones.
    Post([index, token = wil::com_ptr<IUnknown>(token)](MediaSource& self) { self.DoRequest(index, token.get()); });
    return S_OK;
}
CATCH_RETURN();

void MediaSource::DoRequest(size_t index, IUnknown* token)
{
    {
        const auto lock = m_lock.lock();
        if (m_state == State::ShutDown)
        {
            return;
        }
        MediaStream& stream = *m_streams[index].Get();
        if (m_state == State::Stopped || !stream.m_selected || stream.m_ended)
        {
            // To jump to another place the pipeline stops the source, and some of its threads do not know that yet. A
            // request that comes too late is forgotten, like the ones that were waiting. An error would end the
            // playback.
            return;
        }
        stream.m_requests.emplace_back(token);
    }
    DoDeliver();
    if (!m_isReadingAhead)
    {
        DoReadAhead();
    }
}

// Goes on in small steps, so that requests do not have to wait.
void MediaSource::DoReadAhead()
{
    {
        const auto lock = m_lock.lock();
        if (m_state != State::Started)
        {
            m_isReadingAhead = false;
            return;
        }
    }
    m_isReadingAhead = m_demuxer->ReadAhead();
    if (m_isReadingAhead)
    {
        Post(&MediaSource::DoReadAhead);
    }
}

void MediaSource::DoDeliver()
{
    // Reading takes time, so it happens without the lock: only this queue uses the demuxer.
    for (;;)
    {
        {
            const auto lock = m_lock.lock();
            if (m_state != State::Started)
            {
                return; // requests made while paused are answered after the next start
            }
            const bool needsData =
                !m_fileEnded && std::ranges::any_of(m_streams, [](const auto& stream) { return stream->NeedsData(); });
            if (!needsData)
            {
                break;
            }
        }
        const std::shared_ptr<SubtitleFeed> subtitles = Subtitles();
        if (subtitles)
        {
            WatchSubtitles(*subtitles);
        }
        std::optional<Demuxer::Unit> unit = m_demuxer->Read();
        if (const size_t frames = m_demuxer->Streams().size(); unit && unit->stream >= frames)
        {
            if (subtitles)
            {
                subtitles->Add(unit->stream - frames, std::move(unit->packet));
            }
            continue;
        }
        const auto lock = m_lock.lock();
        if (m_state == State::ShutDown)
        {
            return;
        }
        if (unit)
        {
            m_streams[unit->stream]->m_units.push_back(std::move(unit->packet));
        }
        else
        {
            m_fileEnded = true;
        }
    }

    const auto lock = m_lock.lock();
    if (m_state != State::Started)
    {
        return;
    }
    const auto running = [](const auto& stream) { return stream->m_selected && !stream->m_ended; };
    const bool wasRunning = std::ranges::any_of(m_streams, running);
    for (const auto& stream : m_streams)
    {
        if (stream->m_selected)
        {
            stream->Deliver(m_fileEnded);
        }
    }
    if (wasRunning && std::ranges::none_of(m_streams, running))
    {
        THROW_IF_FAILED(m_events->QueueEventParamVar(MEEndOfPresentation, GUID_NULL, S_OK, nullptr));
    }
}

IFACEMETHODIMP MediaSource::GetSourceAttributes(IMFAttributes** attributes)
{
    RETURN_HR_IF_NULL(E_POINTER, attributes);
    *attributes = nullptr;
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    m_attributes.copy_to(attributes);
    return S_OK;
}

IFACEMETHODIMP MediaSource::GetStreamAttributes(DWORD streamId, IMFAttributes** attributes)
{
    RETURN_HR_IF_NULL(E_POINTER, attributes);
    *attributes = nullptr;
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    if (streamId >= m_streams.size())
    {
        return MF_E_INVALIDSTREAMNUMBER;
    }
    wil::com_ptr<IMFAttributes>(m_streams[streamId]->m_descriptor.get()).copy_to(attributes);
    return S_OK;
}

IFACEMETHODIMP MediaSource::SetD3DManager(IUnknown*)
{
    return S_OK; // the source only delivers compressed data
}

IFACEMETHODIMP MediaSource::GetService(REFGUID service, REFIID iid, void** object)
try
{
    RETURN_HR_IF_NULL(E_POINTER, object);
    *object = nullptr;
    if (service == MF_RATE_CONTROL_SERVICE)
    {
        return QueryInterface(iid, object);
    }
    if (service != SubtitleFeed::kService)
    {
        return MF_E_UNSUPPORTED_SERVICE;
    }
    std::shared_ptr<SubtitleFeed> subtitles;
    {
        const auto lock = m_lock.lock();
        if (m_state == State::ShutDown)
        {
            return MF_E_SHUTDOWN;
        }
        if (!m_subtitles && !m_demuxer->Subtitles().empty())
        {
            m_subtitles = std::make_shared<SubtitleFeed>(m_demuxer->Subtitles());
        }
        subtitles = m_subtitles;
    }
    return subtitles ? subtitles->GetService(iid, object) : MF_E_UNSUPPORTED_SERVICE;
}
catch (...)
{
    // Older versions of Windows cannot do that. The file plays without subtitles then.
    Log(LogLevel::Warning, "no subtitles: 0x%08lX", wil::ResultFromCaughtException());
    return MF_E_UNSUPPORTED_SERVICE;
}

std::shared_ptr<SubtitleFeed> MediaSource::Subtitles()
{
    const auto lock = m_lock.lock();
    return m_subtitles;
}

// The ones that somebody is watching have to come in time.
void MediaSource::WatchSubtitles(const SubtitleFeed& subtitles)
{
    std::vector<size_t> watched = subtitles.Watched();
    std::ranges::for_each(watched, [&](size_t& track) { track += m_demuxer->Streams().size(); });
    m_demuxer->Watch(std::move(watched));
}

IFACEMETHODIMP MediaSource::GetSlowestRate(MFRATE_DIRECTION direction, BOOL thin, float* rate)
{
    RETURN_HR_IF_NULL(E_POINTER, rate);
    *rate = 0.0f;
    return direction == MFRATE_REVERSE ? MF_E_REVERSE_UNSUPPORTED : thin ? MF_E_THINNING_UNSUPPORTED : S_OK;
}

IFACEMETHODIMP MediaSource::GetFastestRate(MFRATE_DIRECTION direction, BOOL thin, float* rate)
{
    RETURN_HR_IF_NULL(E_POINTER, rate);
    *rate = kFastestRate;
    return direction == MFRATE_REVERSE ? MF_E_REVERSE_UNSUPPORTED : thin ? MF_E_THINNING_UNSUPPORTED : S_OK;
}

IFACEMETHODIMP MediaSource::IsRateSupported(BOOL thin, float rate, float* nearest)
{
    if (nearest)
    {
        *nearest = std::clamp(rate, 0.0f, kFastestRate);
    }
    if (rate < 0.0f)
    {
        return MF_E_REVERSE_UNSUPPORTED;
    }
    if (thin)
    {
        return MF_E_THINNING_UNSUPPORTED;
    }
    return rate <= kFastestRate ? S_OK : MF_E_UNSUPPORTED_RATE;
}

IFACEMETHODIMP MediaSource::SetRate(BOOL thin, float rate)
try
{
    const HRESULT supported = IsRateSupported(thin, rate, nullptr);
    if (FAILED(supported))
    {
        return supported;
    }
    const auto lock = m_lock.lock();
    if (m_state == State::ShutDown)
    {
        return MF_E_SHUTDOWN;
    }
    // The clock belongs to the pipeline. The source just answers requests as fast as they come.
    m_rate = rate;
    PROPVARIANT newRate{};
    newRate.vt = VT_R4;
    newRate.fltVal = rate;
    return m_events->QueueEventParamVar(MESourceRateChanged, GUID_NULL, S_OK, &newRate);
}
CATCH_RETURN();

IFACEMETHODIMP MediaSource::GetRate(BOOL* thin, float* rate)
{
    RETURN_HR_IF_NULL(E_POINTER, rate);
    const auto lock = m_lock.lock();
    *rate = m_rate;
    if (thin)
    {
        *thin = FALSE;
    }
    return S_OK;
}

// --- MediaStream ---------------------------------------------------------------------------------------------

MediaStream::MediaStream(MediaSource* source, size_t index, IMFStreamDescriptor* descriptor)
    : m_source(source), m_descriptor(descriptor), m_index(index)
{
    THROW_IF_FAILED(MFCreateEventQueue(&m_events));
}

void MediaStream::Close() noexcept
{
    const auto lock = m_lock.lock();
    if (m_events)
    {
        LOG_IF_FAILED(m_events->Shutdown());
        m_events.reset();
    }
    m_source.Reset(); // the source and its streams refer to each other
}

void MediaStream::Clear()
{
    m_units.clear();
    m_requests.clear();
    m_discontinuity = true;
}

void MediaStream::Deliver(bool fileEnded)
{
    while (!m_requests.empty() && !m_units.empty())
    {
        const wil::com_ptr<IMFSample> sample = CreateSample(*m_units.front());
        m_units.pop_front();
        const wil::com_ptr<IUnknown> token = std::move(m_requests.front());
        m_requests.pop_front();
        if (token)
        {
            THROW_IF_FAILED(sample->SetUnknown(MFSampleExtension_Token, token.get()));
        }
        if (std::exchange(m_discontinuity, false))
        {
            THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE));
        }
        THROW_IF_FAILED(m_events->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.get()));
    }
    if (fileEnded && m_units.empty() && !m_ended)
    {
        m_ended = true;
        m_requests.clear();
        THROW_IF_FAILED(m_events->QueueEventParamVar(MEEndOfStream, GUID_NULL, S_OK, nullptr));
    }
}

IFACEMETHODIMP MediaStream::GetEvent(DWORD flags, IMFMediaEvent** event)
{
    wil::com_ptr<IMFMediaEventQueue> events;
    {
        const auto lock = m_lock.lock();
        if (!m_events)
        {
            return MF_E_SHUTDOWN;
        }
        events = m_events;
    }
    return events->GetEvent(flags, event);
}

IFACEMETHODIMP MediaStream::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state)
{
    const auto lock = m_lock.lock();
    return m_events ? m_events->BeginGetEvent(callback, state) : MF_E_SHUTDOWN;
}

IFACEMETHODIMP MediaStream::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event)
{
    const auto lock = m_lock.lock();
    return m_events ? m_events->EndGetEvent(result, event) : MF_E_SHUTDOWN;
}

IFACEMETHODIMP MediaStream::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                                       const PROPVARIANT* data)
{
    const auto lock = m_lock.lock();
    return m_events ? m_events->QueueEventParamVar(type, extendedType, status, data) : MF_E_SHUTDOWN;
}

IFACEMETHODIMP MediaStream::GetMediaSource(IMFMediaSource** source)
{
    RETURN_HR_IF_NULL(E_POINTER, source);
    *source = nullptr;
    const auto lock = m_lock.lock();
    return m_source ? m_source.CopyTo(source) : MF_E_SHUTDOWN;
}

IFACEMETHODIMP MediaStream::GetStreamDescriptor(IMFStreamDescriptor** descriptor)
{
    RETURN_HR_IF_NULL(E_POINTER, descriptor);
    *descriptor = nullptr;
    const auto lock = m_lock.lock();
    if (!m_source)
    {
        return MF_E_SHUTDOWN;
    }
    m_descriptor.copy_to(descriptor);
    return S_OK;
}

IFACEMETHODIMP MediaStream::RequestSample(IUnknown* token)
{
    Microsoft::WRL::ComPtr<MediaSource> source;
    {
        const auto lock = m_lock.lock();
        source = m_source;
    }
    return source ? source->RequestSample(m_index, token) : MF_E_SHUTDOWN;
}

} // namespace lc
