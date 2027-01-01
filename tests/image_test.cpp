// Opens still pictures the way Photos and Explorer do.

#include "pch.h"

#include "common/guids.h"
#include "image/blend.h"
#include "image/exr_header.h"
#include "image/light.h"
#include "image/open_picture.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <propsys.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <wincodecsdk.h>

#include <atomic>
#include <filesystem>
#include <limits>
#include <set>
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

const GUID& DecoderFor(const std::filesystem::path& file)
{
    for (const lc::ImagingClass& type : lc::ImagingClasses())
    {
        for (const lc::PictureFormat& format : type.formats)
        {
            if (std::ranges::any_of(format.extensions, [&](const wchar_t* each) { return file.extension() == each; }))
            {
                return type.clsid;
            }
        }
    }
    return lc::CLSID_PictureDecoder;
}

wil::com_ptr<IWICBitmapFrameDecode> OpenPicture(const std::string& name)
{
    const auto decoder = CreateComponent<IWICBitmapDecoder>(DecoderFor(name));
    THROW_IF_FAILED(decoder->Initialize(OpenStream(name).get(), WICDecodeMetadataCacheOnDemand));
    UINT frames = 0;
    THROW_IF_FAILED(decoder->GetFrameCount(&frames));
    THROW_HR_IF(E_UNEXPECTED, frames != 1);
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    return frame;
}

// What a program shows that knows about colour profiles.
Bitmap ReadOnScreen(IWICBitmapFrameDecode* frame)
{
    wil::com_ptr<IWICColorContext> source;
    THROW_IF_FAILED(ImagingFactory()->CreateColorContext(&source));
    IWICColorContext* contexts[] = {source.get()};
    UINT profiles = 0;
    THROW_IF_FAILED(frame->GetColorContexts(1, contexts, &profiles));
    if (profiles == 0)
    {
        return ReadPixels(frame);
    }
    wil::com_ptr<IWICColorContext> screen;
    THROW_IF_FAILED(ImagingFactory()->CreateColorContext(&screen));
    constexpr UINT kSrgb = 1;
    THROW_IF_FAILED(screen->InitializeFromExifColorSpace(kSrgb));
    wil::com_ptr<IWICColorTransform> transform;
    THROW_IF_FAILED(ImagingFactory()->CreateColorTransformer(&transform));
    THROW_IF_FAILED(transform->Initialize(frame, source.get(), screen.get(), GUID_WICPixelFormat32bppBGRA));
    return ReadPixels(transform.get());
}

// The colours of what is invisible do not matter, and those of the rest as much as they can be seen.
Bitmap LayOnPaper(Bitmap bitmap)
{
    for (size_t i = 0; i < bitmap.pixels.size(); i += 4)
    {
        const int opacity = bitmap.pixels[i + 3];
        for (size_t channel = 0; channel < 3; ++channel)
        {
            uint8_t& color = bitmap.pixels[i + channel];
            color = static_cast<uint8_t>((color * opacity + 255 * (255 - opacity) + 127) / 255);
        }
    }
    return bitmap;
}

Bitmap WithoutColors(Bitmap bitmap)
{
    for (size_t i = 0; i < bitmap.pixels.size(); i += 4)
    {
        const int grey =
            (bitmap.pixels[i] * 114 + bitmap.pixels[i + 1] * 587 + bitmap.pixels[i + 2] * 299 + 500) / 1000;
        std::fill_n(bitmap.pixels.begin() + static_cast<ptrdiff_t>(i), 3, static_cast<uint8_t>(grey));
    }
    return bitmap;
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
    {"picture.jxl", false, false, true, 45},
    {"picture-alpha.jxl", true, false, false, 99},
    {"picture-wide.jxl", false, true, false, 40},
    {"picture-hdr.jxl", false, false, false, 26},
    {"picture.psd", false, true, false, 40},
    {"picture-alpha.psd", true, false, false, 45},
    {"picture-alpha.psb", true, false, false, 45},
    {"picture-ink.psd", false, false, false, 24}, // there is no ink for many of the colours
    {"picture-lab.psd", false, false, false, 38},
    {"picture.exr", false, false, false, 45},
    {"picture-alpha.exr", true, false, false, 45},
    {"picture.hdr", false, false, false, 40},
    {"picture.j2k", false, false, false, 40},
    {"picture-wide.jp2", false, true, false, 38},
    {"picture-alpha.qoi", true, false, false, 99},
    {"picture.pcx", false, false, false, 99},
    {"picture-half.tga", false, false, false, 99},
    {"picture-half.ppm", false, false, false, 99},
    {"picture-half.pfm", false, false, false, 45},
    {"picture-half.sgi", false, false, false, 99},
    {"picture-half.ras", false, false, false, 99},
    {"picture-half.dpx", false, false, false, 45},
    {"picture-phone.dng", false, true, true, 38},
    {"picture-half-linear.dng", false, false, true, 45}, // the rest was not developed by anybody yet
    {"picture-half-mosaic.dng", false, false, true, 27},
    {"picture-mosaic.dng", false, false, true, 30},
    {"picture.gpr", false, false, true, 32},
    {"picture.nef", false, true, true, 38},
    {"picture.orf", false, false, true, 38},
    {"picture.mrw", false, false, true, 38},
    {"picture-half.mef", false, false, true, 99},
    {"picture.raf", false, false, true, 38},
    {"picture.cr3", false, false, true, 38},
    {"picture.crw", false, false, true, 38},
    {"picture-half-grey-scan.dcm", false, false, false, 60},
    {"picture-half-grey-negative.dcm", false, false, false, 60},
    {"picture-half-slices.dcm", false, false, false}, // its palette has 256 colours
    {"picture-half-runs.dcm", false, false, false, 99},
    {"picture-half-film.dcm", false, false, false, 36},
    {"picture-half-swapped.dcm", false, false, false, 99},
    {"picture-alpha.xcf", true, false, false, 99},
    {"picture-half-groups.xcf", false, false, false, 99},
    {"picture-half-light.xcf", false, false, false, 99},
    {"picture-half-palette.xcf", false, false, false},
    {"picture.kra", false, false, false, 99},
    {"picture-alpha.ora", true, false, false, 99},
    {"picture-alpha.dds", true, false, false, 38},
    {"picture-half-blocks.dds", false, false, false, 45},
    {"picture-half-dull.dds", false, false, false, 38},
    {"picture-half-light.dds", false, false, false, 44},
    {"picture-half-grey.dds", false, false, false, 50},
    {"picture-half-masks.dds", false, false, false, 39},
};

