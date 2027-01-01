#include "pch.h"

#include "image/image_decoder.h"
#include "image/open_picture.h"
#include "image/raw_photo_reader.h"

#include <shlwapi.h>

namespace lc
{
namespace
{

// Failures of FFmpeg and of our own checks, in the words of the Windows Imaging Component.
HRESULT ToImagingError(HRESULT error) noexcept
{
    switch (error)
    {
    case MF_E_UNSUPPORTED_BYTESTREAM_TYPE:
        return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    case MF_E_INVALID_STREAM_DATA:
    case MF_E_INVALID_FILE_FORMAT:
        return WINCODEC_ERR_BADIMAGE;
    default:
        return error;
    }
}

#define CATCH_RETURN_IMAGING_ERROR()                                                                                   \
    catch (...)                                                                                                        \
    {                                                                                                                  \
        return ToImagingError(LOG_CAUGHT_EXCEPTION());                                                                 \
    }

class MetadataReaders final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IEnumUnknown,
                                          Microsoft::WRL::FtmBase>
{
public:
    MetadataReaders(IUnknown* reader, ULONG position) : m_reader(reader), m_position(position) {}

    IFACEMETHODIMP Next(ULONG count, IUnknown** items, ULONG* fetched) override
    {
        RETURN_HR_IF(E_POINTER, !items || (count != 1 && !fetched));
        const ULONG available = m_reader && m_position == 0 && count > 0 ? 1 : 0;
        if (available)
        {
            m_reader.copy_to(items);
            m_position = 1;
        }
        if (fetched)
        {
            *fetched = available;
        }
        return available == count ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Skip(ULONG count) override
    {
        const ULONG remaining = m_reader && m_position == 0 ? 1 : 0;
        m_position = count > 0 ? 1 : m_position;
        return count <= remaining ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Reset() override
    {
        m_position = 0;
        return S_OK;
    }
    IFACEMETHODIMP Clone(IEnumUnknown** copy) override
    {
        RETURN_HR_IF_NULL(E_POINTER, copy);
        const auto clone = Microsoft::WRL::Make<MetadataReaders>(m_reader.get(), m_position);
        RETURN_IF_NULL_ALLOC(clone);
        return clone.CopyTo(copy);
    }

private:
    const wil::com_ptr<IUnknown> m_reader;
    ULONG m_position;
};

class ImageFrame final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          Microsoft::WRL::ChainInterfaces<IWICBitmapFrameDecode, IWICBitmapSource>,
                                          IWICMetadataBlockReader, Microsoft::WRL::FtmBase>
{
public:
    ImageFrame(std::unique_ptr<PictureReader> reader, const GUID& container)
        : m_reader(std::move(reader)), m_container(container)
    {
        THROW_IF_FAILED(
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_factory)));
        if (!m_reader->Exif().empty())
        {
            try
            {
                m_metadata = OpenExif(m_reader->Exif());
            }
            CATCH_LOG(); // a photo without a date is better than no photo
        }
    }

    // IWICBitmapSource
    IFACEMETHODIMP GetSize(UINT* width, UINT* height) override
    {
        RETURN_HR_IF(E_POINTER, !width || !height);
        *width = static_cast<UINT>(m_reader->Width());
        *height = static_cast<UINT>(m_reader->Height());
        return S_OK;
    }

    IFACEMETHODIMP GetPixelFormat(WICPixelFormatGUID* format) override
    {
        RETURN_HR_IF_NULL(E_POINTER, format);
        *format = m_reader->HasAlpha() ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR;
        return S_OK;
    }

    IFACEMETHODIMP GetResolution(double* x, double* y) override
    {
        RETURN_HR_IF(E_POINTER, !x || !y);
        *x = *y = 96.0;
        return S_OK;
    }

    IFACEMETHODIMP CopyPalette(IWICPalette*) override { return WINCODEC_ERR_PALETTEUNAVAILABLE; }

    IFACEMETHODIMP CopyPixels(const WICRect* rect, UINT stride, UINT bufferSize, BYTE* buffer) override
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, buffer);
        const auto lock = m_lock.lock();
        if (m_picture.pixels.empty())
        {
            m_picture = m_reader->Decode();
        }
        const WICRect area = rect ? *rect : WICRect{0, 0, m_picture.width, m_picture.height};
        RETURN_HR_IF(E_INVALIDARG, area.X < 0 || area.Y < 0 || area.Width <= 0 || area.Height <= 0 ||
                                       area.Width > m_picture.width - area.X ||
                                       area.Height > m_picture.height - area.Y);
        const size_t rowBytes = size_t{4} * area.Width;
        RETURN_HR_IF(E_INVALIDARG, stride < rowBytes);
        RETURN_HR_IF(WINCODEC_ERR_INSUFFICIENTBUFFER, size_t{stride} * (area.Height - 1) + rowBytes > bufferSize);
        for (INT row = 0; row < area.Height; ++row)
        {
            const size_t offset = size_t{4} * (size_t{1} * (area.Y + row) * m_picture.width + area.X);
            memcpy(buffer + size_t{stride} * row, m_picture.pixels.data() + offset, rowBytes);
        }
        return S_OK;
    }
    CATCH_RETURN_IMAGING_ERROR();

