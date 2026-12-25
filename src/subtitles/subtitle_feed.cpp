#include "pch.h"

#include "subtitles/subtitle_feed.h"
#include "common/log.h"

#include <wil/cppwinrt.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.MediaProperties.h>
#include <winrt/Windows.Storage.Streams.h>

#include <map>

namespace lc
{
namespace
{

using winrt::Windows::Foundation::TimeSpan;
using winrt::Windows::Media::Core::AudioStreamDescriptor;
using winrt::Windows::Media::Core::IMediaStreamDescriptor;
using winrt::Windows::Media::Core::MediaStreamSample;
using winrt::Windows::Media::Core::MediaStreamSource;
using winrt::Windows::Media::Core::MediaStreamSourceSampleRequest;
using winrt::Windows::Media::Core::MediaStreamSourceSampleRequestDeferral;
using winrt::Windows::Media::Core::MediaStreamSourceSampleRequestedEventArgs;
using winrt::Windows::Media::Core::MediaStreamSourceSwitchStreamsRequestedEventArgs;
using winrt::Windows::Media::Core::TimedMetadataStreamDescriptor;
using winrt::Windows::Media::MediaProperties::AudioEncodingProperties;
using winrt::Windows::Media::MediaProperties::TimedMetadataEncodingProperties;
using winrt::Windows::Storage::Streams::Buffer;

// How long subtitles are kept that nobody has asked for. Somebody may switch them on while they should be seen.
constexpr int64_t kMemory = 60 * kTicksPerSecond;

TimedMetadataEncodingProperties PropertiesOf(const SubtitleTrack& track)
{
    const winrt::array_view<const uint8_t> header(track.header);
    switch (track.format)
    {
    case SubtitleFormat::Ssa:
        return TimedMetadataEncodingProperties::CreateSsa(header);
    case SubtitleFormat::Pgs:
        return TimedMetadataEncodingProperties::CreatePgs();
    case SubtitleFormat::VobSub:
        return TimedMetadataEncodingProperties::CreateVobSub(header);
    default:
        return TimedMetadataEncodingProperties::CreateSrt();
    }
}

std::wstring NameOfLanguage(const std::wstring& language)
{
    std::array<wchar_t, 128> name{};
    if (language.empty() || GetLocaleInfoEx(language.c_str(), LOCALE_SLOCALIZEDLANGUAGENAME, name.data(),
                                            static_cast<int>(name.size())) == 0)
    {
        return language;
    }
    // Windows says "unknown language" and repeats what it was asked.
    const bool isUnknown = std::wstring_view(name.data()).ends_with(L'(' + language + L')');
    return isUnknown ? language : name.data();
}

std::wstring LabelOf(const SubtitleTrack& track)
{
    if (!track.title.empty())
    {
        return track.title;
    }
    const std::wstring language = NameOfLanguage(track.language);
    return track.note.empty() ? language : language.empty() ? track.note : language + L" (" + track.note + L')';
}

TimedMetadataStreamDescriptor Describe(const SubtitleTrack& track, const std::wstring& label)
{
    const TimedMetadataStreamDescriptor descriptor(PropertiesOf(track));
    if (!track.language.empty())
    {
        descriptor.Language(track.language);
    }
    if (!label.empty()) // without it, the media player of Windows 11 only shows the code of the language
    {
        descriptor.Name(label);
        descriptor.Label(label);
    }
    return descriptor;
}

MediaStreamSample CreateSample(const AVPacket& subtitle)
{
    const auto size = static_cast<uint32_t>(subtitle.size);
    Buffer buffer(size);
    memcpy(buffer.data(), subtitle.data, size);
    buffer.Length(size);
    const MediaStreamSample sample = MediaStreamSample::CreateFromBuffer(buffer, TimeSpan(subtitle.pts));
    sample.Duration(TimeSpan(subtitle.duration));
    return sample;
}

} // namespace

std::vector<std::wstring> LabelsOf(std::span<const SubtitleTrack> tracks)
{
    std::vector<std::wstring> labels;
    std::map<std::wstring, int> counts;
    for (const SubtitleTrack& track : tracks)
    {
        ++counts[labels.emplace_back(LabelOf(track))];
    }
    // Many files do not tell how those in the same language are different, and DVDs do not even tell the language.
    std::map<std::wstring, int> numbers;
    for (std::wstring& label : labels)
    {
        if (counts[label] > 1)
        {
            const int number = ++numbers[label];
            label += (label.empty() ? L"" : L" ") + std::to_wstring(number);
        }
    }
    return labels;
}

struct SubtitleFeed::State
{
    struct Request
    {
        MediaStreamSourceSampleRequest request{nullptr};
        MediaStreamSourceSampleRequestDeferral deferral{nullptr};