bool IsGrey(std::string_view file) noexcept
{
    return file.ends_with(".pfm") || file.find("grey") != file.npos;
}

// What a sample looks like.
Bitmap ReadOriginalOf(const PictureCase& test)
{
    const std::string_view file = test.file;
    const Bitmap original = ReadOriginal(test.hasAlpha                    ? "picture-alpha.png"
                                         : file.find("half") != file.npos ? "picture-half.png"
                                                                          : "picture.png");
    return IsGrey(file) ? WithoutColors(original) : LayOnPaper(original);
}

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
    const Bitmap expected = ReadOriginalOf(test);
    const auto frame = OpenPicture(test.file);

    WICPixelFormatGUID format{};
    ASSERT_HRESULT_SUCCEEDED(frame->GetPixelFormat(&format));
    EXPECT_EQ(format, test.hasAlpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR);

    const Bitmap actual = LayOnPaper(ReadOnScreen(frame.get()));
    ASSERT_EQ(actual.width, expected.width);
    ASSERT_EQ(actual.height, expected.height);
    EXPECT_GE(Psnr(actual.pixels, expected.pixels), test.similarity);
}

TEST_P(PictureFile, CanBeReadInPieces)
{
    const auto frame = OpenPicture(GetParam().file);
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
    const auto frame = OpenPicture(test.file);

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
        const auto decoder = CreateComponent<IWICBitmapDecoder>(DecoderFor(GetParam().file));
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
    for (const lc::ImagingClass& type : lc::ImagingClasses())
    {
        for (const char* name : {"picture.png", "sorenson.flv", "generate.ps1"})
        {
            const auto decoder = CreateComponent<IWICBitmapDecoder>(type.clsid);
            EXPECT_EQ(decoder->Initialize(OpenStream(name).get(), WICDecodeMetadataCacheOnDemand),
                      WINCODEC_ERR_UNKNOWNIMAGEFORMAT)
                << name;
            wil::com_ptr<IWICBitmapFrameDecode> frame;
            EXPECT_EQ(decoder->GetFrame(0, &frame), WINCODEC_ERR_NOTINITIALIZED);
        }
    }
}

// --- Raw photos --------------------------------------------------------------------------------------------------

TEST(RawPhoto, SaysHowItWasTaken)
{
    for (const PictureCase& test : kPictures)
    {
        if (DecoderFor(test.file) != lc::CLSID_RawPhotoDecoder)
        {
            continue;
        }
        const auto frame = OpenPicture(test.file);
        wil::com_ptr<IWICMetadataQueryReader> metadata;
        ASSERT_HRESULT_SUCCEEDED(frame->GetMetadataQueryReader(&metadata)) << test.file;
        for (const wchar_t* name : {L"/ifd/{ushort=272}", L"/ifd/exif/{ushort=36867}", L"System.Photo.DateTaken"})
        {
            wil::unique_prop_variant value;
            EXPECT_HRESULT_SUCCEEDED(metadata->GetMetadataByName(name, &value))
                << test.file << ' ' << std::filesystem::path(name).string();
        }
        // Only the programs of the maker understand this, and it can be long.
        wil::unique_prop_variant notes;
        EXPECT_HRESULT_FAILED(metadata->GetMetadataByName(L"/ifd/exif/{ushort=37500}", &notes)) << test.file;
    }
}

// What the sensor has seen in this one is twice as wide as the finished photo.
Bitmap Halve(const Bitmap& large)
{
    Bitmap half{.width = large.width / 2, .height = large.height / 2};
    const size_t stride = size_t{4} * large.width;
    for (size_t y = 0; y < half.height; ++y)
    {
        for (size_t x = 0; x < size_t{4} * half.width; ++x)
        {
            const uint8_t* place = large.pixels.data() + 2 * y * stride + x / 4 * 8 + x % 4;
            const int sum = place[0] + place[4] + place[stride] + place[stride + 4];
            half.pixels.push_back(static_cast<uint8_t>((sum + 2) / 4));
        }
    }
    return half;
}