    // IWICBitmapFrameDecode
    IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) override
    {
        RETURN_HR_IF_NULL(E_POINTER, reader);
        *reader = nullptr;
        return m_metadata ? m_factory->CreateQueryReaderFromBlockReader(this, reader)
                          : WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    IFACEMETHODIMP GetColorContexts(UINT count, IWICColorContext** contexts, UINT* actualCount) override
    {
        RETURN_HR_IF_NULL(E_POINTER, actualCount);
        const std::vector<uint8_t>& profile = m_reader->IccProfile();
        *actualCount = profile.empty() ? 0 : 1;
        if (count == 0 || !contexts || profile.empty())
        {
            return S_OK;
        }
        RETURN_HR_IF_NULL(E_INVALIDARG, contexts[0]);
        return contexts[0]->InitializeFromMemory(profile.data(), static_cast<UINT>(profile.size()));
    }

    IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) override
    {
        RETURN_HR_IF_NULL(E_POINTER, thumbnail);
        *thumbnail = nullptr;
        return WINCODEC_ERR_CODECNOTHUMBNAIL;
    }

    // IWICMetadataBlockReader
    IFACEMETHODIMP GetContainerFormat(GUID* format) override
    {
        RETURN_HR_IF_NULL(E_POINTER, format);
        *format = m_container;
        return S_OK;
    }

    IFACEMETHODIMP GetCount(UINT* count) override
    {
        RETURN_HR_IF_NULL(E_POINTER, count);
        *count = m_metadata ? 1 : 0;
        return S_OK;
    }

    IFACEMETHODIMP GetReaderByIndex(UINT index, IWICMetadataReader** reader) override
    {
        RETURN_HR_IF_NULL(E_POINTER, reader);
        *reader = nullptr;
        RETURN_HR_IF(E_INVALIDARG, index != 0 || !m_metadata);
        m_metadata.copy_to(reader);
        return S_OK;
    }

    IFACEMETHODIMP GetEnumerator(IEnumUnknown** enumerator) override
    {
        RETURN_HR_IF_NULL(E_POINTER, enumerator);
        const auto readers = Microsoft::WRL::Make<MetadataReaders>(m_metadata.get(), 0ul);
        RETURN_IF_NULL_ALLOC(readers);
        return readers.CopyTo(enumerator);
    }

