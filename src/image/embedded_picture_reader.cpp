#include "pch.h"

#include "image/embedded_picture_reader.h"
#include "image/color_profile.h"

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

// Only the decoders of Windows are asked, and each for what it knows. Otherwise, it could be anybody, also ourselves.
const GUID* DecoderFor(std::span<const uint8_t> data) noexcept
{
    static const std::pair<std::string_view, const GUID*> kDecoders[] = {
        {"\x89PNG\r\n"sv, &CLSID_WICPngDecoder}, {"\xff\xd8\xff"sv, &CLSID_WICJpegDecoder},
        {"BM"sv, &CLSID_WICBmpDecoder},          {"GIF8"sv, &CLSID_WICGifDecoder},
        {"II*\0"sv, &CLSID_WICTiffDecoder},      {"MM\0*"sv, &CLSID_WICTiffDecoder},
    };
    const std::string_view beginning(reinterpret_cast<const char*>(data.data()), data.size());
    const auto found =
        std::ranges::find_if(kDecoders, [&](const auto& each) { return beginning.starts_with(each.first); });
    return found != std::end(kDecoders) ? found->second : nullptr;
}

// Pictures with few colours say for each of these whether it can be seen.
bool HasSheerPalette(IWICImagingFactory* factory, IWICBitmapFrameDecode* frame)
{
    wil::com_ptr<IWICPalette> palette;
    THROW_IF_FAILED(factory->CreatePalette(&palette));
    BOOL isSheer = FALSE;
    return SUCCEEDED(frame->CopyPalette(palette.get())) && SUCCEEDED(palette->HasAlpha(&isSheer)) && isSheer;
}

} // namespace

bool EmbeddedPictureReader::Knows(std::span<const uint8_t> data) noexcept
{
    return DecoderFor(data) != nullptr;
}

EmbeddedPictureReader::EmbeddedPictureReader(std::span<const uint8_t> data)
{
    const GUID* const id = DecoderFor(data);
    THROW_HR_IF_NULL(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, id);
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    const auto decoder = wil::CoCreateInstance<IWICBitmapDecoder>(*id);
    THROW_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    UINT width = 0;
    UINT height = 0;
    THROW_IF_FAILED(frame->GetSize(&width, &height));
    THROW_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE,
                width == 0 || height == 0 || width > INT16_MAX * 4u || height > INT16_MAX * 4u);
    m_width = static_cast<int>(width);
    m_height = static_cast<int>(height);

    const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    WICPixelFormatGUID format{};
    THROW_IF_FAILED(frame->GetPixelFormat(&format));
    wil::com_ptr<IWICComponentInfo> component;
    THROW_IF_FAILED(factory->CreateComponentInfo(format, &component));
    BOOL isTransparent = FALSE;
    THROW_IF_FAILED(component.query<IWICPixelFormatInfo2>()->SupportsTransparency(&isTransparent));
    m_hasAlpha = isTransparent != FALSE || HasSheerPalette(factory.get(), frame.get());
    m_frame = std::move(frame);
    try
    {
        ReadProfile(factory.get());
    }
    CATCH_LOG(); // slightly wrong colours are better than none
}

EmbeddedPictureReader::~EmbeddedPictureReader() = default;

void EmbeddedPictureReader::ReadProfile(IWICImagingFactory* factory)
{
    wil::com_ptr<IWICColorContext> context;
    THROW_IF_FAILED(factory->CreateColorContext(&context));
    IWICColorContext* contexts[] = {context.get()};
    UINT count = 0;
    THROW_IF_FAILED(m_frame->GetColorContexts(1, contexts, &count));
    WICColorContextType type = WICColorContextUninitialized;
    UINT size = 0;
    if (count == 0 || FAILED(context->GetType(&type)) || type != WICColorContextProfile ||
        FAILED(context->GetProfileBytes(0, nullptr, &size)))
    {
        return;
    }
    std::vector<uint8_t> profile(size);
    THROW_IF_FAILED(context->GetProfileBytes(size, profile.data(), &size));
    if (IsRgbProfile(profile))
    {
        m_iccProfile = std::move(profile);
    }
}

Picture EmbeddedPictureReader::Decode(int maxSize)
{
    wil::com_ptr<IWICBitmapSource> converted;
    THROW_IF_FAILED(WICConvertBitmapSource(m_hasAlpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR,
                                           m_frame.get(), &converted));
    const FramePtr frame = AllocateFrame();
    frame->format = m_hasAlpha ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
    frame->width = m_width;
    frame->height = m_height;
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    THROW_IF_FAILED(converted->CopyPixels(nullptr, static_cast<UINT>(frame->linesize[0]),
                                          static_cast<UINT>(frame->linesize[0]) * m_height, frame->data[0]));
    return RenderPicture(*frame, {
                                     .maxSize = maxSize,
                                     .isStillImage = true,
                                     .hasProfile = !m_iccProfile.empty(),
                                 });
}

} // namespace lc
