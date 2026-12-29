// Entry points of librecodecs.dll: a COM server with one class per component.

#include "pch.h"

#include "common/guids.h"
#include "common/log.h"
#include "image/image_decoder.h"
#include "image/thumbnail_provider.h"
#include "properties/property_handler.h"
#include "setup/user_setup.h"
#include "source/byte_stream_handler.h"
#include "transforms/audio_transform.h"
#include "transforms/video_transform.h"

#include <wil/cppwinrt.h>
#include <winrt/base.h>
#include <wrl/module.h>

#include <tuple>

namespace
{

using InProcModule = Microsoft::WRL::Module<Microsoft::WRL::InProc>;

// The arguments are passed on to every instance.
template <typename T, typename... Arguments>
class ClassFactory final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IClassFactory,
                                          Microsoft::WRL::FtmBase>
{
public:
    explicit ClassFactory(Arguments... arguments) : m_arguments(arguments...) {}

    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, object);
        *object = nullptr;
        if (outer)
        {
            return CLASS_E_NOAGGREGATION;
        }
        const Microsoft::WRL::ComPtr<T> instance = std::apply(
            [](const Arguments&... arguments) { return Microsoft::WRL::Make<T>(arguments...); }, m_arguments);
        RETURN_IF_NULL_ALLOC(instance);
        return instance.CopyTo(iid, object);
    }
    CATCH_RETURN();

    IFACEMETHODIMP LockServer(BOOL lock) override
    {
        if (lock)
        {
            InProcModule::GetModule().IncrementObjectCount();
        }
        else
        {
            InProcModule::GetModule().DecrementObjectCount();
        }
        return S_OK;
    }

private:
    const std::tuple<Arguments...> m_arguments;
};

template <typename T, typename... Arguments>
HRESULT CreateFactory(REFIID iid, void** object, Arguments... arguments)
{
    const auto factory = Microsoft::WRL::Make<ClassFactory<T, Arguments...>>(arguments...);
    RETURN_IF_NULL_ALLOC(factory);
    return factory.CopyTo(iid, object);
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, void*)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(module);
        // Some functions of the C runtime end the process if they get something impossible, like strftime() a month
        // that does not exist. In a damaged file there may be one. The runtime is a part of this library, so this
        // concerns nobody else, and the functions return an error instead.
        _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {});
        lc::StartLogging();
        break;
    case DLL_PROCESS_DETACH:
        lc::StopLogging();
        break;
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object)
try
{
    RETURN_HR_IF_NULL(E_POINTER, object);
    *object = nullptr;
    InProcModule::GetModule(); // starts counting objects
    if (clsid == lc::CLSID_VideoDecoder)
    {
        return CreateFactory<lc::VideoTransform>(iid, object);
    }
    if (clsid == lc::CLSID_AudioDecoder)
    {
        return CreateFactory<lc::AudioTransform>(iid, object);
    }
    if (clsid == lc::CLSID_ByteStreamHandler)
    {
        return CreateFactory<lc::ByteStreamHandler>(iid, object);
    }
    if (clsid == lc::CLSID_RescueHandler)
    {
        return CreateFactory<lc::RescueHandler>(iid, object);
    }
    if (clsid == lc::CLSID_ThumbnailProvider)
    {
        return CreateFactory<lc::ThumbnailProvider>(iid, object);
    }
    if (clsid == lc::CLSID_PropertyHandler || clsid == lc::CLSID_PropertyReader)
    {
        using enum lc::PropertyHandler::Role;
        return CreateFactory<lc::PropertyHandler>(iid, object, clsid == lc::CLSID_PropertyReader ? Reader : Handler);
    }
    if (clsid == lc::CLSID_UserSetup)
    {
        return CreateFactory<lc::UserSetup>(iid, object);
    }
    for (const lc::ImagingClass& type : lc::ImagingClasses())
    {
        if (clsid == type.clsid)
        {
            return CreateFactory<lc::ImageDecoder>(iid, object, &type);
        }
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
CATCH_RETURN();

STDAPI DllCanUnloadNow()
{
    // What handles the events of runtime classes is counted separately.
    if (InProcModule::GetModule().GetObjectCount() != 0 || winrt::get_module_lock())
    {
        return S_FALSE;
    }
    winrt::clear_factory_cache();
    return S_OK;
}