// The TIFF directories in the NEF and DNG have opposite byte orders and turn their photos in opposite directions.
// Report the direction of the decoded pixels, not that of the sensor, even to viewers that look for the tag.
TEST(RawPhoto, TellsTheViewerItHasAlreadyTurnedThePixels)
{
    for (const char* name : {"picture.nef", "picture-phone.dng"})
    {
        SCOPED_TRACE(name);
        const auto frame = OpenPicture(name);
        const Bitmap photo = ReadPixels(frame.get());
        EXPECT_EQ(photo.width, 320u);
        EXPECT_EQ(photo.height, 240u);
        wil::com_ptr<IWICMetadataQueryReader> metadata;
        ASSERT_HRESULT_SUCCEEDED(frame->GetMetadataQueryReader(&metadata));
        wil::unique_prop_variant orientation;
        ASSERT_HRESULT_SUCCEEDED(metadata->GetMetadataByName(L"/ifd/{ushort=274}", &orientation));
        ASSERT_EQ(orientation.vt, VT_UI2);
        EXPECT_EQ(orientation.uiVal, 1);
    }
}

TEST(RawPhoto, IsDevelopedInFullSize)
{
    const Bitmap photo = ReadPixels(OpenPicture("picture-phone-large.dng").get());
    ASSERT_EQ(photo.width, 640u);
    ASSERT_EQ(photo.height, 480u);
    EXPECT_GE(Psnr(Halve(photo).pixels, ReadOriginal("picture.png").pixels), 34.0);
}

TEST(RawPhoto, IsShownWhenItsEndIsMissing)
{
    std::vector<uint8_t> data = ReadFile(MediaPath("picture-phone-large.dng"));
    data.resize(data.size() * 3 / 4);
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_RawPhotoDecoder);
    ASSERT_HRESULT_SUCCEEDED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    ASSERT_HRESULT_SUCCEEDED(decoder->GetFrame(0, &frame));
    const Bitmap photo = ReadPixels(frame.get());
    ASSERT_EQ(photo.width, 640u);
    ASSERT_EQ(photo.height, 480u);
    EXPECT_GE(Psnr(Halve(photo).pixels, ReadOriginal("picture.png").pixels), 34.0);
}

wil::com_ptr<IStream> WriteTiffFile()
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(nullptr, 0));
    wil::com_ptr<IWICBitmapEncoder> encoder;
    THROW_IF_FAILED(ImagingFactory()->CreateEncoder(GUID_ContainerFormatTiff, nullptr, &encoder));
    THROW_IF_FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    wil::com_ptr<IWICBitmapFrameEncode> frame;
    THROW_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
    THROW_IF_FAILED(frame->Initialize(nullptr));
    THROW_IF_FAILED(frame->WriteSource(OpenPicture("picture.heic").get(), nullptr));
    THROW_IF_FAILED(frame->Commit());
    THROW_IF_FAILED(encoder->Commit());
    return stream;
}

// Windows asks us first, although it also knows these files, as long as they are not too new. It shows the finished
// photo in them, but does not mind if that is a small one.
TEST(RawPhoto, StaysWithWindowsIfThatShowsAsMuch)
{
    const auto isOurs = [](const char* name, bool isOlder) {
        std::vector<uint8_t> file = ReadFile(MediaPath(name));
        if (isOlder)
        {
            // The version that a program has to know is 1.7, and becomes 1.4.
            constexpr std::array<uint8_t, 9> kVersion = {0xc6, 0x13, 0, 1, 0, 0, 0, 4, 1};
            constexpr std::array<uint8_t, 9> kLittleEndianVersion = {0x13, 0xc6, 1, 0, 4, 0, 0, 0, 1};
            const auto rest = std::ranges::search(file, file[0] == 'I' ? kLittleEndianVersion : kVersion).end();
            THROW_HR_IF(E_UNEXPECTED, rest == file.end());
            *rest = 4;
        }
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(file.data(), static_cast<UINT>(file.size())));
        DWORD capability = 0;
        const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_RawPhotoDecoder);
        return SUCCEEDED(decoder->QueryCapability(stream.get(), &capability));
    };
    EXPECT_TRUE(isOurs("picture-phone.dng", false));
    EXPECT_FALSE(isOurs("picture-phone.dng", true));
    EXPECT_TRUE(isOurs("picture-phone-large.dng", true)) << "the finished photo has half of the size";
    EXPECT_TRUE(isOurs("picture-half.mef", false)) << "a very small one comes first";
}

