// The decoders as Media Foundation transforms: the rules a pipeline relies on.

#include "pch.h"

#include "codecs/codec_table.h"
#include "common/guids.h"
#include "support/media.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

constexpr auto kFirstVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

wil::com_ptr<IMFTransform> CreateVideoDecoder()
{
    return CreateComponent<IMFTransform>(lc::CLSID_VideoDecoder);
}

const CompressedStream& HevcStream()
{
    static const CompressedStream stream = ReadCompressed(OpenReader(MediaPath("hevc-main.mp4")).get(), kFirstVideo);
    return stream;
}

HRESULT GetOutput(IMFTransform* transform, wil::com_ptr<IMFSample>* sample = nullptr)
{
    MFT_OUTPUT_DATA_BUFFER buffer{};
    DWORD status = 0;
    const HRESULT result = transform->ProcessOutput(0, 1, &buffer, &status);
    wil::com_ptr<IMFSample> received;
    received.attach(buffer.pSample);
    if (sample)
    {
        *sample = received;
    }
    return result;
}

void SelectFirstOutputType(IMFTransform* transform)
{
    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(transform->GetOutputAvailableType(0, 0, &type));
    THROW_IF_FAILED(transform->SetOutputType(0, type.get(), 0));
}

// --- Types ----------------------------------------------------------------------------------------------------------

TEST(VideoTransform, AsksForTypesFirst)
{
    const auto transform = CreateVideoDecoder();
    wil::com_ptr<IMFMediaType> type;
    EXPECT_EQ(transform->GetInputCurrentType(0, &type), MF_E_TRANSFORM_TYPE_NOT_SET);
    EXPECT_EQ(transform->GetOutputCurrentType(0, &type), MF_E_TRANSFORM_TYPE_NOT_SET);
    EXPECT_EQ(transform->GetOutputAvailableType(0, 0, &type), MF_E_TRANSFORM_TYPE_NOT_SET);
    EXPECT_EQ(transform->SetOutputType(0, MakeType(MFMediaType_Video, MFVideoFormat_NV12).get(), 0),
              MF_E_TRANSFORM_TYPE_NOT_SET);
    EXPECT_EQ(transform->ProcessInput(0, HevcStream().samples[0].get(), 0), MF_E_TRANSFORM_TYPE_NOT_SET);
    EXPECT_EQ(GetOutput(transform.get()), MF_E_TRANSFORM_TYPE_NOT_SET);
    EXPECT_EQ(transform->GetInputAvailableType(1, 0, &type), MF_E_INVALIDSTREAMNUMBER);
}

TEST(VideoTransform, RefusesOtherTypes)
{
    const auto transform = CreateVideoDecoder();
    EXPECT_EQ(transform->SetInputType(0, MakeType(MFMediaType_Video, MFVideoFormat_NV12).get(), 0),
              MF_E_INVALIDMEDIATYPE);
    EXPECT_EQ(transform->SetInputType(0, MakeType(MFMediaType_Audio, MFAudioFormat_AAC).get(), 0),
              MF_E_INVALIDMEDIATYPE);
    ASSERT_HRESULT_SUCCEEDED(transform->SetInputType(0, HevcStream().type.get(), 0));
    EXPECT_EQ(transform->SetOutputType(0, MakeType(MFMediaType_Video, MFVideoFormat_H264).get(), 0),
              MF_E_INVALIDMEDIATYPE);
}

TEST(VideoTransform, OnlyTestsWhenAsked)
{
    const auto transform = CreateVideoDecoder();
    ASSERT_HRESULT_SUCCEEDED(transform->SetInputType(0, HevcStream().type.get(), MFT_SET_TYPE_TEST_ONLY));
    wil::com_ptr<IMFMediaType> type;
    EXPECT_EQ(transform->GetInputCurrentType(0, &type), MF_E_TRANSFORM_TYPE_NOT_SET);
}

