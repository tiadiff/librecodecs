#include "pch.h"

#include "support/app_player.h"
#include "common/guids.h"
#include "support/media.h"

#include <wil/cppwinrt.h>
#include <wil/registry.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.h>

#include <map>

namespace lctest
{
namespace
{

using winrt::Windows::Foundation::TimeSpan;
using winrt::Windows::Foundation::Collections::CollectionChange;
using winrt::Windows::Foundation::Collections::IVectorChangedEventArgs;
using winrt::Windows::Graphics::Imaging::BitmapPixelFormat;
using winrt::Windows::Graphics::Imaging::SoftwareBitmap;
using winrt::Windows::Media::Core::ImageCue;
using winrt::Windows::Media::Core::IMediaCue;
using winrt::Windows::Media::Core::MediaSource;
using winrt::Windows::Media::Core::TimedMetadataTrack;
using winrt::Windows::Media::Core::TimedTextCue;
using winrt::Windows::Media::Core::TimedTextStyle;
using winrt::Windows::Media::Playback::MediaPlaybackItem;
using winrt::Windows::Media::Playback::MediaPlayer;
using winrt::Windows::Media::Playback::MediaPlayerFailedEventArgs;
using winrt::Windows::Media::Playback::TimedMetadataTrackPresentationMode;
using winrt::Windows::Storage::StorageFile;

double Seconds(TimeSpan time)
{
    return std::chrono::duration<double>(time).count();
}

std::wstring TextOf(const IMediaCue& cue)
{
    std::wstring text;
    if (const auto lines = cue.try_as<TimedTextCue>())
    {
        for (const auto& line : lines.Lines())
        {
            text += text.empty() ? L"" : L"\n";
            text += line.Text();
        }
    }
    return text;
}

// Of the last letter
TimedTextStyle StyleOf(const TimedTextCue& cue)
{
    TimedTextStyle style = cue.CueStyle();
    for (const auto& line : cue.Lines())
    {
        style = cue.CueStyle();
        for (const auto& part : line.Subformats())
        {
            const bool isAtTheEnd = part.StartIndex() + part.Length() >= static_cast<int32_t>(line.Text().size());
            style = isAtTheEnd ? part.SubformatStyle() : style;
        }
    }
    return style;
}

uint32_t ToNumber(const winrt::Windows::UI::Color& color)
{
    return static_cast<uint32_t>(color.A) << 24 | color.R << 16 | color.G << 8 | color.B;
}

// The colour in the middle of what can be seen of a picture.
uint32_t ColorOf(const IMediaCue& cue)
{
    const auto picture = cue.try_as<ImageCue>();
    if (!picture || !picture.SoftwareBitmap())
    {
        return 0;
    }
    const SoftwareBitmap bitmap = SoftwareBitmap::Convert(picture.SoftwareBitmap(), BitmapPixelFormat::Bgra8);
    const int width = bitmap.PixelWidth();
    const int height = bitmap.PixelHeight();
    winrt::Windows::Storage::Streams::Buffer buffer(static_cast<uint32_t>(width * height * 4));
    bitmap.CopyToBuffer(buffer);
    const std::span pixels(reinterpret_cast<const uint32_t*>(buffer.data()), size_t{1} * width * height);
    int left = width;
    int top = height;
    int right = 0;
    int bottom = 0;
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            if (pixels[size_t{1} * y * width + x] >> 24 != 0)
            {
                left = std::min(left, x);
                top = std::min(top, y);
                right = std::max(right, x + 1);
                bottom = std::max(bottom, y + 1);
            }
        }
    }
    return left < right ? pixels[size_t{1} * ((top + bottom) / 2) * width + (left + right) / 2] : 0;
}

// Makes the source for a type of file ours, in this process only: whoever asks for the one of Windows gets ours.
class SourceReplacement
{
public:
    explicit SourceReplacement(const std::wstring& extension)
    {
        // On a computer with LibreCodecs, that comes first. It has to be this one too.
        Register(lc::CLSID_ByteStreamHandler, lc::CLSID_ByteStreamHandler);
        Register(lc::CLSID_RescueHandler, lc::CLSID_ByteStreamHandler);
        const std::wstring key = L"SOFTWARE\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers\\" + extension;
        wil::unique_hkey handlers;
        THROW_IF_WIN32_ERROR(RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ, &handlers));
        for (const auto& value : wil::make_range(wil::reg::value_iterator(handlers.get()), wil::reg::value_iterator()))
        {
            GUID clsid{};
            if (SUCCEEDED(CLSIDFromString(value.name.c_str(), &clsid)))
            {
                Register(clsid, lc::CLSID_ByteStreamHandler);
            }
        }
    }
    ~SourceReplacement()
    {
        for (const DWORD cookie : m_cookies)
        {
            CoRevokeClassObject(cookie);
        }
    }
    SourceReplacement(const SourceReplacement&) = delete;
    SourceReplacement& operator=(const SourceReplacement&) = delete;