// Windows opens these itself.
TEST(RawPhoto, IsNoOrdinaryTiffFile)
{
    const auto stream = WriteTiffFile();
    const auto decoder = CreateComponent<IWICBitmapDecoder>(lc::CLSID_RawPhotoDecoder);
    DWORD capability = 0;
    EXPECT_EQ(decoder->QueryCapability(stream.get(), &capability), WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
    EXPECT_EQ(capability, 0u);
    EXPECT_EQ(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand), WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
}

// Explorer asks us for the thumbnails of all raw photos. Those that we do not know must not lose what they had.
TEST(RawPhoto, HasTheThumbnailOfWindowsIfWeHaveNone)
{
    const auto provider = CreateComponent<IThumbnailProvider>(lc::CLSID_ThumbnailProvider);
    ASSERT_HRESULT_SUCCEEDED(provider.query<IInitializeWithStream>()->Initialize(WriteTiffFile().get(), STGM_READ));
    wil::unique_hbitmap thumbnail;
    WTS_ALPHATYPE type = WTSAT_UNKNOWN;
    const HRESULT result = provider->GetThumbnail(128, &thumbnail, &type);
    if (result == REGDB_E_CLASSNOTREG)
    {
        GTEST_SKIP() << "This Windows makes no thumbnails";
    }
    ASSERT_HRESULT_SUCCEEDED(result);
    BITMAP bitmap{};
    ASSERT_NE(GetObjectW(thumbnail.get(), sizeof(bitmap), &bitmap), 0);
    EXPECT_EQ(bitmap.bmWidth, 128);
    EXPECT_EQ(std::abs(bitmap.bmHeight), 96);
}

TEST(ImageDecoder, WorksOnSeveralThreads)
{
    const auto frame = OpenPicture("picture-grid.heic");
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

// --- Telling pictures apart --------------------------------------------------------------------------------------

TEST(PictureFormats, AreWellFormed)
{
    std::set<std::wstring_view> extensions;
    for (const lc::ImagingClass& type : lc::ImagingClasses())
    {
        for (const lc::PictureFormat& format : type.formats)
        {
            // Without one, it is another way to write files of the next format.
            ASSERT_TRUE(!format.extensions.empty() || &format != &type.formats.back());
            for (const std::wstring_view extension : format.extensions)
            {
                EXPECT_TRUE(extension.starts_with(L'.') && extension.size() > 1);
                EXPECT_TRUE(extensions.insert(extension).second);
            }
            EXPECT_EQ(format.mimeTypes.empty(), format.extensions.empty());
            for (const std::wstring_view mimeType : format.mimeTypes)
            {
                EXPECT_TRUE(mimeType.starts_with(L"image/") || mimeType.starts_with(L"application/"));
            }
            ASSERT_FALSE(format.patterns.empty());
            for (const std::vector<lc::FilePattern>& patterns : {format.patterns, format.unknownToWindows})
            {
                for (const lc::FilePattern& pattern : patterns)
                {
                    EXPECT_FALSE(pattern.bytes.empty());
                    ASSERT_EQ(pattern.bytes.size(), pattern.mask.size());
                    for (size_t i = 0; i < pattern.bytes.size(); ++i)
                    {
                        EXPECT_EQ(pattern.bytes[i] & ~pattern.mask[i], 0) << "a bit that does not matter is set";
                    }
                }
            }
        }
    }
    for (const lc::OtherName& name : lc::OtherNames())
    {
        EXPECT_TRUE(extensions.insert(name.extension).second);
        EXPECT_TRUE(std::wstring_view(name.mimeType).starts_with(L"image/"));
    }
}

// Several threads share the work. Nothing may be left out, and nothing done twice.
TEST(Work, IsDoneOnce)
{
    for (const int count : {0, 1, 2, 7, 1000})
    {
        std::vector<std::atomic<int>> parts(static_cast<size_t>(count));
        lc::WorkOnParts(count, [&](int part) { ++parts[static_cast<size_t>(part)]; });
        EXPECT_TRUE(std::ranges::all_of(parts, [](const auto& times) { return times == 1; })) << count;

        std::vector<std::atomic<int>> rows(static_cast<size_t>(count));
        lc::WorkOnRows(count, [&](int first, int last) {
            for (int row = first; row < last; ++row)
            {
                ++rows[static_cast<size_t>(row)];
            }
        });
        EXPECT_TRUE(std::ranges::all_of(rows, [](const auto& times) { return times == 1; })) << count;
    }
    EXPECT_EQ(lc::ThreadsFor(0), 1);
    EXPECT_EQ(lc::ThreadsFor(512 * 512), 1) << "The others would only have to be waited for.";
}

// A thread that throws ends the program, which is not ours. So that happens where somebody can do something about it.
TEST(Work, PassesProblemsOn)
{
    std::atomic<int> active{0};
    const auto work = [&](int part) {
        ++active;
        const auto done = wil::scope_exit([&] { --active; });
        Sleep(1);
        THROW_HR_IF(E_OUTOFMEMORY, part % 5 == 3);
    };
    EXPECT_THROW(lc::WorkOnParts(100, work), wil::ResultException);
    EXPECT_EQ(active, 0) << "Somebody still works with what is not there any more.";
    EXPECT_NO_THROW(lc::WorkOnParts(3, work));
    EXPECT_THROW(lc::WorkOnParts(4, [&](int) { lc::WorkOnParts(8, work); }), wil::ResultException)
        << "within another one";
}

// Explorer asks us about films as well, and some of these formats hardly have anything to recognise them by.
TEST(PictureFormats, AreToldByTheFirstBytes)
{
    int pictures = 0;
    for (const auto& entry : std::filesystem::directory_iterator(MediaPath("")))
    {
        // The samples for the thumbnail provider have their own subdirectory.
        if (!entry.is_regular_file())
        {
            continue;
        }
        const std::string name = entry.path().filename().string();
        const auto input = lc::InputStream::Create(OpenStream(name).get());
        const lc::PictureFormat* format = lc::FindPictureFormat(*input);
        const std::wstring extension = entry.path().extension().wstring();
        const bool isPicture = name.starts_with("picture") && extension != L".png";
        ASSERT_EQ(format != nullptr, isPicture) << name;
        if (format && extension != L".pfm")
        {
            EXPECT_TRUE(std::ranges::any_of(format->extensions, [&](const wchar_t* each) { return each == extension; }))
                << name;
            ++pictures;
        }
    }
    EXPECT_GT(pictures, 30);
}

// Archives say what they are in their first file, which looks a bit different with every program.
TEST(PictureFormats, KnowTheArchivesOfPaintingPrograms)
{
    using namespace std::string_literals;
    const std::string kind = "application/x-krita";
    const std::string bits = "\x01\x13\0\xec\xff"s;                    // that nothing is compressed in what follows
    const std::string space = "\x01\0\x10\0"s + std::string(16, '\5'); // for the length of large files
    for (const std::string& text : {kind, bits + kind, space + kind, space + bits + kind})
    {
        const std::string file = "PK\3\4"s + std::string(26, '\7') + "mimetype" + text + "PK\3\4";
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(file.data()), static_cast<UINT>(file.size())));
        const lc::PictureFormat* format = lc::FindPictureFormat(*lc::InputStream::Create(stream.get()));
        ASSERT_NE(format, nullptr);
        EXPECT_STREQ(format->extensions.front(), L".kra");
    }
}

