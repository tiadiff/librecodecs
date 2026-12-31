#include "pch.h"

#include "image/thumbnail_provider.h"
#include "codecs/video_decoder.h"
#include "common/signed_file.h"
#include "common/text.h"
#include "image/color_profile.h"
#include "image/embedded_picture_reader.h"
#include "image/open_picture.h"
#include "image/previews.h"
#include "office/metafile.h"
#include "office/plain_text.h"
#include "source/demuxer.h"

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

// The first pictures are often black, so the thumbnail comes from a bit later.
constexpr int64_t kPositionDivisor = 10;

// Gives up on files whose streams do not start with a key frame for a long time.
constexpr int kMaxFrames = 600;

// The picture that comes with a sound: the first one is the front of the cover.
std::span<const uint8_t> FindCover(const AVFormatContext& file) noexcept
{
    for (const AVStream* stream : std::span(file.streams, file.nb_streams))
    {
        if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0 && stream->attached_pic.size > 0)
        {
            return {stream->attached_pic.data, static_cast<size_t>(stream->attached_pic.size)};
        }
    }
    return {};
}

// Covers are ordinary pictures, which Windows opens itself.
Picture DecodeCover(std::span<const uint8_t> file, int size)
{
    THROW_HR_IF(WTS_E_FAILEDEXTRACTION, file.empty());
    const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    wil::com_ptr<IWICStream> stream;
    THROW_IF_FAILED(factory->CreateStream(&stream));
    THROW_IF_FAILED(stream->InitializeFromMemory(const_cast<uint8_t*>(file.data()), static_cast<DWORD>(file.size())));
    wil::com_ptr<IWICBitmapDecoder> decoder;
    THROW_IF_FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder));
    wil::com_ptr<IWICBitmapFrameDecode> cover;
    THROW_IF_FAILED(decoder->GetFrame(0, &cover));
    UINT width = 0;
    UINT height = 0;
    THROW_IF_FAILED(cover->GetSize(&width, &height));
    const UINT longer = std::max({width, height, 1u});
    const UINT limit = std::min(static_cast<UINT>(size), longer);
    const auto scale = [&](UINT length) { return std::max(static_cast<UINT>(MulDiv(length, limit, longer)), 1u); };
    wil::com_ptr<IWICBitmapScaler> scaler;
    THROW_IF_FAILED(factory->CreateBitmapScaler(&scaler));
    THROW_IF_FAILED(
        scaler->Initialize(cover.get(), scale(width), scale(height), WICBitmapInterpolationModeHighQualityCubic));
    wil::com_ptr<IWICBitmapSource> converted;
    THROW_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGR, scaler.get(), &converted));

    Picture picture{.width = static_cast<int>(scale(width)), .height = static_cast<int>(scale(height))};
    const UINT stride = 4 * scale(width);
    picture.pixels.resize(size_t{stride} * scale(height));
    THROW_IF_FAILED(
        converted->CopyPixels(nullptr, stride, static_cast<UINT>(picture.pixels.size()), picture.pixels.data()));
    return picture;
}

// Cameras have had formats for a long time in which nothing points to the photo, or there is none. Windows can make
// photos of them itself when it has its decoder for them, and this is who would have been asked instead of us.
HRESULT AskWindows(IStream* stream, UINT size, HBITMAP* bitmap, WTS_ALPHATYPE* alphaType) noexcept
{
    // {C7657C4A-9F68-40FA-A4DF-96BC08EB3551}
    constexpr GUID kPhotoThumbnails = {0xc7657c4a, 0x9f68, 0x40fa, {0xa4, 0xdf, 0x96, 0xbc, 0x08, 0xeb, 0x35, 0x51}};
    wil::com_ptr_nothrow<IInitializeWithStream> photo;
    RETURN_IF_FAILED(CoCreateInstance(kPhotoThumbnails, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&photo)));
    RETURN_IF_FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr));
    RETURN_IF_FAILED(photo->Initialize(stream, STGM_READ));
    wil::com_ptr_nothrow<IThumbnailProvider> provider;
    RETURN_IF_FAILED(photo.query_to(&provider));
    return provider->GetThumbnail(size, bitmap, alphaType);
}