        void Answer(const AVPacket& subtitle) const
        {
            request.Sample(CreateSample(subtitle));
            deferral.Complete();
        }
    };

    struct Track
    {
        TimedMetadataStreamDescriptor descriptor{nullptr}; // null when this version of Windows does not know the format
        std::deque<PacketPtr> subtitles;                   // that nobody has asked for yet
        std::optional<Request> request;
        bool isWatched = false;
    };

    // The track with a stream, or null if there is none: the sound is one, too.
    Track* Find(const TimedMetadataStreamDescriptor& descriptor);
    void HandleRequest(const MediaStreamSourceSampleRequest& request);
    void HandleSwitch(const IMediaStreamDescriptor& before);

    MediaStreamSource source{nullptr};
    wil::com_ptr<IMFMediaSource> mediaSource; // the same object, as Media Foundation sees it
    MediaStreamSource::SampleRequested_revoker onRequest;
    MediaStreamSource::SwitchStreamsRequested_revoker onSwitch;

    wil::critical_section lock; // protects the rest, and is never held while Windows is called
    std::deque<Track> tracks;
    std::optional<Request> silence;
};

SubtitleFeed::State::Track* SubtitleFeed::State::Find(const TimedMetadataStreamDescriptor& descriptor)
{
    const auto track = descriptor ? std::ranges::find(tracks, descriptor, &Track::descriptor) : tracks.end();
    return track != tracks.end() ? &*track : nullptr;
}

void SubtitleFeed::State::HandleRequest(const MediaStreamSourceSampleRequest& request)
{
    const auto descriptor = request.StreamDescriptor().try_as<TimedMetadataStreamDescriptor>();
    const Request later{request, request.GetDeferral()};
    PacketPtr subtitle;
    {
        const auto guard = lock.lock();
        Track* track = Find(descriptor);
        if (!track)
        {
            silence = later; // which is never broken
            return;
        }
        track->isWatched = true;
        if (track->subtitles.empty())
        {
            track->request = later;
            return;
        }
        subtitle = std::move(track->subtitles.front());
        track->subtitles.pop_front();
    }
    later.Answer(*subtitle);
}

void SubtitleFeed::State::HandleSwitch(const IMediaStreamDescriptor& before)
{
    const auto descriptor = before.try_as<TimedMetadataStreamDescriptor>();
    const auto guard = lock.lock();
    if (Track* track = Find(descriptor))
    {
        track->isWatched = false;
    }
}

bool SubtitleFeed::IsSupported() noexcept
try
{
    return winrt::Windows::Foundation::Metadata::ApiInformation::IsMethodPresent(
        winrt::name_of<TimedMetadataEncodingProperties>(), L"CreateSrt");
}
catch (...)
{
    return false;
}

SubtitleFeed::SubtitleFeed(std::span<const SubtitleTrack> tracks) : m_state(std::make_shared<State>())
{
    // Players switch subtitles on and off as they like, but only while the source has something else that is played. So
    // it gets a sound, for which there never is any data.
    MediaStreamSource source(AudioStreamDescriptor(AudioEncodingProperties::CreatePcm(8000, 1, 16)));
    const std::vector<std::wstring> labels = LabelsOf(tracks);
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        State::Track& ours = m_state->tracks.emplace_back();
        try
        {
            const TimedMetadataStreamDescriptor descriptor = Describe(tracks[i], labels[i]);
            source.AddStreamDescriptor(descriptor);
            ours.descriptor = descriptor;
        }
        catch (const winrt::hresult_error& error)
        {
            // The others may be fine.
            Log(LogLevel::Warning, "no subtitles from track %zu: 0x%08lX", i, static_cast<unsigned long>(error.code()));
        }
    }
    source.CanSeek(true);
    source.BufferTime(TimeSpan(0));

