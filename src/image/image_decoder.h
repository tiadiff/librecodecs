#pragma once

// Our pictures for everything that uses the Windows Imaging Component: Photos, Paint, Explorer, Office.

#include "image/picture_formats.h"

#include <wincodec.h>
#include <wincodecsdk.h>

namespace lc
{

class ImageDecoder final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IWICBitmapDecoder, Microsoft::WRL::FtmBase>
{
public:
    explicit ImageDecoder(const ImagingClass* type) : m_type(*type) {}

    IFACEMETHODIMP QueryCapability(IStream* stream, DWORD* capability) override;
    IFACEMETHODIMP Initialize(IStream* stream, WICDecodeOptions options) override;
    IFACEMETHODIMP GetContainerFormat(GUID* format) override;
    IFACEMETHODIMP GetDecoderInfo(IWICBitmapDecoderInfo** info) override;
    IFACEMETHODIMP CopyPalette(IWICPalette* palette) override;
    IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) override;
    IFACEMETHODIMP GetPreview(IWICBitmapSource** source) override;
    IFACEMETHODIMP GetColorContexts(UINT count, IWICColorContext** contexts, UINT* actualCount) override;
    IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) override;
    IFACEMETHODIMP GetFrameCount(UINT* count) override;
    IFACEMETHODIMP GetFrame(UINT index, IWICBitmapFrameDecode** frame) override;

private:
    const ImagingClass& m_type;
    wil::critical_section m_lock;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> m_frame;
};

} // namespace lc