TEST(VideoTransform, DescribesThePictures)
{
    const auto transform = CreateVideoDecoder();
    ASSERT_HRESULT_SUCCEEDED(transform->SetInputType(0, HevcStream().type.get(), 0));
    wil::com_ptr<IMFMediaType> type;
    ASSERT_HRESULT_SUCCEEDED(transform->GetOutputAvailableType(0, 0, &type));
    GUID subtype{};
    ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    EXPECT_EQ(subtype, MFVideoFormat_NV12);
    UINT32 width = 0;
    UINT32 height = 0;
    ASSERT_HRESULT_SUCCEEDED(MFGetAttributeSize(type.get(), MF_MT_FRAME_SIZE, &width, &height));
    EXPECT_EQ(width, 320u);
    EXPECT_EQ(height, 180u); // the headers know it, although the container says 184
}

// --- The flow of samples -------------------------------------------------------------------------------------------

TEST(VideoTransform, TakesInputOrGivesOutputButNeverRefusesBoth)
{
    const auto transform = CreateVideoDecoder();
    ASSERT_HRESULT_SUCCEEDED(transform->SetInputType(0, HevcStream().type.get(), 0));
    SelectFirstOutputType(transform.get());
    size_t pictures = 0;
    for (const auto& sample : HevcStream().samples)
    {
        DWORD inputStatus = 0;
        DWORD outputStatus = 0;
        ASSERT_HRESULT_SUCCEEDED(transform->GetInputStatus(0, &inputStatus));
        ASSERT_HRESULT_SUCCEEDED(transform->GetOutputStatus(&outputStatus));
        ASSERT_EQ(inputStatus, static_cast<DWORD>(MFT_INPUT_STATUS_ACCEPT_DATA));
        ASSERT_EQ(outputStatus, 0u);
        ASSERT_HRESULT_SUCCEEDED(transform->ProcessInput(0, sample.get(), 0));

        ASSERT_HRESULT_SUCCEEDED(transform->GetOutputStatus(&outputStatus));
        if (outputStatus & MFT_OUTPUT_STATUS_SAMPLE_READY)
        {
            EXPECT_EQ(transform->ProcessInput(0, sample.get(), 0), MF_E_NOTACCEPTING);
        }
        HRESULT result = S_OK;
        while (SUCCEEDED(result = GetOutput(transform.get())))
        {
            ++pictures;
        }
        ASSERT_EQ(result, MF_E_TRANSFORM_NEED_MORE_INPUT);
    }
    ASSERT_HRESULT_SUCCEEDED(transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
    while (SUCCEEDED(GetOutput(transform.get())))
    {
        ++pictures;
    }
    EXPECT_EQ(pictures, 30u);
}

TEST(VideoTransform, GoesOnAfterDrain)
{
    TransformRunner runner(CreateVideoDecoder(), HevcStream().type.get(), MFVideoFormat_NV12);
    for (size_t round = 1; round <= 3; ++round)
    {
        for (const auto& sample : HevcStream().samples)
        {
            runner.Send(sample.get());
        }
        runner.Drain();
        ASSERT_EQ(runner.samples.size(), 30 * round);
    }
    for (size_t i = 0; i < 30; ++i)
    {
        ASSERT_EQ(Contents(runner.samples[i].get()), Contents(runner.samples[i + 60].get())) << "picture " << i;
    }
}

TEST(VideoTransform, ForgetsEverythingOnFlush)
{
    TransformRunner runner(CreateVideoDecoder(), HevcStream().type.get(), MFVideoFormat_NV12);
    for (size_t i = 0; i < 20; ++i)
    {
        runner.Send(HevcStream().samples[i].get());
    }
    runner.Flush();
    runner.samples.clear();
    for (const auto& sample : HevcStream().samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    ASSERT_EQ(runner.samples.size(), 30u);
    LONGLONG expected = 0;
    LONGLONG actual = -1;
    ASSERT_HRESULT_SUCCEEDED(HevcStream().samples[0]->GetSampleTime(&expected));
    ASSERT_HRESULT_SUCCEEDED(runner.samples[0]->GetSampleTime(&actual));
    EXPECT_EQ(actual, expected);
}

TEST(VideoTransform, AnnouncesNewPictureSizes)
{
    // Two videos of different sizes, one directly after the other, as in a broadcast.
    const std::vector<uint8_t> first = ReadFile(MediaPath("hevc-main.hevc"));
    const std::vector<uint8_t> second = ReadFile(MediaPath("hevc-small.hevc"));
    const auto type = MakeType(MFMediaType_Video, MFVideoFormat_HEVC_ES);
    TransformRunner runner(CreateVideoDecoder(), type.get(), MFVideoFormat_NV12);
    for (const std::vector<uint8_t>& data : {first, second})
    {
        // The pieces have nothing to do with the frames in them.
        for (size_t position = 0; position < data.size(); position += 1000)
        {
            const size_t size = std::min<size_t>(1000, data.size() - position);
            wil::com_ptr<IMFMediaBuffer> buffer;
            ASSERT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(static_cast<DWORD>(size), &buffer));
            BYTE* target = nullptr;
            ASSERT_HRESULT_SUCCEEDED(buffer->Lock(&target, nullptr, nullptr));
            memcpy(target, data.data() + position, size);
            ASSERT_HRESULT_SUCCEEDED(buffer->Unlock());
            ASSERT_HRESULT_SUCCEEDED(buffer->SetCurrentLength(static_cast<DWORD>(size)));
            wil::com_ptr<IMFSample> sample;
            ASSERT_HRESULT_SUCCEEDED(MFCreateSample(&sample));
            ASSERT_HRESULT_SUCCEEDED(sample->AddBuffer(buffer.get()));
            runner.Send(sample.get());
        }
    }
    runner.Drain();
    ASSERT_EQ(runner.samples.size(), 40u);
    EXPECT_EQ(runner.formatChanges, 2); // nobody told the first size either
    EXPECT_EQ(Contents(runner.samples.front().get()).size(), 320u * 180 * 3 / 2);
    EXPECT_EQ(Contents(runner.samples.back().get()).size(), 192u * 108 * 3 / 2);
}

TEST(VideoTransform, SkipsDamagedFrames)
{
    TransformRunner runner(CreateVideoDecoder(), HevcStream().type.get(), MFVideoFormat_NV12);
    for (size_t i = 0; i < HevcStream().samples.size(); ++i)
    {
        if (i % 5 != 3)
        {
            runner.Send(HevcStream().samples[i].get());
            continue;
        }
        std::vector<uint8_t> data = Contents(HevcStream().samples[i].get());
        std::fill(data.begin() + static_cast<ptrdiff_t>(data.size() / 3), data.end(), uint8_t{0x55});
        wil::com_ptr<IMFMediaBuffer> buffer;
        ASSERT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(static_cast<DWORD>(data.size()), &buffer));
        BYTE* target = nullptr;
        ASSERT_HRESULT_SUCCEEDED(buffer->Lock(&target, nullptr, nullptr));
        memcpy(target, data.data(), data.size());
        ASSERT_HRESULT_SUCCEEDED(buffer->Unlock());
        ASSERT_HRESULT_SUCCEEDED(buffer->SetCurrentLength(static_cast<DWORD>(data.size())));
        wil::com_ptr<IMFSample> sample;
        ASSERT_HRESULT_SUCCEEDED(MFCreateSample(&sample));
        ASSERT_HRESULT_SUCCEEDED(sample->AddBuffer(buffer.get()));
        runner.Send(sample.get());
    }
    runner.Drain();
    EXPECT_GE(runner.samples.size(), 20u);
}