    // There is nothing to do then, but without somebody to tell, nothing starts.
    source.Starting([](const auto&, const auto&) {});

    const std::weak_ptr<State> weak = m_state;
    m_state->onRequest = source.SampleRequested(
        winrt::auto_revoke, [weak](const auto&, const MediaStreamSourceSampleRequestedEventArgs& event) {
            if (const auto state = weak.lock())
            {
                state->HandleRequest(event.Request());
            }
        });
    m_state->onSwitch = source.SwitchStreamsRequested(
        winrt::auto_revoke, [weak](const auto&, const MediaStreamSourceSwitchStreamsRequestedEventArgs& event) {
            const IMediaStreamDescriptor before = event.Request().OldStreamDescriptor();
            if (const auto state = weak.lock(); state && before)
            {
                state->HandleSwitch(before);
            }
        });
    m_state->source = source;
    THROW_IF_FAILED(
        source.as<IMFGetService>()->GetService(MF_MEDIASOURCE_SERVICE, IID_PPV_ARGS(&m_state->mediaSource)));
}

SubtitleFeed::~SubtitleFeed()
{
    Close();
}

HRESULT SubtitleFeed::GetService(REFIID iid, void** object)
{
    return m_state->mediaSource.query<IMFGetService>()->GetService(kService, iid, object);
}

void SubtitleFeed::Start(int64_t position)
{
    // The requests from before are void. For the new place there will be others.
    std::vector<std::optional<State::Request>> forgotten;
    {
        const auto guard = m_state->lock.lock();
        forgotten.push_back(std::exchange(m_state->silence, std::nullopt));
        for (State::Track& track : m_state->tracks)
        {
            forgotten.push_back(std::exchange(track.request, std::nullopt));
            track.subtitles.clear();
        }
    }
    wil::com_ptr<IMFPresentationDescriptor> descriptor;
    THROW_IF_FAILED(m_state->mediaSource->CreatePresentationDescriptor(&descriptor));
    PROPVARIANT start{};
    start.vt = VT_I8;
    start.hVal.QuadPart = position;
    THROW_IF_FAILED(m_state->mediaSource->Start(descriptor.get(), nullptr, &start));
}

void SubtitleFeed::Add(size_t index, PacketPtr subtitle)
{
    std::optional<State::Request> request;
    {
        const auto guard = m_state->lock.lock();
        State::Track& track = m_state->tracks.at(index);
        if (!track.descriptor)
        {
            return;
        }
        request = std::exchange(track.request, std::nullopt);
        if (!request)
        {
            const int64_t oldest = subtitle->pts - kMemory;
            while (!track.subtitles.empty() && track.subtitles.front()->pts < oldest)
            {
                track.subtitles.pop_front();
            }
            track.subtitles.push_back(std::move(subtitle));
            return;
        }
    }
    request->Answer(*subtitle);
}

std::vector<size_t> SubtitleFeed::Watched() const
{
    const auto guard = m_state->lock.lock();
    std::vector<size_t> watched;
    for (size_t i = 0; i < m_state->tracks.size(); ++i)
    {
        if (m_state->tracks[i].isWatched)
        {
            watched.push_back(i);
        }
    }
    return watched;
}

void SubtitleFeed::Close() noexcept
{
    m_state->onRequest.revoke();
    m_state->onSwitch.revoke();
    if (m_state->mediaSource)
    {
        m_state->mediaSource->Shutdown(); // fails when it was called before
    }
}

} // namespace lc
