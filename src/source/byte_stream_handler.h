#pragma once

// Creates a media source for a file. Windows asks for it by file name extension or MIME type.

namespace lc
{

class ByteStreamHandler final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IMFByteStreamHandler, Microsoft::WRL::FtmBase>
{
public:
    IFACEMETHODIMP BeginCreateObject(IMFByteStream* byteStream, LPCWSTR url, DWORD flags, IPropertyStore* properties,
                                     IUnknown** cancelCookie, IMFAsyncCallback* callback, IUnknown* state) override;
    IFACEMETHODIMP EndCreateObject(IMFAsyncResult* result, MF_OBJECT_TYPE* type, IUnknown** object) override;
    IFACEMETHODIMP CancelObjectCreation(IUnknown* cancelCookie) override;
    IFACEMETHODIMP GetMaxNumberOfBytesRequiredForResolution(QWORD* bytes) override;
};

} // namespace lc
