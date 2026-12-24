// Opens HEIC and AVIF pictures the way Photos and Explorer do.

#include "pch.h"

#include "common/guids.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <propsys.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <wincodecsdk.h>

#include <thread>

namespace lctest
{
namespace
{

IWICImagingFactory* ImagingFactory()
{
    static const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    return factory.get();
}

wil::com_ptr<IStream> OpenStream(const std::string& name)
{
    wil::com_ptr<IStream> stream;
    THROW_IF_FAILED(
        SHCreateStreamOnFileEx(MediaPath(name).c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream));
    return stream;
}

struct Bitmap
{
    UINT width = 0;
    UINT height = 0;
    std::vector<uint8_t> pixels; // blue, green, red, alpha
};

Bitmap ReadPixels(IWICBitmapSource* source)
{
    wil::com_ptr<IWICBitmapSource> converted;
    THROW_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, source, &converted));
    Bitmap bitmap;
    THROW_IF_FAILED(converted->GetSize(&bitmap.width, &bitmap.height));
    bitmap.pixels.resize(size_t{4} * bitmap.width * bitmap.height);
    THROW_IF_FAILED(converted->CopyPixels(nullptr, 4 * bitmap.width, static_cast<UINT>(bitmap.pixels.size()),
                                          bitmap.pixels.data()));
    return bitmap;
}

// The original, which every sample looks like. Its decoder comes with Windows.
Bitmap ReadOriginal(const std::string& name)
{
    wil::com_ptr<IWICBitmapDecoder> decoder;
    THROW_IF_FAILED(ImagingFactory()->CreateDecoderFromFilename(MediaPath(name).c_str(), nullptr, GENERIC_READ,
                                                                WICDecodeMetadataCacheOnDemand, &decoder));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    return ReadPixels(frame.get());
}

wil::com_ptr<IWICBitmapFrameDecode> OpenPicture(IStream* stream)
{
    const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_ImageDecoder);
    THROW_IF_FAILED(decoder->Initialize(stream, WICDecodeMetadataCacheOnDemand));
    UINT frames = 0;
    THROW_IF_FAILED(decoder->GetFrameCount(&frames));
    THROW_HR_IF(E_UNEXPECTED, frames != 1);
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    return frame;
}

struct PictureCase
{
    const char* file;
    bool hasAlpha;
    bool hasProfile;
    bool hasExif;
    double similarity = 34; // in decibels
};

const PictureCase kPictures[] = {
    {"picture.heic", false, false, true, 37}, // it would be 36 with the colours at the wrong place
    {"picture-sideways.heic", false, false, true, 37},
    {"picture-mirrored.heic", false, false, true, 37},
    {"picture-alpha.heic", true, false, true},
    {"picture-grid.heic", false, true, true, 37},
    {"picture.avif", false, false, false},
    {"picture-sideways.avif", false, true, true},
    {"picture-alpha.avif", true, false, false},
    {"picture-wide.avif", false, false, false},
    {"picture-hdr.avif", false, false, false, 26}, // mapped to the range of a screen, which costs a bit
};

std::string CaseName(const ::testing::TestParamInfo<PictureCase>& info)
{
    std::string name = info.param.file;
    std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
    return name;
}

class PictureFile : public ::testing::TestWithParam<PictureCase>
{
};

TEST_P(PictureFile, LooksLikeTheOriginal)
{
    const PictureCase& test = GetParam();
    const Bitmap expected = ReadOriginal(test.hasAlpha ? "picture-alpha.png" : "picture.png");
    const auto frame = OpenPicture(OpenStream(test.file).get());

    WICPixelFormatGUID format{};
    ASSERT_HRESULT_SUCCEEDED(frame->GetPixelFormat(&format));
    EXPECT_EQ(format, test.hasAlpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR);

    const Bitmap actual = ReadPixels(frame.get());
    ASSERT_EQ(actual.width, expected.width);
    ASSERT_EQ(actual.height, expected.height);
    EXPECT_GE(Psnr(actual.pixels, expected.pixels), test.similarity);
}

TEST_P(PictureFile, CanBeReadInPieces)
{
    const auto frame = OpenPicture(OpenStream(GetParam().file).get());
    UINT width = 0;
    UINT height = 0;
    ASSERT_HRESULT_SUCCEEDED(frame->GetSize(&width, &height));
    std::vector<uint8_t> whole(size_t{4} * width * height);
    ASSERT_HRESULT_SUCCEEDED(frame->CopyPixels(nullptr, 4 * width, static_cast<UINT>(whole.size()), whole.data()));

    const WICRect area{37, 51, 100, 60};
    const UINT stride = 4 * 128;
    std::vector<uint8_t> piece(size_t{stride} * area.Height);
    ASSERT_HRESULT_SUCCEEDED(frame->CopyPixels(&area, stride, static_cast<UINT>(piece.size()), piece.data()));
    for (INT row = 0; row < area.Height; ++row)
    {
        const size_t offset = size_t{4} * ((size_t{1} * row + area.Y) * width + area.X);
        ASSERT_EQ(memcmp(piece.data() + size_t{stride} * row, whole.data() + offset, size_t{4} * area.Width), 0);
    }

    const WICRect outside{static_cast<INT>(width) - 10, 0, 11, 1};
    EXPECT_EQ(frame->CopyPixels(&outside, stride, static_cast<UINT>(piece.size()), piece.data()), E_INVALIDARG);
    EXPECT_EQ(frame->CopyPixels(nullptr, 4 * width, 100, piece.data()), WINCODEC_ERR_INSUFFICIENTBUFFER);
}