private:
    // Exif data is a small TIFF file; the reader for its directories comes with Windows.
    wil::com_ptr<IWICMetadataReader> OpenExif(const std::vector<uint8_t>& exif) const
    {
        THROW_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, exif.size() < 8);
        const bool isLittleEndian = exif[0] == 'I';
        uint32_t offset = 0;
        memcpy(&offset, exif.data() + 4, sizeof(offset));
        if (!isLittleEndian)
        {
            offset = _byteswap_ulong(offset);
        }
        THROW_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, offset >= exif.size());

        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(exif.data(), static_cast<UINT>(exif.size())));
        THROW_IF_NULL_ALLOC(stream);
        LARGE_INTEGER position{};
        position.QuadPart = offset;
        THROW_IF_FAILED(stream->Seek(position, STREAM_SEEK_SET, nullptr));
        const DWORD byteOrder = isLittleEndian ? WICPersistOptionLittleEndian : WICPersistOptionBigEndian;
        wil::com_ptr<IWICMetadataReader> reader;
        THROW_IF_FAILED(
            m_factory->CreateMetadataReader(GUID_MetadataFormatIfd, nullptr, byteOrder, stream.get(), &reader));
        return reader;
    }

    wil::critical_section m_lock;
    const std::unique_ptr<PictureReader> m_reader;
    const GUID m_container;
    wil::com_ptr<IWICComponentFactory> m_factory;
    wil::com_ptr<IWICMetadataReader> m_metadata;
    Picture m_picture; // decoded when the first pixels are asked for
};

std::unique_ptr<PictureReader> Open(const ImagingClass& type, IStream* stream)
{
    auto input = InputStream::Create(stream);
    const PictureFormat* format = FindPictureFormat(type.formats, *input);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, format);
    return OpenPicture(*format, std::move(input));
}

// How many pixels Windows shows of a raw photo if we do not open it. Its decoders for DNG and TIFF files are content
// with a small picture that stands for the photo. The one for raw photos that Microsoft has in its Store shows all that
// the sensor has seen, but Windows only asks it when the others have refused.
int64_t PixelsWithoutUs(IStream* stream)
{
    for (const GUID& id : {CLSID_WICAdngDecoder, CLSID_WICTiffDecoder})
    {
        wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
        wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
        UINT width = 0;
        UINT height = 0;
        if (SUCCEEDED(CoCreateInstance(id, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&decoder))) &&
            SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr)) &&
            SUCCEEDED(decoder->Initialize(stream, WICDecodeMetadataCacheOnDemand)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&width, &height)))
        {
            return int64_t{width} * height;
        }
    }
    // {41945702-8302-44A6-9445-AC98E8AFA086}
    constexpr GUID kRawDecoder = {0x41945702, 0x8302, 0x44a6, {0x94, 0x45, 0xac, 0x98, 0xe8, 0xaf, 0xa0, 0x86}};
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    DWORD capability = 0;
    const bool canOpen =
        SUCCEEDED(CoCreateInstance(kRawDecoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&decoder))) &&
        SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr)) &&
        SUCCEEDED(decoder->QueryCapability(stream, &capability)) &&
        (capability & (WICBitmapDecoderCapabilityCanDecodeAllImages | WICBitmapDecoderCapabilityCanDecodeSomeImages)) !=
            0;
    return canOpen ? INT64_MAX : 0;
}

// Windows asks us first. What it does well itself stays with it.
bool IsBetterWithoutUs(const PictureReader& reader, IStream* stream)
{
    constexpr double kNearlyAll = 0.8;
    const auto* photo = dynamic_cast<const RawPhotoReader*>(&reader);
    return photo && !photo->IsTooNewForWindows() &&
           static_cast<double>(PixelsWithoutUs(stream)) >= kNearlyAll * reader.Width() * reader.Height();
}

} // namespace