// --- Settings ------------------------------------------------------------------------------------------------------

TEST(VideoTransform, HasNoDelayWhenAsked)
{
    // Without reordering, every frame can come out as soon as it is in.
    const CompressedStream stream =
        ReadCompressed(OpenReader(MediaPath("sorenson.flv"), {.ourSource = true}).get(), kFirstVideo);
    const auto transform = CreateVideoDecoder();
    const auto settings = transform.query<ICodecAPI>();
    ASSERT_EQ(settings->IsSupported(&CODECAPI_AVLowLatencyMode), S_OK);
    VARIANT on{};
    on.vt = VT_BOOL;
    on.boolVal = VARIANT_TRUE;
    ASSERT_HRESULT_SUCCEEDED(settings->SetValue(&CODECAPI_AVLowLatencyMode, &on));
    VARIANT value{};
    ASSERT_HRESULT_SUCCEEDED(settings->GetValue(&CODECAPI_AVLowLatencyMode, &value));
    EXPECT_EQ(value.ulVal, 1u);

    TransformRunner runner(transform, stream.type.get(), MFVideoFormat_NV12);
    for (size_t i = 0; i < stream.samples.size(); ++i)
    {
        runner.Send(stream.samples[i].get());
        ASSERT_EQ(runner.samples.size(), i + 1);
    }
}

