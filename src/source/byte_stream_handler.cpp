#include "pch.h"

#include "source/byte_stream_handler.h"
#include "source/media_source.h"
#include "source/rescue.h"

namespace lc
{
namespace
{

// Where the finished source is kept until EndCreateObject().
// {1C1C3D0E-9C0B-4E55-9C0C-7D1B1E0B8E57}
constexpr GUID kSourceKey = {0x1c1c3d0e, 0x9c0b, 0x4e55, 0x9c, 0x0c, 0x7d, 0x1b, 0x1e, 0x0b, 0x8e, 0x57};

// Opens the file on a thread pool thread and reports the result to the caller.
class OpenRequest final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IMFAsyncCallback, Microsoft::WRL::FtmBase>
{
public:
    OpenRequest(IMFByteStream* byteStream, const wchar_t* url, DWORD flags, bool onlyRescues, IMFAsyncResult* result)
        : m_byteStream(byteStream), m_url(url ? url : L""), m_flags(flags), m_onlyRescues(onlyRescues), m_result(result)
    {
    }

    IFACEMETHODIMP GetParameters(DWORD* flags, DWORD* queue) override
    {
        RETURN_HR_IF(E_POINTER, !flags || !queue);
        *flags = MFASYNC_BLOCKING_CALLBACK;
        *queue = MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION;
        return S_OK;
    }

    IFACEMETHODIMP Invoke(IMFAsyncResult*) override
    {
        const HRESULT status = Open();
        if (FAILED(status))
        {
            m_byteStream->SetCurrentPosition(0); // for the next one who is asked, if the stream can go back at all
        }
        LOG_IF_FAILED(m_result->SetStatus(status));
        LOG_IF_FAILED(MFInvokeCallback(m_result.get()));
        return S_OK;
    }

private:
    HRESULT Open()
    try
    {
        wil::com_ptr<IUnknown> holder;
        RETURN_IF_FAILED(m_result->GetObject(&holder));
        const auto store = holder.query<IMFAttributes>();

        if (m_onlyRescues && !CanBeRescued())
        {
            return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
        }
        auto demuxer = std::make_unique<Demuxer>(InputStream::Create(m_byteStream.get()), m_url.c_str());
        const auto source = Microsoft::WRL::Make<MediaSource>(std::move(demuxer));
        RETURN_IF_NULL_ALLOC(source);
        const HRESULT stored = store->SetUnknown(kSourceKey, static_cast<IMFMediaSourceEx*>(source.Get()));
        if (FAILED(stored))
        {
            source->Shutdown();
        }
        return stored;
    }
    CATCH_RETURN();

    bool CanBeRescued()
    {
        // Looking at what is still on its way through the network could take long, or use up what cannot be read twice.
        DWORD capabilities = 0;
        THROW_IF_FAILED(m_byteStream->GetCapabilities(&capabilities));
        constexpr DWORD kSlow =
            MFBYTESTREAM_IS_REMOTE | MFBYTESTREAM_IS_PARTIALLY_DOWNLOADED | MFBYTESTREAM_HAS_SLOW_SEEK;
        if ((capabilities & MFBYTESTREAM_IS_SEEKABLE) == 0 || (capabilities & kSlow) != 0)
        {
            return false;
        }
        // Most players allow Windows to ask everybody, also when the name of a file is wrong.
        const bool onlyName = (m_flags & MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE) == 0;
        return NeedsRescue(*InputStream::Create(m_byteStream.get()), m_url.c_str(), onlyName);
    }

    wil::com_ptr<IMFByteStream> m_byteStream;
    std::wstring m_url;
    DWORD m_flags;
    bool m_onlyRescues;
    wil::com_ptr<IMFAsyncResult> m_result;
};

} // namespace

IFACEMETHODIMP ByteStreamHandler::BeginCreateObject(IMFByteStream* byteStream, LPCWSTR url, DWORD flags,
                                                    IPropertyStore*, IUnknown** cancelCookie,
                                                    IMFAsyncCallback* callback, IUnknown* state)
try
{
    if (cancelCookie)
    {
        *cancelCookie = nullptr;
    }
    RETURN_HR_IF(E_POINTER, !byteStream || !callback);
    RETURN_HR_IF(E_INVALIDARG, (flags & MF_RESOLUTION_MEDIASOURCE) == 0);

    wil::com_ptr<IMFAttributes> store;
    RETURN_IF_FAILED(MFCreateAttributes(&store, 1));
    wil::com_ptr<IMFAsyncResult> result;
    RETURN_IF_FAILED(MFCreateAsyncResult(store.get(), callback, state, &result));
    const auto request = Microsoft::WRL::Make<OpenRequest>(byteStream, url, flags, m_onlyRescues, result.get());
    RETURN_IF_NULL_ALLOC(request);
    return MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION, request.Get(), nullptr);
}
CATCH_RETURN();

IFACEMETHODIMP ByteStreamHandler::EndCreateObject(IMFAsyncResult* result, MF_OBJECT_TYPE* type, IUnknown** object)
{
    RETURN_HR_IF(E_POINTER, !result || !type || !object);
    *type = MF_OBJECT_INVALID;
    *object = nullptr;
    const HRESULT status = result->GetStatus();
    if (FAILED(status))
    {
        return status; // usually an unknown format, which is no reason to log an error
    }
    wil::com_ptr<IUnknown> holder;
    RETURN_IF_FAILED(result->GetObject(&holder));
    const auto store = holder.try_query<IMFAttributes>();
    RETURN_HR_IF_NULL(E_UNEXPECTED, store);
    RETURN_IF_FAILED(store->GetUnknown(kSourceKey, IID_PPV_ARGS(object)));
    // From here on the caller decides how long the source lives, even if it keeps the result.
    LOG_IF_FAILED(store->DeleteItem(kSourceKey));
    *type = MF_OBJECT_MEDIASOURCE;
    return S_OK;
}

IFACEMETHODIMP ByteStreamHandler::CancelObjectCreation(IUnknown*)
{
    return E_NOTIMPL; // opening is quick
}

IFACEMETHODIMP ByteStreamHandler::GetMaxNumberOfBytesRequiredForResolution(QWORD*)
{
    return E_NOTIMPL;
}

} // namespace lc