IFACEMETHODIMP ImageDecoder::QueryCapability(IStream* stream, DWORD* capability)
try
{
    RETURN_HR_IF(E_POINTER, !stream || !capability);
    *capability = 0;
    // The stream has to be left as it was.
    ULARGE_INTEGER position{};
    RETURN_IF_FAILED(stream->Seek({}, STREAM_SEEK_CUR, &position));
    const auto restore = wil::scope_exit([&] {
        LARGE_INTEGER target{};
        target.QuadPart = static_cast<LONGLONG>(position.QuadPart);
        stream->Seek(target, STREAM_SEEK_SET, nullptr);
    });
    const auto reader = Open(m_type, stream);
    if (IsBetterWithoutUs(*reader, stream))
    {
        return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    }
    *capability = WICBitmapDecoderCapabilityCanDecodeAllImages | WICBitmapDecoderCapabilityCanDecodeSomeImages |
                  (reader->Exif().empty() ? 0 : WICBitmapDecoderCapabilityCanEnumerateMetadata);
    return S_OK;
}
CATCH_RETURN_IMAGING_ERROR();

IFACEMETHODIMP ImageDecoder::Initialize(IStream* stream, WICDecodeOptions)
try
{
    RETURN_HR_IF_NULL(E_POINTER, stream);
    const auto lock = m_lock.lock();
    if (m_frame)
    {
        return WINCODEC_ERR_WRONGSTATE;
    }
    const auto frame = Microsoft::WRL::Make<ImageFrame>(Open(m_type, stream), m_type.container);
    RETURN_IF_NULL_ALLOC(frame);
    m_frame = frame;
    return S_OK;
}
CATCH_RETURN_IMAGING_ERROR();

IFACEMETHODIMP ImageDecoder::GetContainerFormat(GUID* format)
{
    RETURN_HR_IF_NULL(E_POINTER, format);
    *format = m_type.container;
    return S_OK;
}

IFACEMETHODIMP ImageDecoder::GetDecoderInfo(IWICBitmapDecoderInfo** info)
{
    RETURN_HR_IF_NULL(E_POINTER, info);
    *info = nullptr;
    wil::com_ptr<IWICImagingFactory> factory;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    wil::com_ptr<IWICComponentInfo> component;
    RETURN_IF_FAILED(factory->CreateComponentInfo(m_type.clsid, &component));
    return component->QueryInterface(IID_PPV_ARGS(info));
}

IFACEMETHODIMP ImageDecoder::CopyPalette(IWICPalette*)
{
    return WINCODEC_ERR_PALETTEUNAVAILABLE;
}

IFACEMETHODIMP ImageDecoder::GetMetadataQueryReader(IWICMetadataQueryReader** reader)
{
    RETURN_HR_IF_NULL(E_POINTER, reader);
    *reader = nullptr;
    return WINCODEC_ERR_UNSUPPORTEDOPERATION; // the metadata belongs to the frame
}

IFACEMETHODIMP ImageDecoder::GetPreview(IWICBitmapSource** source)
{
    RETURN_HR_IF_NULL(E_POINTER, source);
    *source = nullptr;
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP ImageDecoder::GetColorContexts(UINT, IWICColorContext**, UINT* actualCount)
{
    RETURN_HR_IF_NULL(E_POINTER, actualCount);
    *actualCount = 0;
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP ImageDecoder::GetThumbnail(IWICBitmapSource** thumbnail)
{
    RETURN_HR_IF_NULL(E_POINTER, thumbnail);
    *thumbnail = nullptr;
    return WINCODEC_ERR_CODECNOTHUMBNAIL;
}

IFACEMETHODIMP ImageDecoder::GetFrameCount(UINT* count)
{
    RETURN_HR_IF_NULL(E_POINTER, count);
    *count = 1;
    return S_OK;
}

IFACEMETHODIMP ImageDecoder::GetFrame(UINT index, IWICBitmapFrameDecode** frame)
{
    RETURN_HR_IF_NULL(E_POINTER, frame);
    *frame = nullptr;
    const auto lock = m_lock.lock();
    if (!m_frame)
    {
        return WINCODEC_ERR_NOTINITIALIZED;
    }
    if (index != 0)
    {
        return WINCODEC_ERR_FRAMEMISSING;
    }
    return m_frame.CopyTo(frame);
}

} // namespace lc
