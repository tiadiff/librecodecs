#pragma once

// Creates a media source for a file. Windows asks for it by file name extension or MIME type.

namespace lc
{

class ByteStreamHandler
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IMFByteStreamHandler, Microsoft::WRL::FtmBase>
{
public:
    ByteStreamHandler() = default;

    IFACEMETHODIMP BeginCreateObject(IMFByteStream* byteStream, LPCWSTR url, DWORD flags, IPropertyStore* properties,
                                     IUnknown** cancelCookie, IMFAsyncCallback* callback, IUnknown* state) override;
    IFACEMETHODIMP EndCreateObject(IMFAsyncResult* result, MF_OBJECT_TYPE* type, IUnknown** object) override;
    IFACEMETHODIMP CancelObjectCreation(IUnknown* cancelCookie) override;
    IFACEMETHODIMP GetMaxNumberOfBytesRequiredForResolution(QWORD* bytes) override;

protected:
    explicit ByteStreamHandler(bool onlyRescues) : m_onlyRescues(onlyRescues) {}

private:
    const bool m_onlyRescues = false;
};

// For the types of files that Windows opens itself. It is asked before the handler of Windows, and refuses all files
// but those Windows could not play. Then Windows goes on as if nobody had been there.
class RescueHandler final : public ByteStreamHandler
{
public:
    RescueHandler() : ByteStreamHandler(true) {}
};

} // namespace lc