TEST(VideoTransform, DecodesOnlyKeyFramesForThumbnails)
{
    const auto transform = CreateVideoDecoder();
    VARIANT on{};
    on.vt = VT_UI4;
    on.ulVal = 1;
    ASSERT_HRESULT_SUCCEEDED(transform.query<ICodecAPI>()->SetValue(&CODECAPI_AVDecVideoThumbnailGenerationMode, &on));
    TransformRunner runner(transform, HevcStream().type.get(), MFVideoFormat_NV12);
    for (const auto& sample : HevcStream().samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    EXPECT_EQ(runner.samples.size(), 2u);
}

TEST(VideoTransform, WorksWithAndWithoutDevice)
{
    const auto manager = CreateDeviceManager();
    if (!manager)
    {
        GTEST_SKIP() << "no GPU with video support";
    }
    const auto transform = CreateVideoDecoder();
    EXPECT_EQ(MFGetAttributeUINT32(
                  [&] {
                      wil::com_ptr<IMFAttributes> attributes;
                      THROW_IF_FAILED(transform->GetAttributes(&attributes));
                      return attributes;
                  }()
                      .get(),
                  MF_SA_D3D11_AWARE, 0),
              1u);
    ASSERT_HRESULT_SUCCEEDED(transform->ProcessMessage(
        MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(static_cast<IUnknown*>(manager.get()))));
    TransformRunner runner(transform, HevcStream().type.get(), MFVideoFormat_NV12);
    for (size_t i = 0; i < 15; ++i)
    {
        runner.Send(HevcStream().samples[i].get());
    }
    ASSERT_FALSE(runner.samples.empty());
    wil::com_ptr<IMFMediaBuffer> buffer;
    ASSERT_HRESULT_SUCCEEDED(runner.samples.front()->GetBufferByIndex(0, &buffer));
    EXPECT_TRUE(buffer.try_query<IMFDXGIBuffer>()) << "the picture is not on the GPU";

    // The renderer may take the device away, for example when the driver restarts.
    ASSERT_HRESULT_SUCCEEDED(transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0));
    runner.samples.clear();
    for (const auto& sample : HevcStream().samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    ASSERT_EQ(runner.samples.size(), 30u);
    buffer.reset();
    ASSERT_HRESULT_SUCCEEDED(runner.samples.front()->GetBufferByIndex(0, &buffer));
    EXPECT_FALSE(buffer.try_query<IMFDXGIBuffer>());
}

TEST(VideoTransform, RefusesDevicesThatCannotHoldVideo)
{
    const auto manager = CreateDeviceManager(D3D_FEATURE_LEVEL_9_1);
    if (!manager || SupportsTextures(manager.get(), MFVideoFormat_NV12))
    {
        GTEST_SKIP() << "this computer has no such device";
    }
    const auto transform = CreateVideoDecoder();
    EXPECT_EQ(transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                        reinterpret_cast<ULONG_PTR>(static_cast<IUnknown*>(manager.get()))),
              MF_E_UNSUPPORTED_D3D_TYPE);
    // It is still good for pictures in system memory.
    TransformRunner runner(transform, HevcStream().type.get(), MFVideoFormat_NV12);
    for (const auto& sample : HevcStream().samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    EXPECT_EQ(runner.samples.size(), 30u);
}

TEST(VideoTransform, OffersWhatTheDeviceCanHold)
{
    const auto manager = CreateDeviceManager(D3D_FEATURE_LEVEL_9_3);
    if (!manager || !SupportsTextures(manager.get(), MFVideoFormat_NV12) ||
        SupportsTextures(manager.get(), MFVideoFormat_P010))
    {
        GTEST_SKIP() << "this computer has no such device";
    }
    const auto stream = ReadCompressed(OpenReader(MediaPath("hevc-main10-hdr.mp4")).get(), kFirstVideo);
    const auto transform = CreateVideoDecoder();
    ASSERT_HRESULT_SUCCEEDED(transform->ProcessMessage(
        MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(static_cast<IUnknown*>(manager.get()))));
    // The video has 10 bits, but there is no texture for that.
    TransformRunner runner(transform, stream.type.get());
    wil::com_ptr<IMFMediaType> type;
    ASSERT_HRESULT_SUCCEEDED(transform->GetOutputCurrentType(0, &type));
    GUID subtype{};
    ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    EXPECT_EQ(subtype, MFVideoFormat_NV12);
    for (const auto& sample : stream.samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    ASSERT_EQ(runner.samples.size(), 30u);
    wil::com_ptr<IMFMediaBuffer> buffer;
    ASSERT_HRESULT_SUCCEEDED(runner.samples.front()->GetBufferByIndex(0, &buffer));
    EXPECT_TRUE(buffer.try_query<IMFDXGIBuffer>()) << "the picture is not on the GPU";
}

// --- Formats of the pictures ---------------------------------------------------------------------------------------

struct FormatCase
{
    const char* file;
    GUID preferred; // the format offered first
    size_t pictures;
};

const FormatCase kFormats[] = {
    {"hevc-main10-hdr.mp4", MFVideoFormat_P010, 30},
    {"hevc-422-10.mp4", MFVideoFormat_P010, 30},
    {"prores-422hq.mov", MFVideoFormat_P010, 6},
    {"prores-4444.mov", MFVideoFormat_P010, 4},
    {"dnxhr-hq.mov", MFVideoFormat_NV12, 6},
    {"huffyuv.avi", MFVideoFormat_NV12, 4},
    {"utvideo-rgb.avi", MFVideoFormat_RGB32, 4},
    {"cinepak.avi", MFVideoFormat_RGB32, 6},
    {"xvid.avi", MFVideoFormat_NV12, 30},
    {"h264.flv", MFVideoFormat_NV12, 30},
};

class PictureFormat : public ::testing::TestWithParam<FormatCase>
{
};

// Every format a decoder offers has to show the same picture.
TEST_P(PictureFormat, AllShowTheSame)
{
    const FormatCase& test = GetParam();
    const CompressedStream stream =
        ReadCompressed(OpenReader(MediaPath(test.file), {.ourSource = true}).get(), kFirstVideo);
    const auto decode = [&](const GUID& subtype) {
        TransformRunner runner(CreateVideoDecoder(), stream.type.get(), subtype);
        for (const auto& sample : stream.samples)
        {
            runner.Send(sample.get());
        }
        runner.Drain();
        return runner;
    };

    // Some codecs only tell with the first picture what is in them, so the formats are looked up afterwards.
    TransformRunner preferred = decode(GUID_NULL);
    ASSERT_EQ(preferred.samples.size(), test.pictures);
    std::vector<GUID> subtypes;
    wil::com_ptr<IMFMediaType> type;
    for (DWORD index = 0; preferred.Transform()->GetOutputAvailableType(0, index, type.put()) == S_OK; ++index)
    {
        ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtypes.emplace_back()));
    }
    ASSERT_FALSE(subtypes.empty());
    EXPECT_EQ(subtypes[0], test.preferred);

    std::vector<uint8_t> reference;
    for (const GUID& subtype : subtypes)
    {
        const TransformRunner runner = decode(subtype);
        ASSERT_EQ(runner.samples.size(), test.pictures);
        ASSERT_HRESULT_SUCCEEDED(runner.Transform()->GetOutputCurrentType(0, type.put()));
        const std::vector<uint8_t> picture = ToNv12(type.get(), Contents(runner.samples.front().get()));
        if (reference.empty())
        {
            reference = picture;
        }
        const std::string name = subtype == MFVideoFormat_RGB32 ? "RGB32"
                                 : subtype == MFVideoFormat_ARGB32
                                     ? "ARGB32"
                                     : std::string(reinterpret_cast<const char*>(&subtype), 4);
        EXPECT_GE(Psnr(picture, reference), 38.0) << name;
    }
}

INSTANTIATE_TEST_SUITE_P(Media, PictureFormat, ::testing::ValuesIn(kFormats), [](const auto& info) {
    std::string name = info.param.file;
    std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
    return name;
});

} // namespace
} // namespace lctest