lc::Picture DecodeFile(std::string_view file)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(file.data()), static_cast<UINT>(file.size())));
    auto input = lc::InputStream::Create(stream.get());
    const lc::PictureFormat* format = lc::FindPictureFormat(*input);
    THROW_HR_IF_NULL(E_UNEXPECTED, format);
    return lc::OpenPicture(*format, std::move(input))->Decode();
}

// Many a first program that calculates a picture writes it like this, and with numbers that cannot be.
TEST(PortableText, MayBeALittleWrong)
{
    const auto show = [](std::string_view file) {
        const lc::Picture picture = DecodeFile(file);
        std::vector<int> numbers = {picture.width, picture.height};
        for (size_t i = 0; i < picture.pixels.size(); i += 4)
        {
            numbers.insert(numbers.end(), {picture.pixels[i + 2], picture.pixels[i + 1], picture.pixels[i]});
        }
        return numbers;
    };
    using Numbers = std::vector<int>;
    EXPECT_EQ(show("P3\n2 1\n255\n256 -5 nan\n1 2 3\n"), (Numbers{2, 1, 255, 0, 0, 1, 2, 3}));
    EXPECT_EQ(show("P3 # colours\n# two\n2 1 255 9 8 7 # one\n6 5 4"), (Numbers{2, 1, 9, 8, 7, 6, 5, 4}));
    EXPECT_EQ(show("P3\n1 2\n255\n9 8 7\n6"), (Numbers{1, 2, 9, 8, 7, 6, 0, 0})) << "the end is missing";
    EXPECT_EQ(show("P2\n2 1\n1000\n1000 0"), (Numbers{2, 1, 255, 255, 255, 0, 0, 0}));
    EXPECT_EQ(show("P1\n3 2\n101 0\n1 0"), (Numbers{3,   2,   0,   0, 0, 255, 255, 255, 0,  0, 0, //
                                                    255, 255, 255, 0, 0, 0,   255, 255, 255}));
    EXPECT_THROW(show("P3\n60000 60000\n255\n1 2 3"), wil::ResultException);
}

// A renderer has stored the distances first, and one of the lamps next to the finished picture.
TEST(PictureFormats, FindTheFinishedPictureOfARenderer)
{
    const lc::ExrPicture found = lc::FindExrPicture(ReadFile(MediaPath("picture-alpha.exr")));
    EXPECT_EQ(found.part, 1);
    EXPECT_EQ(found.layer, "Scene.Combined");
    EXPECT_FALSE(found.chromaticities);

    const lc::ExrPicture film = lc::FindExrPicture(ReadFile(MediaPath("picture.exr")));
    EXPECT_EQ(film.part, 0);
    EXPECT_EQ(film.layer, "");
    ASSERT_TRUE(film.chromaticities);
    EXPECT_FLOAT_EQ((*film.chromaticities)[0], 0.708f);
}

// Medical files write some of their numbers as a text, and pictures can consist of fractions. In a damaged file, both
// can be something that is no number.
TEST(MedicalPicture, NumbersMayBeNone)
{
    using namespace std::string_literals;
    const auto draw = [](const char* name, const std::vector<std::pair<std::string, std::string>>& changes,
                         const std::vector<float>& numbers = {}) {
        const std::vector<uint8_t> bytes = ReadFile(MediaPath(name));
        std::string file(bytes.begin(), bytes.end());
        for (const auto& [from, to] : changes)
        {
            const size_t place = file.rfind(from); // The first one can belong to a small picture for lists.
            THROW_HR_IF(E_UNEXPECTED, place == file.npos);
            file.replace(place, to.size(), to);
        }
        memcpy(file.data() + (numbers.empty() ? 0 : file.rfind("\xe0\x7f\x08\0"s) + 8), numbers.data(),
               numbers.size() * sizeof(float));
        return DecodeFile(file);
    };
    const char* const scan = "picture-half-grey-scan.dcm";
    EXPECT_EQ(draw(scan, {{"520.5", "nan  "}}).pixels, draw(scan, {{"520.5", "none "}}).pixels);
    const lc::Picture usual = draw(scan, {});
    const std::string darkness = "\x28\0\x50\x10"
                                 "DS\x08\0"
                                 "520.5\\0 "s;
    const lc::Picture endless = draw(scan, {{darkness, "\x28\0\x30\0"
                                                       "DS\x08\0"
                                                       "inf\\inf "s}}); // is how large the pixels are
    EXPECT_EQ(endless.width, usual.width);
    EXPECT_EQ(endless.height, usual.height);

    // A palette says what colour a number has.
    const auto show = [&](const std::vector<float>& numbers) {
        return draw("picture-half-slices.dcm",
                    {{"\x28\0\0\1\2\0\0\0\x08\0"s, "\x28\0\0\1\2\0\0\0\x20\0"s},
                     {"\x28\0\1\1\2\0\0\0\x08\0"s, "\x28\0\1\1\2\0\0\0\x20\0"s},
                     {"\x28\0\x08\0\2\0\0\0"
                      "3 "s,
                      "\x28\0\x08\0\2\0\0\0"
                      "1 "s},
                     {"\xe0\x7f\x10\0"s, "\xe0\x7f\x08\0"s}},
                    numbers)
            .pixels;
    };
    constexpr float kEndless = std::numeric_limits<float>::infinity();
    EXPECT_EQ(show({std::numeric_limits<float>::quiet_NaN(), kEndless, -kEndless, 1e30f}), show({0, 255, 0, 255}));
}