private:
    void Register(const GUID& name, const GUID& component)
    {
        DWORD cookie = 0;
        THROW_IF_FAILED(CoRegisterClassObject(name, GetFactory(component).get(), CLSCTX_INPROC_SERVER,
                                              REGCLS_MULTIPLEUSE, &cookie));
        m_cookies.push_back(cookie);
    }

    std::vector<DWORD> m_cookies;
};

} // namespace

bool HasAppPlayer()
try
{
    MediaPlayer().Close();
    return true;
}
catch (const winrt::hresult_error&)
{
    return false;
}

AppPlayback PlayInApp(const std::filesystem::path& path, const AppPlaybackOptions& options)
{
    const auto replacement =
        options.ourSource ? std::make_unique<SourceReplacement>(path.extension().wstring()) : nullptr;
    const std::wstring name = std::filesystem::canonical(path).wstring();
    const MediaPlaybackItem item(MediaSource::CreateFromStorageFile(StorageFile::GetFileFromPathAsync(name).get()));

    const MediaPlayer player;
    const auto close = wil::scope_exit([&] { player.Close(); });
    player.IsMuted(true);
    player.IsVideoFrameServerEnabled(options.showsPictures);

    struct State
    {
        wil::critical_section lock;
        AppPlayback playback;
        wil::unique_event opened{wil::EventOptions::ManualReset};
        wil::unique_event tracksFound{wil::EventOptions::ManualReset};
        wil::unique_event done{wil::EventOptions::ManualReset};

        void Finish(HRESULT result)
        {
            playback.result = result;
            opened.SetEvent();
            done.SetEvent();
        }
    };
    const auto state = std::make_shared<State>(); // events may still come when everything is over
    player.MediaOpened([state](const auto&, const auto&) { state->opened.SetEvent(); });
    player.MediaEnded([state](const auto&, const auto&) { state->Finish(S_OK); });
    player.MediaFailed([state](const auto&, const MediaPlayerFailedEventArgs& failure) {
        state->Finish(FAILED(failure.ExtendedErrorCode()) ? static_cast<HRESULT>(failure.ExtendedErrorCode()) : E_FAIL);
    });

    const auto session = player.PlaybackSession();
    item.TimedMetadataTracksChanged([state, session, wanted = options.tracks](const MediaPlaybackItem& changed,
                                                                              const IVectorChangedEventArgs& change) {
        if (change.CollectionChange() != CollectionChange::ItemInserted)
        {
            return;
        }
        const uint32_t index = change.Index();
        const auto tracks = changed.TimedMetadataTracks();
        const TimedMetadataTrack track = tracks.GetAt(index);
        track.CueEntered([state, session, index](const auto&, const auto& event) {
            const IMediaCue cue = event.Cue();
            const auto text = cue.try_as<TimedTextCue>();
            const TimedTextStyle style = text ? StyleOf(text) : nullptr;
            const SeenSubtitle subtitle{
                .track = index,
                .text = TextOf(cue),
                .color = style ? ToNumber(style.Foreground()) : ColorOf(cue),
                .background = style ? ToNumber(style.Background()) : 0,
                .start = Seconds(cue.StartTime()),
                .duration = Seconds(cue.Duration()),
                .seenAt = Seconds(session.Position()),
            };
            const auto guard = state->lock.lock();
            state->playback.subtitles.push_back(subtitle);
        });
        tracks.SetPresentationMode(index, TimedMetadataTrackPresentationMode::ApplicationPresented);

        const auto guard = state->lock.lock();
        auto& [result, languages, names, subtitles] = state->playback;
        const auto place = static_cast<ptrdiff_t>(std::min<size_t>(index, languages.size()));
        languages.insert(languages.begin() + place, std::wstring(track.Language()));
        names.insert(names.begin() + place, std::wstring(track.Label()));
        if (languages.size() >= wanted)
        {
            state->tracksFound.SetEvent();
        }
    });
    player.Source(item);
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), !state->opened.wait(30'000));
    if (options.tracks > 0)
    {
        state->tracksFound.wait(10'000);
    }
    player.Play();
    if (options.jump)
    {
        const auto position = std::chrono::duration<double>(options.jump->first);
        for (int i = 0; i < 1000 && session.Position() < std::chrono::duration_cast<TimeSpan>(position); ++i)
        {
            Sleep(10);
        }
        session.Position(std::chrono::duration_cast<TimeSpan>(std::chrono::duration<double>(options.jump->second)));
    }
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), !state->done.wait(30'000));
    player.Source(nullptr);
    const auto guard = state->lock.lock();
    return state->playback;
}

} // namespace lctest
