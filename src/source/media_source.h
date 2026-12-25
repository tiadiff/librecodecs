#pragma once

// The media source: delivers the streams of a container to the Media Foundation pipeline.
//
// All methods return immediately. The work happens on a queue owned by the source, in the order of the
// calls, and its results are reported as events. MediaSource::m_lock protects the state shared between the
// callers and the queue; the demuxer is only touched on the queue.
//
// The source and its streams refer to each other until Shutdown(), which every owner has to call.

#include "source/demuxer.h"
#include "source/work_queue.h"

namespace lc
{

// The stream that is played until somebody chooses another one. If the file recommends several or none, as broadcasts
// do, it is one in a language that somebody understands, the best one first.
std::optional<size_t> DefaultStream(std::span<const Demuxer::Stream> streams, MediaKind kind,
                                    std::span<const std::wstring> languages);

class MediaStream;

class MediaSource final : public Microsoft::WRL::RuntimeClass<
                              Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                              Microsoft::WRL::ChainInterfaces<IMFMediaSourceEx, IMFMediaSource, IMFMediaEventGenerator>,
                              IMFGetService, IMFRateSupport, IMFRateControl, Microsoft::WRL::FtmBase>
{
public:
    explicit MediaSource(std::unique_ptr<Demuxer> demuxer);

    // IMFMediaEventGenerator
    IFACEMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override;
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override;
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override;
    IFACEMETHODIMP QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                              const PROPVARIANT* data) override;

    // IMFMediaSource
    IFACEMETHODIMP GetCharacteristics(DWORD* characteristics) override;
    IFACEMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) override;
    IFACEMETHODIMP Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat,
                         const PROPVARIANT* position) override;
    IFACEMETHODIMP Stop() override;
    IFACEMETHODIMP Pause() override;
    IFACEMETHODIMP Shutdown() override;

    // IMFMediaSourceEx
    IFACEMETHODIMP GetSourceAttributes(IMFAttributes** attributes) override;
    IFACEMETHODIMP GetStreamAttributes(DWORD streamId, IMFAttributes** attributes) override;
    IFACEMETHODIMP SetD3DManager(IUnknown* manager) override;

    // IMFGetService
    IFACEMETHODIMP GetService(REFGUID service, REFIID iid, void** object) override;

    // IMFRateSupport
    IFACEMETHODIMP GetSlowestRate(MFRATE_DIRECTION direction, BOOL thin, float* rate) override;
    IFACEMETHODIMP GetFastestRate(MFRATE_DIRECTION direction, BOOL thin, float* rate) override;
    IFACEMETHODIMP IsRateSupported(BOOL thin, float rate, float* nearest) override;

    // IMFRateControl
    IFACEMETHODIMP SetRate(BOOL thin, float rate) override;
    IFACEMETHODIMP GetRate(BOOL* thin, float* rate) override;

    // For the streams.
    HRESULT RequestSample(size_t stream, IUnknown* token);

private:
    enum class State
    {
        Stopped,
        Started,
        Paused,
        ShutDown,
    };

    void Post(std::function<void(MediaSource&)> work);
    void DoStart(const std::vector<bool>& selection, std::optional<int64_t> position);
    void DoStop();
    void DoPause();
    void DoRequest(size_t stream, IUnknown* token);
    void DoDeliver();
    void DoReadAhead();
    void Fail(HRESULT error) noexcept;
    std::shared_ptr<SubtitleFeed> Subtitles();
    void WatchSubtitles(const SubtitleFeed& subtitles);

    wil::critical_section m_lock;
    State m_state = State::Stopped;
    State m_requestedState = State::Stopped; // once the queue has caught up with the calls
    int m_waitingStarts = 0;                 // how many calls of Start() it has not carried out yet
    wil::com_ptr<IMFMediaEventQueue> m_events;
    wil::com_ptr<IMFPresentationDescriptor> m_descriptor;
    wil::com_ptr<IMFAttributes> m_attributes;
    std::vector<Microsoft::WRL::ComPtr<MediaStream>> m_streams;
    std::shared_ptr<SubtitleFeed> m_subtitles; // once a player has asked for them
    float m_rate = 1.0f;

    WorkQueue m_queue;
    std::unique_ptr<Demuxer> m_demuxer;
    bool m_everStarted = false;
    bool m_fileEnded = false;
    bool m_isReadingAhead = false;
};

class MediaStream final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          Microsoft::WRL::ChainInterfaces<IMFMediaStream, IMFMediaEventGenerator>,
                                          Microsoft::WRL::FtmBase>
{
public:
    MediaStream(MediaSource* source, size_t index, IMFStreamDescriptor* descriptor);

    // IMFMediaEventGenerator
    IFACEMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override;
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override;
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override;
    IFACEMETHODIMP QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                              const PROPVARIANT* data) override;

    // IMFMediaStream
    IFACEMETHODIMP GetMediaSource(IMFMediaSource** source) override;
    IFACEMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** descriptor) override;
    IFACEMETHODIMP RequestSample(IUnknown* token) override;

private:
    friend class MediaSource;

    // These are called by the source, with its lock held.
    void Clear();
    bool NeedsData() const noexcept { return m_selected && !m_requests.empty() && m_units.empty(); }
    void Deliver(bool fileEnded);
    void Close() noexcept;

    wil::critical_section m_lock; // protects m_source and m_events
    Microsoft::WRL::ComPtr<MediaSource> m_source;
    wil::com_ptr<IMFMediaEventQueue> m_events;
    const wil::com_ptr<IMFStreamDescriptor> m_descriptor;
    const size_t m_index;

    // Protected by the lock of the source.
    bool m_selected = false;
    bool m_ended = false;
    bool m_discontinuity = false;
    std::deque<PacketPtr> m_units;
    std::deque<wil::com_ptr<IUnknown>> m_requests; // the tokens, which may be null
};

} // namespace lc