// --- Light -------------------------------------------------------------------------------------------------------

// Shades of grey, as the screen shows them.
std::vector<int> ShowLight(const std::vector<float>& light)
{
    const lc::FramePtr frame = lc::AllocateFrame();
    frame->format = AV_PIX_FMT_GRAYF32;
    frame->width = static_cast<int>(light.size());
    frame->height = 1;
    lc::ThrowIfAvFailed(av_frame_get_buffer(frame.get(), 0));
    memcpy(frame->data[0], light.data(), light.size() * sizeof(float));
    const lc::Picture picture = lc::RenderLight(*frame, {});
    std::vector<int> shown;
    for (size_t i = 0; i < picture.pixels.size(); i += 4)
    {
        EXPECT_EQ(picture.pixels[i], picture.pixels[i + 1]);
        EXPECT_EQ(picture.pixels[i], picture.pixels[i + 2]);
        shown.push_back(picture.pixels[i]);
    }
    return shown;
}

TEST(Light, LooksLikeColorsForAScreen)
{
    EXPECT_EQ(ShowLight({0, 0.001f, 0.18f, 0.5f, 1}), (std::vector<int>{0, 3, 118, 188, 255}));
}

TEST(Light, KeepsWhatIsBrighterThanPaper)
{
    std::vector<float> scene(1000, 0.18f);
    std::fill_n(scene.begin(), 100, 8.0f); // a lamp
    scene[100] = 0.5f;
    scene[101] = 1;
    scene[102] = 2;
    scene[103] = 4;
    const std::vector<int> shown = ShowLight(scene);
    EXPECT_EQ(shown[999], 118) << "the rest of the scene should not change";
    EXPECT_EQ(shown[100], 188);
    EXPECT_GT(shown[101], shown[100] + 10);
    EXPECT_GT(shown[102], shown[101] + 5);
    EXPECT_GT(shown[103], shown[102] + 2);
    EXPECT_GT(shown[0], shown[103]);
    EXPECT_EQ(shown[0], 255);
}

TEST(Light, CorrectsTheExposureWhenThereIsNothingToSee)
{
    // In the units of physicists, the sky is thousands of times as bright as white paper on a screen.
    const std::vector<int> bright = ShowLight({1000, 2000, 4000, 8000});
    EXPECT_GT(bright[0], 100);
    EXPECT_LT(bright[0], bright[1] - 5);
    EXPECT_LT(bright[1], bright[2] - 5);
    const std::vector<int> dark = ShowLight({0.00001f, 0.00002f, 0.00004f, 0.00004f});
    EXPECT_GT(dark[2], 50);
    EXPECT_LT(dark[0], dark[1] - 5);
}

TEST(Light, IgnoresWhatIsNoNumber)
{
    constexpr float kNothing = std::numeric_limits<float>::quiet_NaN();
    constexpr float kEndless = std::numeric_limits<float>::infinity();
    std::vector<float> scene(1000, 0.18f);
    scene[0] = kNothing;
    scene[1] = kEndless;
    scene[2] = -kEndless;
    scene[3] = -1;
    const std::vector<int> shown = ShowLight(scene);
    EXPECT_EQ(shown[0], 0);
    EXPECT_EQ(shown[1], 255);
    EXPECT_EQ(shown[2], 0);
    EXPECT_EQ(shown[3], 0);
    EXPECT_EQ(shown[4], 118);
}

TEST(Light, KnowsOtherPrimaries)
{
    const auto unchanged = lc::MatrixFromPrimaries({{0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f}});
    const auto wide = lc::MatrixFromPrimaries({{0.708f, 0.292f, 0.170f, 0.797f, 0.131f, 0.046f, 0.3127f, 0.3290f}});
    ASSERT_TRUE(unchanged);
    ASSERT_TRUE(wide);
    // The second one is in ITU-R BT.2087.
    const float expected[] = {1.6605f, -0.5876f, -0.0728f, -0.1246f, 1.1329f, -0.0083f, -0.0182f, -0.1006f, 1.1187f};
    for (size_t i = 0; i < 9; ++i)
    {
        EXPECT_NEAR((*unchanged)[i], i % 4 == 0 ? 1 : 0, 0.0001);
        EXPECT_NEAR((*wide)[i], expected[i], 0.001);
    }
    EXPECT_FALSE(lc::MatrixFromPrimaries({{0, 0, 0, 0, 0, 0, 0, 0}}));
}

