// Entry points of librecodecs.dll: a COM server with one class per component.

#include "pch.h"

#include "common/guids.h"
#include "common/log.h"
#include "dll/decoder_service.h"
#include "image/image_decoder.h"
#include "image/thumbnail_provider.h"
#include "source/byte_stream_handler.h"
#include "transforms/audio_transform.h"
#include "transforms/video_transform.h"

#include <wrl/module.h>

namespace
{

using InProcModule = Microsoft::WRL::Module<Microsoft::WRL::InProc>;

template <typename T>
class ClassFactory final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IClassFactory,
                                          Microsoft::WRL::FtmBase>
{
public:
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, object);
        *object = nullptr;
        if (outer)
        {
            return CLASS_E_NOAGGREGATION;
        }
        const Microsoft::WRL::ComPtr<T> instance = Microsoft::WRL::Make<T>();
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
};

template <typename T>
HRESULT CreateFactory(REFIID iid, void** object)
{
    const auto factory = Microsoft::WRL::Make<ClassFactory<T>>();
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
        lc::StartLogging();
        break;
    case DLL_PROCESS_DETACH:
        lc::StopLogging();
        break;
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object)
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
    if (clsid == lc::CLSID_ImageDecoder)
    {
        return CreateFactory<lc::ImageDecoder>(iid, object);
    }
    if (clsid == lc::CLSID_ThumbnailProvider)
    {
        return CreateFactory<lc::ThumbnailProvider>(iid, object);
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllGetActivationFactory(HSTRING classId, IActivationFactory** factory)
{
    RETURN_HR_IF_NULL(E_POINTER, factory);
    *factory = nullptr;
    InProcModule::GetModule();
    if (std::wstring_view(WindowsGetStringRawBuffer(classId, nullptr)) == lc::kDecoderServiceClass)
    {
        return lc::CreateDecoderServiceFactory(factory);
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow()
{
    // C++/WinRT counts the objects of the app service, WRL all others.
    return InProcModule::GetModule().GetObjectCount() == 0 && lc::DecoderServiceCanUnload() ? S_OK : S_FALSE;
}
