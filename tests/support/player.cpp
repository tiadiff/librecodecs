#include "pch.h"

#include "support/player.h"
#include "support/media.h"

namespace lctest
{
namespace
{

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

// Hears when the engine is done, and hands over our media source if it is to be used.
class Listener final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IMFMediaEngineNotify, IMFMediaEngineExtension>
{
public:
    explicit Listener(std::filesystem::path path) : m_path(std::move(path)) {}

    // IMFMediaEngineNotify
    IFACEMETHODIMP EventNotify(DWORD event, DWORD_PTR, DWORD parameter) override
    {
        if (event == MF_MEDIA_ENGINE_EVENT_SEEKED)
        {
            ++m_jumps;
        }
        else if (event == MF_MEDIA_ENGINE_EVENT_ENDED || event == MF_MEDIA_ENGINE_EVENT_ERROR)
        {
            m_result = event == MF_MEDIA_ENGINE_EVENT_ENDED ? S_OK : static_cast<HRESULT>(parameter);
            m_done.SetEvent();
        }
        return S_OK;
    }

    // IMFMediaEngineExtension
    IFACEMETHODIMP CanPlayType(BOOL, BSTR, MF_MEDIA_ENGINE_CANPLAY* answer) override
    {
        *answer = MF_MEDIA_ENGINE_CANPLAY_MAYBE;
        return S_OK;
    }
    IFACEMETHODIMP BeginCreateObject(BSTR, IMFByteStream*, MF_OBJECT_TYPE type, IUnknown** cancelCookie,
                                     IMFAsyncCallback* callback, IUnknown* state) override
    try
    {
        if (cancelCookie)
        {
            *cancelCookie = nullptr;
        }
        RETURN_HR_IF(MF_E_UNSUPPORTED_BYTESTREAM_TYPE, type != MF_OBJECT_MEDIASOURCE);
        wil::com_ptr<IMFMediaSource> source;
        RETURN_IF_FAILED(OpenWithOurSource(OpenFile(m_path).get(), m_path.c_str(), &source));
        wil::com_ptr<IMFAsyncResult> result;
        RETURN_IF_FAILED(MFCreateAsyncResult(source.get(), callback, state, &result));
        return MFInvokeCallback(result.get());
    }
    CATCH_RETURN();
    IFACEMETHODIMP CancelObjectCreation(IUnknown*) override { return E_NOTIMPL; }
    IFACEMETHODIMP EndCreateObject(IMFAsyncResult* result, IUnknown** object) override
    {
        return result->GetObject(object);
    }

    bool IsDone(DWORD milliseconds) const { return m_done.wait(milliseconds); }
    HRESULT Result() const noexcept { return m_result; }
    int Jumps() const noexcept { return m_jumps; }

private:
    std::filesystem::path m_path;
    wil::unique_event m_done{wil::EventOptions::ManualReset};
    HRESULT m_result = E_FAIL;
    std::atomic<int> m_jumps = 0;
};

} // namespace

Playback Play(const std::filesystem::path& path, bool ourSource, int jumps)
{
    const auto listener = Microsoft::WRL::Make<Listener>(path);
    wil::com_ptr<IMFAttributes> attributes;
    THROW_IF_FAILED(MFCreateAttributes(&attributes, 4));
    THROW_IF_FAILED(
        attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, static_cast<IMFMediaEngineNotify*>(listener.Get())));
    THROW_IF_FAILED(attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM));
    if (const auto manager = CreateDeviceManager())
    {
        THROW_IF_FAILED(attributes->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, manager.get()));
    }
    if (ourSource)
    {
        THROW_IF_FAILED(
            attributes->SetUnknown(MF_MEDIA_ENGINE_EXTENSION, static_cast<IMFMediaEngineExtension*>(listener.Get())));
    }
    const auto factory = wil::CoCreateInstance<IMFMediaEngineClassFactory>(CLSID_MFMediaEngineClassFactory);
    wil::com_ptr<IMFMediaEngine> engine;
    // Without sound the tests are quiet, and also run on computers that have nothing to play it with.
    THROW_IF_FAILED(factory->CreateInstance(MF_MEDIA_ENGINE_FORCEMUTE, attributes.get(), &engine));
    const auto shutdown = wil::scope_exit([&] { engine->Shutdown(); });
    THROW_IF_FAILED(engine->SetAutoPlay(TRUE));
    THROW_IF_FAILED(engine->SetDefaultPlaybackRate(2)); // to save time
    THROW_IF_FAILED(engine->SetSource(wil::make_bstr(path.c_str()).get()));

    Playback playback;
    int jumpsMade = 0;
    int picturesBefore = 0;
    const ULONGLONG start = GetTickCount64();
    while (!listener->IsDone(2))
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() - start > 30'000);
        // The engine waits until somebody takes its pictures.
        LONGLONG time = 0;
        playback.pictures += engine->OnVideoStreamTick(&time) == S_OK;
        if (jumpsMade < jumps && listener->Jumps() == jumpsMade && playback.pictures > picturesBefore)
        {
            picturesBefore = playback.pictures;
            ++jumpsMade;
            // The last one leads close to the end, to save time.
            const double target = jumpsMade == jumps ? 0.95 : jumpsMade % 8 / 10.0;
            THROW_IF_FAILED(engine->SetCurrentTime(engine->GetDuration() * target));
        }
    }
    playback.result = listener->Result();
    playback.hasAudio = engine->HasAudio();
    return playback;
}

} // namespace lctest