// --- Layers ------------------------------------------------------------------------------------------------------

lc::BlendPixel Put(const lc::BlendPixel& above, const lc::BlendPixel& below, const lc::BlendRule& rule)
{
    std::array pixels = {below};
    const std::array source = {above};
    lc::Blend(pixels, source, rule);
    return pixels.front();
}

void ExpectNear(const lc::BlendPixel& actual, const lc::BlendPixel& expected)
{
    EXPECT_NEAR(actual.red, expected.red, 0.001);
    EXPECT_NEAR(actual.green, expected.green, 0.001);
    EXPECT_NEAR(actual.blue, expected.blue, 0.001);
    EXPECT_NEAR(actual.opacity, expected.opacity, 0.001);
}

// Where the colours are mixed makes a difference: half of the light is more than half of what a screen gets.
TEST(Blend, MixesColorsOrLight)
{
    const lc::BlendPixel white{1, 1, 1, 0.5f};
    const lc::BlendPixel black{0, 0, 0, 1};
    constexpr int kOldNormal = 0;
    constexpr int kNormal = 28;
    ExpectNear(Put(white, black, lc::BlendRule::Create(kOldNormal, 0, 0, 0)), {0.5f, 0.5f, 0.5f, 1});
    ExpectNear(Put(white, black, lc::BlendRule::Create(kNormal, 0, 0, 0)), {0.735f, 0.735f, 0.735f, 1});
    ExpectNear(Put(white, black, lc::BlendRule::Create(kNormal, 0, 2, 0)), {0.5f, 0.5f, 0.5f, 1});
    // On something that is half transparent itself, a third of the colour is from there.
    ExpectNear(Put(white, {0, 0, 0, 0.5f}, lc::BlendRule::Create(kOldNormal, 0, 0, 0)),
               {2 / 3.0f, 2 / 3.0f, 2 / 3.0f, 0.75f});
}

TEST(Blend, KnowsTheModesOfGimp)
{
    const lc::BlendPixel above{0.8f, 0.4f, 0.2f, 1};
    const lc::BlendPixel below{0.5f, 0.6f, 0.9f, 1};
    const std::pair<int, lc::BlendPixel> kModes[] = {
        {3, {0.4f, 0.24f, 0.18f, 1}},      // multiply
        {4, {0.9f, 0.76f, 0.92f, 1}},      // screen
        {6, {0.3f, 0.2f, 0.7f, 1}},        // difference
        {7, {1, 1, 1, 1}},                 // addition, which was limited in older versions
        {8, {0, 0.2f, 0.7f, 1}},           // subtract
        {9, {0.5f, 0.4f, 0.2f, 1}},        // darken
        {10, {0.8f, 0.6f, 0.9f, 1}},       // lighten
        {23, {0.8f, 0.52f, 0.84f, 1}},     // overlay
        {37, {0.9f, 0.6333f, 0.5f, 1}},    // hue
        {38, {0.225f, 0.39375f, 0.9f, 1}}, // saturation
        {40, {0.4444f, 0.5333f, 0.8f, 1}}, // value
        {44, {0.8f, 0.48f, 0.36f, 1}},     // hard light
        {46, {0.2f, 0.7f, 1.2f, 1}},       // grain extract
        {52, {0.5f, 0.52f, 0.74f, 1}},     // exclusion
    };
    for (const auto& [mode, expected] : kModes)
    {
        SCOPED_TRACE(mode);
        ExpectNear(Put(above, below, lc::BlendRule::Create(mode, 2, 2, 0)), expected);
    }
    // By tone, the brightness is that of the layer, and grey stays grey.
    const lc::BlendPixel grey =
        Put({0.25f, 0.25f, 0.25f, 1}, {0.75f, 0.75f, 0.75f, 1}, lc::BlendRule::Create(27, 3, 2, 0));
    ExpectNear(grey, {0.25f, 0.25f, 0.25f, 1});
}