TEST_P(PictureFile, HasProfileAndMetadata)
{
    const PictureCase& test = GetParam();
    const auto frame = OpenPicture(OpenStream(test.file).get());

    UINT profiles = 99;
    ASSERT_HRESULT_SUCCEEDED(frame->GetColorContexts(0, nullptr, &profiles));
    ASSERT_EQ(profiles, test.hasProfile ? 1u : 0u);
    if (test.hasProfile)
    {
        wil::com_ptr<IWICColorContext> context;
        ASSERT_HRESULT_SUCCEEDED(ImagingFactory()->CreateColorContext(&context));
        IWICColorContext* contexts[] = {context.get()};
        ASSERT_HRESULT_SUCCEEDED(frame->GetColorContexts(1, contexts, &profiles));
        UINT size = 0;
        ASSERT_HRESULT_SUCCEEDED(context->GetProfileBytes(0, nullptr, &size));
        EXPECT_GT(size, 128u); // the header of a profile
    }

    wil::com_ptr<IWICMetadataQueryReader> metadata;
    const HRESULT result = frame->GetMetadataQueryReader(&metadata);
    ASSERT_EQ(SUCCEEDED(result), test.hasExif);
    if (test.hasExif)
    {
        wil::unique_prop_variant maker;
        ASSERT_HRESULT_SUCCEEDED(metadata->GetMetadataByName(L"/ifd/{ushort=271}", &maker));
        ASSERT_EQ(maker.vt, VT_LPSTR);
        EXPECT_STREQ(maker.pszVal, "LibreCodecs");

        // The picture is upright already, so nothing may tell the program to turn it again.
        wil::unique_prop_variant orientation;
        if (SUCCEEDED(metadata->GetMetadataByName(L"/ifd/{ushort=274}", &orientation)))
        {
            EXPECT_EQ(orientation.uiVal, 1);
        }
    }
}

TEST_P(PictureFile, SurvivesDamage)
{
    const std::vector<uint8_t> original = ReadFile(MediaPath(GetParam().file));
    std::vector<std::vector<uint8_t>> variants;
    for (size_t length = 0; length < original.size(); length += original.size() / 20)
    {
        variants.emplace_back(original.begin(), original.begin() + static_cast<ptrdiff_t>(length));
    }
    for (size_t position = 0; position < original.size(); position += original.size() / 60)
    {
        variants.push_back(original);
        variants.back()[position] ^= 0xff;
    }
    for (const std::vector<uint8_t>& data : variants)
    {
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
        const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_ImageDecoder);
        DWORD capability = 0;
        decoder->QueryCapability(stream.get(), &capability);
        if (FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand)))
        {
            continue;
        }
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        ASSERT_HRESULT_SUCCEEDED(decoder->GetFrame(0, &frame));
        UINT width = 0;
        UINT height = 0;
        ASSERT_HRESULT_SUCCEEDED(frame->GetSize(&width, &height));
        uint8_t pixel[4];
        const WICRect corner{static_cast<INT>(width) - 1, static_cast<INT>(height) - 1, 1, 1};
        frame->CopyPixels(&corner, sizeof(pixel), sizeof(pixel), pixel); // may fail, must not crash
    }
}

INSTANTIATE_TEST_SUITE_P(Media, PictureFile, ::testing::ValuesIn(kPictures), CaseName);

TEST(ImageDecoder, DeclaresWhatItCanDo)
{
    const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_ImageDecoder);
    const auto stream = OpenStream("picture.heic");
    LARGE_INTEGER position{};
    position.QuadPart = 5;
    ASSERT_HRESULT_SUCCEEDED(stream->Seek(position, STREAM_SEEK_SET, nullptr));
    DWORD capability = 0;
    ASSERT_HRESULT_SUCCEEDED(decoder->QueryCapability(stream.get(), &capability));
    EXPECT_TRUE(capability & WICBitmapDecoderCapabilityCanDecodeAllImages);
    ULARGE_INTEGER after{};
    ASSERT_HRESULT_SUCCEEDED(stream->Seek({}, STREAM_SEEK_CUR, &after));
    EXPECT_EQ(after.QuadPart, 5u) << "the stream was not put back";
}

TEST(ImageDecoder, RefusesOtherFiles)
{
    for (const char* name : {"picture.png", "sorenson.flv", "generate.ps1"})
    {
        const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_ImageDecoder);
        EXPECT_HRESULT_FAILED(decoder->Initialize(OpenStream(name).get(), WICDecodeMetadataCacheOnDemand)) << name;
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        EXPECT_EQ(decoder->GetFrame(0, &frame), WINCODEC_ERR_NOTINITIALIZED);
    }
}

