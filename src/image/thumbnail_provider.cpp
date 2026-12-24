#include "pch.h"

#include "image/thumbnail_provider.h"
#include "codecs/video_decoder.h"
#include "image/heif_reader.h"
#include "source/demuxer.h"

#include <wincodec.h>

namespace lc
{
namespace
{

// The first pictures are often black, so the thumbnail comes from a bit later.
constexpr int64_t kPositionDivisor = 10;

// Gives up on files whose streams do not start with a key frame for a long time.
constexpr int kMaxFrames = 600;

bool StartsLikeHeif(IStream* stream)
{
    std::array<uint8_t, 12> beginning{};
    ULONG read = 0;
    THROW_IF_FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr));
    THROW_IF_FAILED(stream->Read(beginning.data(), static_cast<ULONG>(beginning.size()), &read));
    return IsHeif(std::span(beginning).first(read));
}

// Explorer does not know about colour profiles, and takes everything for sRGB. Photos of phones have more colours.
void ConvertToSrgb(Picture& picture, const std::vector<uint8_t>& profile)
{
    const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    wil::com_ptr<IWICColorContext> source;
    THROW_IF_FAILED(factory->CreateColorContext(&source));
    THROW_IF_FAILED(source->InitializeFromMemory(profile.data(), static_cast<UINT>(profile.size())));
    wil::com_ptr<IWICColorContext> target;
    THROW_IF_FAILED(factory->CreateColorContext(&target));
    constexpr UINT kSrgb = 1;
    THROW_IF_FAILED(target->InitializeFromExifColorSpace(kSrgb));

    const GUID& format = picture.hasAlpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR;
    const UINT stride = 4 * static_cast<UINT>(picture.width);
    const auto size = static_cast<UINT>(picture.pixels.size());
    wil::com_ptr<IWICBitmap> bitmap; // a copy, so that the result can go to where the picture is now
    THROW_IF_FAILED(factory->CreateBitmapFromMemory(static_cast<UINT>(picture.width), static_cast<UINT>(picture.height),
                                                    format, stride, size, picture.pixels.data(), &bitmap));
    wil::com_ptr<IWICColorTransform> transform;
    THROW_IF_FAILED(factory->CreateColorTransformer(&transform));
    THROW_IF_FAILED(transform->Initialize(bitmap.get(), source.get(), target.get(), format));
    THROW_IF_FAILED(transform->CopyPixels(nullptr, stride, size, picture.pixels.data()));
}

// Bitmaps of the shell have their colours multiplied by the opacity.
void Premultiply(std::span<uint8_t> pixels) noexcept
{
    for (size_t i = 0; i + 4 <= pixels.size(); i += 4)
    {
        const unsigned alpha = pixels[i + 3];
        for (size_t channel = 0; channel < 3; ++channel)
        {
            pixels[i + channel] = static_cast<uint8_t>((pixels[i + channel] * alpha + 127) / 255);
        }
    }
}

} // namespace

Picture CreateThumbnail(IStream* stream, const wchar_t* name, int size)
{
    if (StartsLikeHeif(stream))
    {
        HeifReader reader(InputStream::Create(stream));
        Picture picture = reader.Decode(size);
        if (!reader.IccProfile().empty())
        {
            try
            {
                ConvertToSrgb(picture, reader.IccProfile());
            }
            CATCH_LOG(); // slightly wrong colours are better than none
        }
        return picture;
    }

    Demuxer demuxer(InputStream::Create(stream), name);
    const auto& tracks = demuxer.Streams();
    const auto track = std::ranges::find(tracks, MediaKind::Video, &Demuxer::Stream::kind);
    THROW_HR_IF(WTS_E_FAILEDEXTRACTION, track == tracks.end());
    demuxer.Select(static_cast<size_t>(track - tracks.begin()), true);
    if (demuxer.CanSeek())
    {
        try
        {
            demuxer.Seek(demuxer.Duration() / kPositionDivisor);
        }
        CATCH_LOG(); // the beginning will do
    }

    const StreamFormat format = ReadStreamFormat(track->type.get());
    VideoDecoder decoder(format);
    decoder.SetOptions({.lowLatency = true});
    for (int i = 0; i < kMaxFrames && !decoder.Front(); ++i)
    {
        const auto unit = demuxer.Read();
        if (!unit)
        {
            decoder.Drain();
            break;
        }
        decoder.Decode(*unit->packet);
    }
    const AVFrame* frame = decoder.Front();
    THROW_HR_IF_NULL(WTS_E_FAILEDEXTRACTION, frame);

    const bool containerKnowsAspect = format.pixelAspect.num > 0 && av_cmp_q(format.pixelAspect, {1, 1}) != 0;
    return RenderPicture(*frame,
                         {
                             .orientation = Orientation::FromVideoRotation(format.rotation),
                             .pixelAspect = containerKnowsAspect ? format.pixelAspect : frame->sample_aspect_ratio,
                             .maxSize = size,
                         });
}

IFACEMETHODIMP ThumbnailProvider::Initialize(IStream* stream, DWORD)
{
    RETURN_HR_IF_NULL(E_POINTER, stream);
    const auto lock = m_lock.lock();
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED), m_stream != nullptr);
    m_stream = stream;
    return S_OK;
}

IFACEMETHODIMP ThumbnailProvider::GetThumbnail(UINT size, HBITMAP* bitmap, WTS_ALPHATYPE* alphaType)
try
{
    RETURN_HR_IF(E_POINTER, !bitmap || !alphaType);
    *bitmap = nullptr;
    *alphaType = WTSAT_UNKNOWN;
    RETURN_HR_IF(E_INVALIDARG, size == 0 || size > 4096);
    const auto lock = m_lock.lock();
    RETURN_HR_IF(E_UNEXPECTED, !m_stream);

    STATSTG status{};
    wil::unique_cotaskmem_string name;
    if (SUCCEEDED(m_stream->Stat(&status, STATFLAG_DEFAULT)))
    {
        name.reset(status.pwcsName);
    }
    const Picture picture = CreateThumbnail(m_stream.get(), name.get(), static_cast<int>(size));

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = picture.width;
    info.bmiHeader.biHeight = -picture.height; // rows from top to bottom
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    wil::unique_hbitmap result(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0));
    RETURN_IF_NULL_ALLOC(result);
    memcpy(pixels, picture.pixels.data(), picture.pixels.size());
    if (picture.hasAlpha)
    {
        Premultiply(std::span(static_cast<uint8_t*>(pixels), picture.pixels.size()));
    }
    *alphaType = picture.hasAlpha ? WTSAT_ARGB : WTSAT_RGB;
    *bitmap = result.release();
    return S_OK;
}
CATCH_RETURN();

} // namespace lc
