#include "pch.h"

#include "dll/decoder_service.h"
#include "common/log.h"
#include "transforms/audio_transform.h"
#include "transforms/video_transform.h"

#include <winrt/Windows.ApplicationModel.AppService.h>
#include <winrt/Windows.ApplicationModel.Background.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>

namespace lc
{
namespace
{

using winrt::Windows::ApplicationModel::AppService::AppServiceConnection;
using winrt::Windows::ApplicationModel::AppService::AppServiceTriggerDetails;
using winrt::Windows::ApplicationModel::Background::BackgroundTaskCancellationReason;
using winrt::Windows::ApplicationModel::Background::BackgroundTaskDeferral;
using winrt::Windows::ApplicationModel::Background::IBackgroundTask;
using winrt::Windows::ApplicationModel::Background::IBackgroundTaskInstance;
using winrt::Windows::Media::IMediaExtension;
using winrt::Windows::Media::MediaExtensionManager;

template <typename T>
IMediaExtension CreateExtension()
{
    const Microsoft::WRL::ComPtr<T> transform = Microsoft::WRL::Make<T>();
    THROW_IF_NULL_ALLOC(transform);
    IMediaExtension extension{nullptr};
    THROW_IF_FAILED(transform->QueryInterface(winrt::guid_of<IMediaExtension>(), winrt::put_abi(extension)));
    return extension;
}

// Windows starts one task for every decoder an app needs and ends it when the app is done.
struct DecoderService : winrt::implements<DecoderService, IBackgroundTask>
{
    void Run(const IBackgroundTaskInstance& task)
    {
        const auto details = task.TriggerDetails().try_as<AppServiceTriggerDetails>();
        if (!details)
        {
            return;
        }
        m_deferral = task.GetDeferral();
        task.Canceled([self = get_strong()](const IBackgroundTaskInstance&, BackgroundTaskCancellationReason) {
            self->Finish();
        });
        try
        {
            m_connection = details.AppServiceConnection();
            const winrt::hstring name = details.Name();
            Log(LogLevel::Info, "app service %ls started", name.c_str());
            m_extension =
                name == kAudioServiceName ? CreateExtension<AudioTransform>() : CreateExtension<VideoTransform>();
            MediaExtensionManager().RegisterMediaExtensionForAppService(m_extension, m_connection);
        }
        catch (...)
        {
            Log(LogLevel::Error, "the app service failed: 0x%08lX", wil::ResultFromCaughtException());
            Finish();
        }
    }

private:
    void Finish()
    {
        m_extension = nullptr;
        m_connection = nullptr;
        if (const BackgroundTaskDeferral deferral = std::exchange(m_deferral, nullptr))
        {
            deferral.Complete();
        }
    }

    BackgroundTaskDeferral m_deferral{nullptr};
    AppServiceConnection m_connection{nullptr};
    IMediaExtension m_extension{nullptr};
};

struct DecoderServiceFactory : winrt::implements<DecoderServiceFactory, winrt::Windows::Foundation::IActivationFactory>
{
    winrt::Windows::Foundation::IInspectable ActivateInstance() const { return winrt::make<DecoderService>(); }
};

} // namespace

HRESULT CreateDecoderServiceFactory(IActivationFactory** factory) noexcept
try
{
    winrt::Windows::Foundation::IActivationFactory created = winrt::make<DecoderServiceFactory>();
    *factory = static_cast<IActivationFactory*>(winrt::detach_abi(created));
    return S_OK;
}
catch (...)
{
    return winrt::to_hresult();
}

bool DecoderServiceCanUnload() noexcept
{
    return !winrt::get_module_lock();
}

} // namespace lc