// Most modes leave the shape of what is below as it is.
TEST(Blend, KnowsWhatIsVisible)
{
    const lc::BlendPixel above{1, 0, 0, 0.5f};
    const lc::BlendPixel nothing{};
    constexpr int kNormal = 28;
    constexpr int kMultiply = 30;
    EXPECT_EQ(Put(above, nothing, lc::BlendRule::Create(kNormal, 2, 2, 0)).opacity, 0.5f);
    EXPECT_EQ(Put(above, nothing, lc::BlendRule::Create(kMultiply, 2, 2, 0)).opacity, 0.0f);
    EXPECT_EQ(Put(above, {0, 0, 1, 1}, lc::BlendRule::Create(kNormal, 2, 2, 3)).opacity, 0.5f)
        << "clipped to the layer";
    EXPECT_EQ(Put(nothing, {0, 0, 1, 1}, lc::BlendRule::Create(kNormal, 2, 2, 4)).opacity, 0.0f) << "only both";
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

Bitmap SmallOriginal()
{
    wil::com_ptr<IWICBitmapDecoder> decoder;
    THROW_IF_FAILED(ImagingFactory()->CreateDecoderFromFilename(MediaPath("picture.png").c_str(), nullptr, GENERIC_READ,
                                                                WICDecodeMetadataCacheOnDemand, &decoder));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    wil::com_ptr<IWICBitmapScaler> scaler;
    THROW_IF_FAILED(ImagingFactory()->CreateBitmapScaler(&scaler));
    THROW_IF_FAILED(scaler->Initialize(frame.get(), 128, 96, WICBitmapInterpolationModeFant));
    return ReadPixels(scaler.get());
}

TEST(Thumbnail, ShowsThePicture)
{
    const Bitmap original = SmallOriginal();
    for (const PictureCase& test : kPictures)
    {
        if (!test.hasAlpha)
        {
            const Bitmap actual = MakeThumbnail(test.file, 128);
            ASSERT_EQ(actual.width, 128u) << test.file;
            ASSERT_EQ(actual.height, 96u) << test.file;
            const Bitmap expected = IsGrey(test.file) ? WithoutColors(original) : original;
            EXPECT_GE(Psnr(actual.pixels, expected.pixels), std::min(test.similarity, 28.0)) << test.file;
        }
    }
}

// Photoshop can leave the finished picture out to save space. Then the file only holds a small one of it.
TEST(Thumbnail, ShowsThePreviewOfPhotoshop)
{
    const Bitmap actual = MakeThumbnail("picture-missing.psd", 128);
    ASSERT_EQ(actual.width, 128u);
    ASSERT_EQ(actual.height, 96u);
    EXPECT_GE(Psnr(actual.pixels, SmallOriginal().pixels), 28.0);
}

TEST(Thumbnail, KeepsTransparency)
{
    for (const PictureCase& test : kPictures)
    {
        if (test.hasAlpha)
        {
            WTS_ALPHATYPE alphaType = WTSAT_UNKNOWN;
            const Bitmap bitmap = MakeThumbnail(test.file, 96, &alphaType);
            EXPECT_EQ(alphaType, WTSAT_ARGB) << test.file;
            EXPECT_LT(bitmap.pixels[3], 16) << test.file;                         // the first row is transparent
            EXPECT_GT(bitmap.pixels[bitmap.pixels.size() - 1], 239) << test.file; // the last one is not
        }
    }
}

TEST(Thumbnail, WorksForVideo)
{
    for (const char* name : {"sorenson.flv", "dnxhr-hq.mxf", "mpeg2-422.mxf", "hevc-main.hevc", "av1-main.ivf",
                             "av2-main10.mp4", "av2-main.ivf", "rv20.rm", "theora.ogv"})
    {
        const Bitmap bitmap = MakeThumbnail(name, 160);
        EXPECT_EQ(std::max(bitmap.width, bitmap.height), 160u) << name;
        const auto [darkest, brightest] = std::ranges::minmax(bitmap.pixels);
        EXPECT_GT(brightest - darkest, 100) << name << " is empty";
    }
}

TEST(Thumbnail, ShowsTheCoverOfMusic)
{
    const Bitmap cover = MakeThumbnail("tagged.aiff", 256);
    EXPECT_EQ(cover.width, 96u) << "it is not made larger than it is";
    EXPECT_EQ(cover.height, 72u);
    const Bitmap icon = MakeThumbnail("tagged.aiff", 32);
    EXPECT_EQ(icon.width, 32u);
    EXPECT_EQ(icon.height, 24u);

    wil::com_ptr<IWICBitmapDecoder> decoder;
    THROW_IF_FAILED(ImagingFactory()->CreateDecoderFromFilename(MediaPath("picture.png").c_str(), nullptr, GENERIC_READ,
                                                                WICDecodeMetadataCacheOnDemand, &decoder));
    wil::com_ptr<IWICBitmapFrameDecode> original;
    THROW_IF_FAILED(decoder->GetFrame(0, &original));
    wil::com_ptr<IWICBitmapScaler> scaler;
    THROW_IF_FAILED(ImagingFactory()->CreateBitmapScaler(&scaler));
    THROW_IF_FAILED(scaler->Initialize(original.get(), 96, 72, WICBitmapInterpolationModeFant));
    EXPECT_GE(Psnr(cover.pixels, ReadPixels(scaler.get()).pixels), 25.0);
}

// Such files come from programs that have converted a photo and kept its name. Explorer asks us because of that.
TEST(Thumbnail, DoesNotDependOnTheName)
{
    const Bitmap actual = MakeThumbnail("picture.png", 128);
    ASSERT_EQ(actual.width, 128u);
    ASSERT_EQ(actual.height, 96u);
    EXPECT_GE(Psnr(actual.pixels, SmallOriginal().pixels), 28.0);
}

TEST(Thumbnail, FailsWithoutPictures)
{
    const auto provider = CreateComponent<IThumbnailProvider>(lc::CLSID_ThumbnailProvider);
    ASSERT_HRESULT_SUCCEEDED(
        provider.query<IInitializeWithStream>()->Initialize(OpenStream("ac3-51.ac3").get(), STGM_READ));
    wil::unique_hbitmap handle;
    WTS_ALPHATYPE type = WTSAT_UNKNOWN;
    EXPECT_HRESULT_FAILED(provider->GetThumbnail(96, &handle, &type));
}

} // namespace
} // namespace lctest
