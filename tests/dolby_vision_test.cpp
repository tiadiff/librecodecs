// Films in the colours of Dolby Vision have to look like the same film in HDR10. See generate_dolby_vision.py.

#include "pch.h"

#include "codecs/codec_table.h"
#include "codecs/dolby_vision.h"
#include "codecs/video_decoder.h"
#include "common/guids.h"
#include "support/media.h"
#include "transforms/dolby_vision_converter.h"

#include <gtest/gtest.h>

extern "C"
{
#include <libavutil/dovi_meta.h>
}

#include <cmath>

namespace lctest
{
namespace
{

constexpr auto kFirstVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr int kPictures = 4; // the same one, stored in different ways

struct Difference
{
    int largest = 0;
    double average = 0;
};

// Compares the numbers of two pictures in P010 or NV12, in steps of their depth.
Difference Compare(const std::vector<uint8_t>& first, const std::vector<uint8_t>& second, const GUID& subtype)
{
    THROW_HR_IF(E_INVALIDARG, first.size() != second.size() || first.empty());
    const bool isP010 = subtype == MFVideoFormat_P010;
    const auto number = [&](const std::vector<uint8_t>& data, size_t i) {
        return isP010 ? (data[2 * i] | data[2 * i + 1] << 8) >> 6 : data[i];
    };
    const size_t count = isP010 ? first.size() / 2 : first.size();
    Difference difference;
    int64_t sum = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const int distance = std::abs(number(first, i) - number(second, i));
        difference.largest = std::max(difference.largest, distance);
        sum += distance;
    }
    difference.average = static_cast<double>(sum) / static_cast<double>(count);
    return difference;
}

const std::vector<uint8_t>& Hdr10Picture()
{
    static const std::vector<uint8_t> data =
        DecodeVideo(OpenReader(MediaPath("dolby-vision-hdr10.mp4")).get(), MFVideoFormat_P010).pictures.at(0).data;
    return data;
}

// The same with 8 bits.
std::vector<uint8_t> Hdr10PictureWith8Bits()
{
    const std::vector<uint8_t>& picture = Hdr10Picture();
    std::vector<uint8_t> result(picture.size() / 2);
    for (size_t i = 0; i < result.size(); ++i)
    {
        const int number = (picture[2 * i] | picture[2 * i + 1] << 8) >> 6;
        result[i] = static_cast<uint8_t>((number + 2) / 4);
    }
    return result;
}

wil::com_ptr<ID3D11Device> DeviceOf(IMFDXGIDeviceManager* manager)
{
    HANDLE handle = nullptr;
    THROW_IF_FAILED(manager->OpenDeviceHandle(&handle));
    const auto close = wil::scope_exit([&] { manager->CloseDeviceHandle(handle); });
    wil::com_ptr<ID3D11Device> device;
    THROW_IF_FAILED(manager->GetVideoService(handle, IID_PPV_ARGS(&device)));
    return device;
}

// The pictures of a film as they come from the decoder. Those from the GPU stay there.
std::vector<lc::FramePtr> Decode(const char* file, ID3D11Device* device)
{
    const CompressedStream stream = ReadCompressed(OpenReader(MediaPath(file)).get(), kFirstVideo);
    lc::VideoDecoder decoder(lc::ReadStreamFormat(stream.type.get()));
    decoder.SetDevice(device);
    std::vector<lc::FramePtr> frames;
    const auto collect = [&] {
        for (; const AVFrame* frame = decoder.Front(); decoder.Pop())
        {
            frames.emplace_back(av_frame_clone(frame));
        }
    };
    for (const auto& sample : stream.samples)
    {
        decoder.Decode(sample.get());
        collect();
    }
    decoder.Drain();
    collect();
    return frames;
}

// The visible part of a picture in the layout of P010, wherever it is.
std::vector<uint8_t> ToP010(const AVFrame& frame)
{
    const auto width = static_cast<size_t>(frame.width);
    const auto height = static_cast<size_t>(frame.height);
    const size_t chromaWidth = (width + 1) / 2;
    const size_t chromaHeight = (height + 1) / 2;
    std::vector<uint8_t> result;
    const auto append = [&](int number) {
        result.push_back(static_cast<uint8_t>(number << 6 & 0xff));
        result.push_back(static_cast<uint8_t>(number >> 2));
    };
    if (frame.format == AV_PIX_FMT_YUV420P10LE)
    {
        const auto number = [&](int plane, size_t x, size_t y) {
            const uint8_t* row = frame.data[plane] + frame.linesize[plane] * static_cast<ptrdiff_t>(y);
            return reinterpret_cast<const uint16_t*>(row)[x];
        };
        for (size_t i = 0; i < width * height; ++i)
        {
            append(number(0, i % width, i / width));
        }
        for (size_t i = 0; i < 2 * chromaWidth * chromaHeight; ++i)
        {
            append(number(1 + static_cast<int>(i % 2), i / 2 % chromaWidth, i / 2 / chromaWidth));
        }
        return result;
    }

    THROW_HR_IF(E_INVALIDARG, frame.format != AV_PIX_FMT_D3D11);
    auto* texture = reinterpret_cast<ID3D11Texture2D*>(frame.data[0]);
    wil::com_ptr<ID3D11Device> device;
    texture->GetDevice(&device);
    wil::com_ptr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    THROW_HR_IF(E_INVALIDARG, description.Format != DXGI_FORMAT_P010);
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    wil::com_ptr<ID3D11Texture2D> staging;
    THROW_IF_FAILED(device->CreateTexture2D(&description, nullptr, staging.put()));
    context->CopyResource(staging.get(), texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    THROW_IF_FAILED(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
    const auto unmap = wil::scope_exit([&] { context->Unmap(staging.get(), 0); });
    const auto appendRow = [&](size_t row, size_t bytes) {
        const auto* data = static_cast<const uint8_t*>(mapped.pData) + row * mapped.RowPitch;
        result.insert(result.end(), data, data + bytes);
    };
    for (size_t row = 0; row < height; ++row)
    {
        appendRow(row, 2 * width);
    }
    for (size_t row = 0; row < chromaHeight; ++row)
    {
        appendRow(description.Height + row, 4 * chromaWidth);
    }
    return result;
}

// --- Whole films ----------------------------------------------------------------------------------------------------

class DolbyVisionFilm : public ::testing::TestWithParam<std::tuple<const char*, bool>>
{
public:
    static std::string Name(const ::testing::TestParamInfo<ParamType>& info)
    {
        const auto& [file, usesGpu] = info.param;
        const std::string_view name = file;
        return std::string(name.ends_with(".mkv") ? "Av1" : "Hevc") + (usesGpu ? "OnGpu" : "OnCpu");
    }
};

TEST_P(DolbyVisionFilm, LooksLikeHdr10)
{
    const auto& [file, usesGpu] = GetParam();
    const auto manager = usesGpu ? CreateDeviceManager() : nullptr;
    if (usesGpu && !manager)
    {
        GTEST_SKIP() << "no GPU with video support";
    }
    if (usesGpu && !SupportsTextures(manager.get(), MFVideoFormat_P010))
    {
        GTEST_SKIP() << "the GPU does not know the format";
    }
    for (const GUID& subtype : {MFVideoFormat_P010, MFVideoFormat_NV12})
    {
        const Video video = DecodeVideo(OpenReader(MediaPath(file), {.deviceManager = manager.get()}).get(), subtype);
        const std::vector<uint8_t> expected = subtype == MFVideoFormat_P010 ? Hdr10Picture() : Hdr10PictureWith8Bits();
        ASSERT_EQ(video.pictures.size(), static_cast<size_t>(kPictures));
        for (int i = 0; i < kPictures; ++i)
        {
            EXPECT_EQ(video.pictures[i].fromGpu, usesGpu);
            const Difference difference = Compare(video.pictures[i].data, expected, subtype);
            EXPECT_LE(difference.largest, 2) << "picture " << i;
            // Some GPUs just leave out two bits instead of rounding to eight.
            EXPECT_LT(difference.average, usesGpu && subtype == MFVideoFormat_NV12 ? 0.6 : 0.3) << "picture " << i;
        }

        const auto value = [&](const GUID& key) { return MFGetAttributeUINT32(video.type.get(), key, 0); };
        EXPECT_EQ(value(MF_MT_VIDEO_PRIMARIES), static_cast<UINT32>(MFVideoPrimaries_BT2020));
        EXPECT_EQ(value(MF_MT_TRANSFER_FUNCTION), static_cast<UINT32>(MFVideoTransFunc_2084));
        EXPECT_EQ(value(MF_MT_YUV_MATRIX), static_cast<UINT32>(MFVideoTransferMatrix_BT2020_10));
        EXPECT_EQ(value(MF_MT_VIDEO_NOMINAL_RANGE), static_cast<UINT32>(MFNominalRange_16_235));
        EXPECT_EQ(value(MF_MT_MAX_MASTERING_LUMINANCE), 1000u);
        EXPECT_EQ(value(MF_MT_MIN_MASTERING_LUMINANCE), 1u);
        EXPECT_EQ(value(MF_MT_MAX_LUMINANCE_LEVEL), 800u);
        EXPECT_EQ(value(MF_MT_MAX_FRAME_AVERAGE_LUMINANCE_LEVEL), 200u);
    }
}

INSTANTIATE_TEST_SUITE_P(Media, DolbyVisionFilm,
                         ::testing::Combine(::testing::Values("dolby-vision-5.mp4", "dolby-vision-10.mkv"),
                                            ::testing::Bool()),
                         DolbyVisionFilm::Name);

// Other decoders would take it for ordinary HEVC or AV1, and show it in purple and green.
TEST(DolbyVision, IsKeptFromOtherDecoders)
{
    for (const auto& [file, codec] :
         {std::pair("dolby-vision-5.mp4", AV_CODEC_ID_HEVC), std::pair("dolby-vision-hdr10.mp4", AV_CODEC_ID_HEVC)})
    {
        const auto reader = OpenReader(MediaPath(file), {.ourSource = true});
        wil::com_ptr<IMFMediaType> type;
        ASSERT_HRESULT_SUCCEEDED(reader->GetNativeMediaType(kFirstVideo, 0, &type));
        GUID subtype{};
        ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        const bool isPrivate = subtype == lc::SubtypesOf(*lc::FindCodec(codec)).back().guid;
        EXPECT_EQ(isPrivate, std::string_view(file) == "dolby-vision-5.mp4") << file;
        const Video video = DecodeVideo(reader.get(), MFVideoFormat_P010);
        ASSERT_FALSE(video.pictures.empty());
        EXPECT_LE(Compare(video.pictures.back().data, Hdr10Picture(), MFVideoFormat_P010).largest, 2) << file;
    }
}

// Programs may prepare for the colours before they get a picture.
TEST(DolbyVision, IsAnnouncedAsHdr10FromTheBeginning)
{
    const CompressedStream stream = ReadCompressed(OpenReader(MediaPath("dolby-vision-5.mp4")).get(), kFirstVideo);
    // Older versions of Windows do not say it.
    ASSERT_HRESULT_SUCCEEDED(stream.type->SetString(MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE, lc::kDolbyVisionProfile5));
    TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_VideoDecoder), stream.type.get(),
                           MFVideoFormat_P010);
    wil::com_ptr<IMFMediaType> type;
    ASSERT_HRESULT_SUCCEEDED(runner.Transform()->GetOutputCurrentType(0, &type));
    EXPECT_EQ(MFGetAttributeUINT32(type.get(), MF_MT_TRANSFER_FUNCTION, 0), static_cast<UINT32>(MFVideoTransFunc_2084));
    for (const auto& sample : stream.samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    EXPECT_EQ(runner.samples.size(), static_cast<size_t>(kPictures));
    EXPECT_EQ(runner.formatChanges, 0);
}

// --- Single pictures ------------------------------------------------------------------------------------------------

TEST(DolbyVision, LooksTheSameOnGpuAndCpu)
{
    const auto manager = CreateDeviceManager();
    if (!manager || !SupportsTextures(manager.get(), MFVideoFormat_P010))
    {
        GTEST_SKIP() << "no GPU that knows the format";
    }
    const wil::com_ptr<ID3D11Device> device = DeviceOf(manager.get());
    const std::vector<lc::FramePtr> frames = Decode("dolby-vision-5.mp4", device.get());
    ASSERT_EQ(frames.size(), static_cast<size_t>(kPictures));
    if (frames[0]->format != AV_PIX_FMT_D3D11)
    {
        GTEST_SKIP() << "the GPU does not decode the film";
    }
    lc::DolbyVisionConverter onGpu;
    onGpu.SetDevice(device.get());
    lc::DolbyVisionConverter onCpu; // has to fetch the pictures

    for (const lc::FramePtr& frame : frames)
    {
        for (const AVChromaLocation location :
             {AVCHROMA_LOC_UNSPECIFIED, AVCHROMA_LOC_LEFT, AVCHROMA_LOC_CENTER, AVCHROMA_LOC_TOPLEFT, AVCHROMA_LOC_TOP})
        {
            // Only a part of the picture, with an odd size.
            const lc::FramePtr part(av_frame_clone(frame.get()));
            part->chroma_location = location;
            part->crop_left = 6;
            part->crop_top = 10;
            part->width = 201;
            part->height = 87;
            onGpu.Read(*part);
            onCpu.Read(*part);
            ASSERT_TRUE(onGpu.Instructions() && onCpu.Instructions());
            const AVFrame& first = onGpu.Convert(*part);
            const AVFrame& second = onCpu.Convert(*part);
            EXPECT_EQ(first.format, AV_PIX_FMT_D3D11);
            EXPECT_EQ(second.format, AV_PIX_FMT_YUV420P10LE);
            const Difference difference = Compare(ToP010(first), ToP010(second), MFVideoFormat_P010);
            EXPECT_LE(difference.largest, 2) << "chroma location " << location;
            EXPECT_LT(difference.average, 0.05) << "chroma location " << location;
        }
    }
}

// The renderer draws with the same device.
TEST(DolbyVision, LeavesTheStateOfTheDeviceAlone)
{
    const auto manager = CreateDeviceManager();
    if (!manager || !SupportsTextures(manager.get(), MFVideoFormat_P010))
    {
        GTEST_SKIP() << "no GPU that knows the format";
    }
    const wil::com_ptr<ID3D11Device> device = DeviceOf(manager.get());
    const std::vector<lc::FramePtr> frames = Decode("dolby-vision-5.mp4", device.get());
    ASSERT_FALSE(frames.empty());
    if (frames[0]->format != AV_PIX_FMT_D3D11)
    {
        GTEST_SKIP() << "the GPU does not decode the film";
    }

    wil::com_ptr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    const D3D11_VIEWPORT viewport{1, 2, 3, 4, 0, 1};
    context->RSSetViewports(1, &viewport);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);

    lc::DolbyVisionConverter converter;
    converter.SetDevice(device.get());
    converter.Read(*frames[0]);
    EXPECT_EQ(converter.Convert(*frames[0]).format, AV_PIX_FMT_D3D11);

    UINT count = 1;
    D3D11_VIEWPORT found{};
    context->RSGetViewports(&count, &found);
    EXPECT_EQ(count, 1u);
    EXPECT_EQ(memcmp(&found, &viewport, sizeof(viewport)), 0);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    context->IAGetPrimitiveTopology(&topology);
    EXPECT_EQ(topology, D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    wil::com_ptr<ID3D11PixelShader> shader;
    context->PSGetShader(&shader, nullptr, nullptr);
    EXPECT_FALSE(shader);
}

// --- Instructions ---------------------------------------------------------------------------------------------------

AVDOVIMetadata& MetadataOf(AVFrame& frame)
{
    return *reinterpret_cast<AVDOVIMetadata*>(av_frame_get_side_data(&frame, AV_FRAME_DATA_DOVI_METADATA)->data);
}

TEST(DolbyVision, GoesOnWithTheLastInstructions)
{
    const std::vector<lc::FramePtr> frames = Decode("dolby-vision-5.mp4", nullptr);
    ASSERT_FALSE(frames.empty());
    lc::DolbyVisionConverter converter;
    EXPECT_FALSE(converter.Instructions());
    converter.Read(*frames[0]);
    EXPECT_TRUE(converter.Instructions());
    const lc::FramePtr without(av_frame_clone(frames[0].get()));
    av_frame_remove_side_data(without.get(), AV_FRAME_DATA_DOVI_METADATA);
    converter.Read(*without);
    ASSERT_TRUE(converter.Instructions());
    EXPECT_LE(Compare(ToP010(converter.Convert(*without)), Hdr10Picture(), MFVideoFormat_P010).largest, 2);
    converter.Reset();
    EXPECT_FALSE(converter.Instructions());
}

TEST(DolbyVision, LeavesOrdinaryColorsAlone)
{
    const std::vector<lc::FramePtr> frames = Decode("dolby-vision-5.mp4", nullptr);
    ASSERT_FALSE(frames.empty());
    lc::DolbyVisionConverter converter;
    converter.Read(*frames[0]);
    ASSERT_TRUE(converter.Instructions());
    // Profile 8, with pictures that others can show as they are.
    av_dovi_get_header(&MetadataOf(*frames[0]))->vdr_rpu_profile = 1;
    converter.Read(*frames[0]);
    EXPECT_FALSE(converter.Instructions());
}

TEST(DolbyVision, RefusesDamagedInstructions)
{
    const std::vector<lc::FramePtr> frames = Decode("dolby-vision-5.mp4", nullptr);
    ASSERT_GT(frames.size(), 1u);
    AVFrame& frame = *frames[1];
    ASSERT_TRUE(lc::ReadDolbyVision(frame));
    AVDOVIReshapingCurve& curve = av_dovi_get_mapping(&MetadataOf(frame))->curves[1];
    const AVDOVIReshapingCurve original = curve;

    for (const int pivots : {0, 1, 10, 255})
    {
        curve.num_pivots = static_cast<uint8_t>(pivots);
        EXPECT_FALSE(lc::ReadDolbyVision(frame)) << pivots << " pivots";
    }
    curve = original;
    curve.pivots[1] = 1000;
    EXPECT_FALSE(lc::ReadDolbyVision(frame));
    curve = original;
    curve.mapping_idc[0] = static_cast<AVDOVIMappingMethod>(7);
    EXPECT_FALSE(lc::ReadDolbyVision(frame));

    // Numbers without any sense lead to a picture without any sense, but nothing worse.
    curve = original;
    std::ranges::fill(curve.poly_coef[0], INT64_MAX);
    std::ranges::fill(curve.poly_coef[1], INT64_MIN);
    lc::DolbyVisionConverter converter;
    converter.Read(frame);
    ASSERT_TRUE(converter.Instructions());
    EXPECT_EQ(ToP010(converter.Convert(frame)).size(), Hdr10Picture().size());
}

TEST(DolbyVision, KnowsTheCurveOfLight)
{
    EXPECT_NEAR(lc::LightOf(1) * 10'000, 10'000, 0.01);
    EXPECT_NEAR(lc::SignalOf(0.01), 0.508078, 1e-6); // 100 nits, as in ITU-R BT.2408
    for (const double signal : {0.0, 0.1, 0.5, 0.75, 1.0})
    {
        EXPECT_NEAR(lc::SignalOf(lc::LightOf(signal)), signal, 1e-6);
    }
}

} // namespace
} // namespace lctest