TEST(ImageDecoder, WorksOnSeveralThreads)
{
    const auto frame = OpenPicture(OpenStream("picture-grid.heic").get());
    std::vector<std::vector<uint8_t>> results(8);
    {
        std::vector<std::jthread> threads;
        for (auto& result : results)
        {
            threads.emplace_back([&result, frame] {
                result.resize(size_t{4} * 320 * 240);
                EXPECT_HRESULT_SUCCEEDED(
                    frame->CopyPixels(nullptr, 4 * 320, static_cast<UINT>(result.size()), result.data()));
            });
        }
    }
    for (const auto& result : results)
    {
        EXPECT_EQ(result, results[0]);
    }
}

// --- Thumbnails --------------------------------------------------------------------------------------------------

Bitmap MakeThumbnail(const std::string& name, UINT size, WTS_ALPHATYPE* alphaType = nullptr)
{
    const auto provider = CreateComponent<IThumbnailProvider>(lc::CLSID_ThumbnailProvider);
    THROW_IF_FAILED(provider.query<IInitializeWithStream>()->Initialize(OpenStream(name).get(), STGM_READ));
    wil::unique_hbitmap handle;
    WTS_ALPHATYPE type = WTSAT_UNKNOWN;
    THROW_IF_FAILED(provider->GetThumbnail(size, &handle, &type));
    if (alphaType)
    {
        *alphaType = type;
    }
    wil::com_ptr<IWICBitmap> bitmap;
    THROW_IF_FAILED(ImagingFactory()->CreateBitmapFromHBITMAP(
        handle.get(), nullptr, type == WTSAT_ARGB ? WICBitmapUsePremultipliedAlpha : WICBitmapIgnoreAlpha, &bitmap));
    return ReadPixels(bitmap.get());
}

TEST(Thumbnail, ShowsThePicture)
{
    wil::com_ptr<IWICBitmapDecoder> decoder;
    ASSERT_HRESULT_SUCCEEDED(ImagingFactory()->CreateDecoderFromFilename(
        MediaPath("picture.png").c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    ASSERT_HRESULT_SUCCEEDED(decoder->GetFrame(0, &frame));
    wil::com_ptr<IWICBitmapScaler> scaler;
    ASSERT_HRESULT_SUCCEEDED(ImagingFactory()->CreateBitmapScaler(&scaler));
    ASSERT_HRESULT_SUCCEEDED(scaler->Initialize(frame.get(), 128, 96, WICBitmapInterpolationModeFant));
    const Bitmap expected = ReadPixels(scaler.get());

    for (const PictureCase& test : kPictures)
    {
        if (!test.hasAlpha)
        {
            const Bitmap actual = MakeThumbnail(test.file, 128);
            ASSERT_EQ(actual.width, 128u) << test.file;
            ASSERT_EQ(actual.height, 96u) << test.file;
            EXPECT_GE(Psnr(actual.pixels, expected.pixels), std::min(test.similarity, 28.0)) << test.file;
        }
    }
}

TEST(Thumbnail, KeepsTransparency)
{
    WTS_ALPHATYPE alphaType = WTSAT_UNKNOWN;
    const Bitmap bitmap = MakeThumbnail("picture-alpha.heic", 96, &alphaType);
    EXPECT_EQ(alphaType, WTSAT_ARGB);
    EXPECT_LT(bitmap.pixels[3], 16);                         // the first row is transparent
    EXPECT_GT(bitmap.pixels[bitmap.pixels.size() - 1], 239); // the last one is not
}

TEST(Thumbnail, WorksForVideo)
{
    for (const char* name :
         {"sorenson.flv", "dnxhr-hq.mxf", "mpeg2-422.mxf", "hevc-main.hevc", "av1-main.ivf", "rv20.rm", "theora.ogv"})
    {
        const Bitmap bitmap = MakeThumbnail(name, 160);
        EXPECT_EQ(std::max(bitmap.width, bitmap.height), 160u) << name;
        const auto [darkest, brightest] = std::ranges::minmax(bitmap.pixels);
        EXPECT_GT(brightest - darkest, 100) << name << " is empty";
    }
}

TEST(Thumbnail, FailsForOtherFiles)
{
    for (const char* name : {"picture.png", "ac3-51.ac3"})
    {
        const auto provider = CreateComponent<IThumbnailProvider>(lc::CLSID_ThumbnailProvider);
        ASSERT_HRESULT_SUCCEEDED(
            provider.query<IInitializeWithStream>()->Initialize(OpenStream(name).get(), STGM_READ));
        wil::unique_hbitmap handle;
        WTS_ALPHATYPE type = WTSAT_UNKNOWN;
        EXPECT_HRESULT_FAILED(provider->GetThumbnail(96, &handle, &type)) << name;
    }
}

} // namespace
} // namespace lctest