// Drawings usually have nothing behind them. Most are black, and in the dark design of Windows nobody would see them.
// So what is almost only dark gets a bright background, and the other way round.
void PutOnBackground(Picture& picture)
{
    constexpr uint32_t kDark = 64; // like blue, but not like red
    constexpr uint32_t kBright = 190;
    uint64_t all = 0;
    uint64_t dark = 0;
    uint64_t bright = 0;
    for (size_t i = 0; i + 4 <= picture.pixels.size(); i += 4)
    {
        const uint8_t* pixel = &picture.pixels[i];
        const uint32_t luma = (29u * pixel[0] + 150u * pixel[1] + 77u * pixel[2]) / 256;
        all += pixel[3];
        dark += luma < kDark ? pixel[3] : 0;
        bright += luma > kBright ? pixel[3] : 0;
    }
    const bool isDark = 10 * dark > 9 * all;
    if (!isDark && 10 * bright <= 9 * all)
    {
        return;
    }
    const uint32_t background = isDark ? 255 : 32;
    for (size_t i = 0; i + 4 <= picture.pixels.size(); i += 4)
    {
        uint8_t* pixel = &picture.pixels[i];
        for (int channel = 0; channel < 3; ++channel)
        {
            const uint32_t sum = uint32_t{pixel[channel]} * pixel[3] + background * (255 - pixel[3]);
            pixel[channel] = static_cast<uint8_t>((sum + 127) / 255);
        }
        pixel[3] = 255;
    }
    picture.hasAlpha = false;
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

static bool IsSignedFile(InputStream& input)
{
    std::array<uint8_t, 120> beginning{};
    avio_seek(input.Context(), 0, SEEK_SET);
    const int read = avio_read(input.Context(), beginning.data(), static_cast<int>(beginning.size()));
    avio_seek(input.Context(), 0, SEEK_SET);
    return IsSignedFile(std::span(beginning).first(static_cast<size_t>(std::max(read, 0))));
}

// Whatever somebody has signed, without the signature
static Picture CreateThumbnailOfSigned(InputStream& input, const wchar_t* name, int size)
{
    const PacketPtr file = ReadWhole(input);
    const std::vector<uint8_t> content = OpenSignedFile({file->data, static_cast<size_t>(file->size)});
    if (EmbeddedPictureReader::Knows(content))
    {
        return OpenPicture(content)->Decode(size);
    }
    const std::wstring own = NameWithoutSignature(name ? name : L"");
    if (own.ends_with(L".txt"))
    {
        const auto page = OpenPlainText(ToWide(std::string(content.begin(), content.end()).c_str()));
        THROW_HR_IF_NULL(WTS_E_FAILEDEXTRACTION, page);
        return page->Decode(size);
    }
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(content.data(), static_cast<UINT>(content.size())));
    THROW_IF_NULL_ALLOC(stream);
    return CreateThumbnail(stream.get(), own.c_str(), size);
}

Picture CreateThumbnail(IStream* stream, const wchar_t* name, int size)
{
    auto input = InputStream::Create(stream);
    if (IsSignedFile(*input))
    {
        return CreateThumbnailOfSigned(*input, name, size);
    }
    const MetafileSession session; // A document can have many of them.
    const PictureFormat* const format = FindPictureFormat(*input);
    if (const auto reader = format ? OpenPicture(*format, std::move(input), size) : OpenPreview(*input, name, size))
    {
        Picture picture = reader->Decode(size);
        if (!reader->IccProfile().empty())
        {
            try
            {
                ConvertToSrgb(picture, reader->IccProfile());
            }
            CATCH_LOG(); // slightly wrong colours are better than none
        }
        if (format && (format->codec == AV_CODEC_ID_SVG || format->kind == PictureKind::Metafile))
        {
            PutOnBackground(picture);
        }
        return picture;
    }

    Demuxer demuxer(std::move(input), name, Demuxer::Purpose::Inspection);
    const auto& tracks = demuxer.Streams();
    const auto track = std::ranges::find(tracks, MediaKind::Video, &Demuxer::Stream::kind);
    if (track == tracks.end())
    {
        return DecodeCover(FindCover(demuxer.Source()), size);
    }
    demuxer.Select(static_cast<size_t>(track - tracks.begin()), true);
    if (demuxer.CanSeek())
    {
        try
        {
            demuxer.Seek(demuxer.Duration() / kPositionDivisor);
        }
        CATCH_LOG(); // the beginning will do
    }

    const StreamFormat video = ReadStreamFormat(track->type.get());
    VideoDecoder decoder(video);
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

    const bool containerKnowsAspect = video.pixelAspect.num > 0 && av_cmp_q(video.pixelAspect, {1, 1}) != 0;
    return RenderPicture(*frame,
                         {
                             .orientation = Orientation::FromVideoRotation(video.rotation),
                             .pixelAspect = containerKnowsAspect ? video.pixelAspect : frame->sample_aspect_ratio,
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
    Picture picture;
    try
    {
        picture = CreateThumbnail(m_stream.get(), name.get(), static_cast<int>(size));
    }
    catch (...)
    {
        // Many files are not what they are called: that of a JPEG file often ends with .heic.
        const HRESULT result = LOG_CAUGHT_EXCEPTION();
        const PictureFormat* format = FindPictureFormat(*InputStream::Create(m_stream.get()));
        const bool isForWindows = !format || format->kind == PictureKind::RawPhoto;
        return isForWindows ? AskWindows(m_stream.get(), size, bitmap, alphaType) : result;
    }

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
