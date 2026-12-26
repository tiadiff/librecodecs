// The decoders as Media Foundation transforms: the rules a pipeline relies on.

#include "pch.h"

#include "codecs/codec_table.h"
#include "codecs/color.h"
#include "codecs/video_decoder.h"
#include "common/guids.h"
#include "support/media.h"
#include "transforms/frame_writer.h"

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

// QuickTime files may want less to be seen than there is in the pictures. The decoder still has to know all of it.
TEST(VideoTransform, ShowsWhatTheContainerWantsToBeSeen)
{
    constexpr UINT32 kWidth = 96;
    constexpr UINT32 kHeight = 32;
    constexpr UINT32 kRowSize = 256; // six pixels are 16 bytes, and rows end at a multiple of 128
    const auto lumaAt = [](UINT32 x, UINT32 y) { return 16 + 10 * (x / 6) + y; };
    std::vector<uint32_t> words;
    for (UINT32 y = 0; y < kHeight; ++y)
    {
        for (UINT32 x = 0; x < kWidth; x += 6)
        {
            constexpr uint32_t kGray = 512;
            const uint32_t luma = lumaAt(x, y) * 4;
            words.insert(words.end(), {kGray | luma << 10 | kGray << 20, luma | kGray << 10 | luma << 20,
                                       kGray | luma << 10 | kGray << 20, luma | kGray << 10 | luma << 20});
        }
    }
    ASSERT_EQ(words.size() * sizeof(uint32_t), kRowSize * kHeight);

    GUID v210 = MFVideoFormat_Base;
    v210.Data1 = MAKEFOURCC('v', '2', '1', '0');
    const auto type = MakeType(MFMediaType_Video, v210);
    ASSERT_HRESULT_SUCCEEDED(MFSetAttributeSize(type.get(), MF_MT_FRAME_SIZE, kWidth, kHeight));
    const MFVideoArea area{.OffsetX = {.value = 12}, .OffsetY = {.value = 9}, .Area = {64, 20}};
    ASSERT_HRESULT_SUCCEEDED(
        type->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<const UINT8*>(&area), sizeof(area)));

    TransformRunner runner(CreateVideoDecoder(), type.get(), MFVideoFormat_NV12);
    runner.Send(MakeSample({reinterpret_cast<const uint8_t*>(words.data()), kRowSize * kHeight}).get());
    runner.Drain();
    ASSERT_EQ(runner.samples.size(), 1u);
    EXPECT_EQ(runner.formatChanges, 0);
    const std::vector<uint8_t> picture = Contents(runner.samples[0].get());
    ASSERT_EQ(picture.size(), 64u * 20 * 3 / 2);
    for (const auto& [x, y] : {std::pair(0u, 0u), std::pair(63u, 0u), std::pair(0u, 19u), std::pair(63u, 19u)})
    {
        // It begins a row higher, so that the fields of interlaced pictures stay in their places.
        EXPECT_NEAR(picture[y * 64 + x], lumaAt(x + 12, y + 8), 1) << x << ", " << y;
    }
}

// --- The flow of samples -------------------------------------------------------------------------------------------

// The decoders of Windows do that, even when the type was right from the beginning, and some programs wait for it.
TEST(VideoTransform, AnnouncesTheFirstPicture)
{
    const auto transform = CreateVideoDecoder();
    ASSERT_HRESULT_SUCCEEDED(transform->SetInputType(0, HevcStream().type.get(), 0));
    SelectFirstOutputType(transform.get());
    wil::com_ptr<IMFMediaType> before;
    ASSERT_HRESULT_SUCCEEDED(transform->GetOutputCurrentType(0, &before));

    HRESULT result = MF_E_TRANSFORM_NEED_MORE_INPUT;
    for (size_t i = 0; result == MF_E_TRANSFORM_NEED_MORE_INPUT; ++i)
    {
        ASSERT_LT(i, HevcStream().samples.size());
        ASSERT_HRESULT_SUCCEEDED(transform->ProcessInput(0, HevcStream().samples[i].get(), 0));
        result = GetOutput(transform.get());
    }
    EXPECT_EQ(result, MF_E_TRANSFORM_STREAM_CHANGE);
    wil::com_ptr<IMFMediaType> after;
    EXPECT_EQ(transform->GetOutputCurrentType(0, &after), MF_E_TRANSFORM_TYPE_NOT_SET);
    ASSERT_HRESULT_SUCCEEDED(transform->GetOutputAvailableType(0, 0, &after));
    BOOL same = TRUE;
    ASSERT_HRESULT_SUCCEEDED(before->Compare(after.get(), MF_ATTRIBUTES_MATCH_ALL_ITEMS, &same));
    EXPECT_FALSE(same) << "the pipeline would not tell the program about it";
    EXPECT_TRUE(IsStillRight(before.get(), after.get()));
    ASSERT_HRESULT_SUCCEEDED(transform->SetOutputType(0, after.get(), 0));
    EXPECT_HRESULT_SUCCEEDED(GetOutput(transform.get()));
}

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
        while ((result = GetOutput(transform.get())) != MF_E_TRANSFORM_NEED_MORE_INPUT)
        {
            if (result == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                SelectFirstOutputType(transform.get());
                continue;
            }
            ASSERT_HRESULT_SUCCEEDED(result);
            ++pictures;
        }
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

// The player of Windows gives a decoder new types in the middle of a stream without asking for an output type again.
TEST(VideoTransform, TakesNewInputTypesOnTheWay)
{
    const auto smallType = MakeType(MFMediaType_Video, MFVideoFormat_HEVC_ES);
    ASSERT_HRESULT_SUCCEEDED(MFSetAttributeSize(smallType.get(), MF_MT_FRAME_SIZE, 192, 108));
    const auto smallStream = MakeSample(ReadFile(MediaPath("hevc-small.hevc")));
    const auto subtypeOf = [](IMFTransform* transform) {
        wil::com_ptr<IMFMediaType> type;
        GUID subtype{};
        return SUCCEEDED(transform->GetOutputCurrentType(0, &type)) ? (type->GetGUID(MF_MT_SUBTYPE, &subtype), subtype)
                                                                    : GUID_NULL;
    };
    TransformRunner runner(CreateVideoDecoder(), HevcStream().type.get(), MFVideoFormat_YV12);
    const auto sendStream = [&] {
        for (const auto& sample : HevcStream().samples)
        {
            runner.Send(sample.get());
        }
        runner.Drain();
    };
    sendStream();
    ASSERT_EQ(runner.samples.size(), 30u);

    // The pictures stay as they were, so nobody has to do anything.
    ASSERT_HRESULT_SUCCEEDED(runner.Transform()->SetInputType(0, HevcStream().type.get(), 0));
    EXPECT_EQ(subtypeOf(runner.Transform()), MFVideoFormat_YV12);
    sendStream();
    ASSERT_EQ(runner.samples.size(), 60u);
    EXPECT_EQ(runner.formatChanges, 0);
    EXPECT_EQ(runner.announcements, 1);
    EXPECT_EQ(Contents(runner.samples[59].get()), Contents(runner.samples[29].get()));

    // Now they get smaller.
    ASSERT_HRESULT_SUCCEEDED(runner.Transform()->SetInputType(0, smallType.get(), 0));
    EXPECT_EQ(subtypeOf(runner.Transform()), GUID_NULL);
    runner.Send(smallStream.get());
    runner.Drain();
    ASSERT_EQ(runner.samples.size(), 70u);
    EXPECT_GE(runner.formatChanges, 1);
    EXPECT_EQ(Contents(runner.samples.back().get()).size(), 192u * 108 * 3 / 2);
}

TEST(VideoTransform, GoesOnWithNewColors)
{
    // The pictures of this file are built upon each other, and the type tells the 256 colours.
    const CompressedStream stream = ReadCompressed(OpenReader(MediaPath("msrle.avi")).get(), kFirstVideo);
    UINT32 size = 0;
    ASSERT_HRESULT_SUCCEEDED(stream.type->GetBlobSize(MF_MT_USER_DATA, &size));
    std::vector<uint8_t> palette(size);
    ASSERT_HRESULT_SUCCEEDED(stream.type->GetBlob(MF_MT_USER_DATA, palette.data(), size, nullptr));
    std::ranges::transform(palette, palette.begin(), [](uint8_t value) { return static_cast<uint8_t>(~value); });
    const auto inverted = MakeType(MFMediaType_Video, MFVideoFormat_RGB32);
    ASSERT_HRESULT_SUCCEEDED(stream.type->CopyAllItems(inverted.get()));
    ASSERT_HRESULT_SUCCEEDED(inverted->SetBlob(MF_MT_USER_DATA, palette.data(), size));

    TransformRunner original(CreateVideoDecoder(), stream.type.get(), MFVideoFormat_RGB32);
    TransformRunner changed(CreateVideoDecoder(), stream.type.get(), MFVideoFormat_RGB32);
    for (size_t i = 0; i < stream.samples.size(); ++i)
    {
        if (i == 2)
        {
            ASSERT_HRESULT_SUCCEEDED(changed.Transform()->SetInputType(0, inverted.get(), 0));
        }
        original.Send(stream.samples[i].get());
        changed.Send(stream.samples[i].get());
    }
    original.Drain();
    changed.Drain();
    ASSERT_EQ(original.samples.size(), stream.samples.size());
    ASSERT_EQ(changed.samples.size(), stream.samples.size());
    EXPECT_EQ(changed.formatChanges, 0);
    for (size_t i = 0; i < stream.samples.size(); ++i)
    {
        const std::vector<uint8_t> expected = Contents(original.samples[i].get());
        const std::vector<uint8_t> actual = Contents(changed.samples[i].get());
        ASSERT_EQ(actual.size(), expected.size());
        size_t wrong = 0;
        for (size_t position = 0; position < expected.size(); ++position)
        {
            const bool isColor = position % 4 != 3;
            const int value = i >= 2 ? 255 - expected[position] : expected[position];
            wrong += isColor && actual[position] != value;
        }
        EXPECT_EQ(wrong, 0u) << "picture " << i;
    }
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

// A film as web browsers pass it on: the headers are in front of the first picture, and the type only knows the size.
CompressedStream AsFromBrowsers(const std::string& name)
{
    CompressedStream stream = ReadCompressed(OpenReader(MediaPath(name)).get(), kFirstVideo);
    UINT32 headerSize = 0;
    THROW_IF_FAILED(stream.type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &headerSize));
    std::vector<uint8_t> data(headerSize);
    THROW_IF_FAILED(stream.type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, data.data(), headerSize, nullptr));
    std::ranges::copy(Contents(stream.samples.front().get()), std::back_inserter(data));
    LONGLONG time = 0;
    THROW_IF_FAILED(stream.samples.front()->GetSampleTime(&time));
    stream.samples.front() = MakeSample(data);
    THROW_IF_FAILED(stream.samples.front()->SetSampleTime(time));

    const auto type = MakeType(MFMediaType_Video, MFVideoFormat_HEVC);
    THROW_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    for (const GUID& key : {MF_MT_FRAME_SIZE, MF_MT_FRAME_RATE})
    {
        UINT64 value = 0;
        THROW_IF_FAILED(stream.type->GetUINT64(key, &value));
        THROW_IF_FAILED(type->SetUINT64(key, value));
    }
    stream.type = type;
    return stream;
}

// Firefox has no decoder for HEVC, and uses the first one that Windows knows, if it can work on the graphics card.
TEST(VideoTransform, DoesWhatFirefoxExpects)
{
    const auto manager = CreateDeviceManager();
    for (const auto& [name, deepest] :
         {std::pair("hevc-main.mp4", MFVideoFormat_NV12), std::pair("hevc-main10-hdr.mp4", MFVideoFormat_P010)})
    {
        SCOPED_TRACE(name);
        const CompressedStream stream = AsFromBrowsers(name);
        const auto transform = CreateVideoDecoder();
        wil::com_ptr<IMFAttributes> attributes;
        ASSERT_HRESULT_SUCCEEDED(transform->GetAttributes(&attributes));
        EXPECT_EQ(MFGetAttributeUINT32(attributes.get(), MF_SA_D3D_AWARE, 0), 1u) << "it only looks at the old one";
        ASSERT_HRESULT_SUCCEEDED(attributes->SetUINT32(CODECAPI_AVLowLatencyMode, TRUE));
        if (manager)
        {
            ASSERT_HRESULT_SUCCEEDED(transform->ProcessMessage(
                MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(static_cast<IUnknown*>(manager.get()))));
        }
        // It shows the textures of the decoder without copying them.
        wil::com_ptr<IMFAttributes> wishes;
        ASSERT_HRESULT_SUCCEEDED(transform->GetOutputStreamAttributes(0, &wishes));
        ASSERT_HRESULT_SUCCEEDED(wishes->SetUINT32(MF_SA_D3D11_SHARED_WITHOUT_MUTEX, TRUE));
        ASSERT_HRESULT_SUCCEEDED(
            wishes->SetUINT32(MF_SA_D3D11_BINDFLAGS, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DECODER));

        // When it is offered P010 now, it asks the graphics card whether that goes together with 8 bits.
        ASSERT_HRESULT_SUCCEEDED(transform->SetInputType(0, stream.type.get(), 0));
        wil::com_ptr<IMFMediaType> type;
        for (DWORD i = 0; SUCCEEDED(transform->GetOutputAvailableType(0, i, type.put())); ++i)
        {
            GUID subtype{};
            ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
            EXPECT_NE(subtype, MFVideoFormat_P010);
        }

        TransformRunner runner(transform, stream.type.get());
        for (const auto& sample : stream.samples)
        {
            runner.Send(sample.get());
        }
        runner.Drain();
        EXPECT_EQ(runner.samples.size(), 30u);
        ASSERT_HRESULT_SUCCEEDED(transform->GetOutputCurrentType(0, type.put()));
        GUID subtype{};
        ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        EXPECT_EQ(subtype, deepest);
        if (manager)
        {
            wil::com_ptr<IMFMediaBuffer> buffer;
            ASSERT_HRESULT_SUCCEEDED(runner.samples.back()->GetBufferByIndex(0, &buffer));
            wil::com_ptr<ID3D11Texture2D> texture;
            ASSERT_HRESULT_SUCCEEDED(buffer.query<IMFDXGIBuffer>()->GetResource(IID_PPV_ARGS(&texture)));
            D3D11_TEXTURE2D_DESC description{};
            texture->GetDesc(&description);
            EXPECT_NE(description.BindFlags & D3D11_BIND_SHADER_RESOURCE, 0u);
            EXPECT_NE(description.MiscFlags & D3D11_RESOURCE_MISC_SHARED, 0u);
            EXPECT_EQ(description.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, 0u);
        }
    }
}

// The source of Windows for broadcasts knows the profile of a film in HEVC, but not its headers.
TEST(VideoTransform, LearnsTheDepthFromTheProfile)
{
    const CompressedStream stream = AsFromBrowsers("hevc-main10-hdr.mp4");
    ASSERT_HRESULT_SUCCEEDED(stream.type->SetUINT32(MF_MT_VIDEO_PROFILE, eAVEncH265VProfile_Main_420_10));
    const auto transform = CreateVideoDecoder();
    ASSERT_HRESULT_SUCCEEDED(transform->SetInputType(0, stream.type.get(), 0));
    wil::com_ptr<IMFMediaType> type;
    ASSERT_HRESULT_SUCCEEDED(transform->GetOutputAvailableType(0, 0, &type));
    GUID subtype{};
    ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    EXPECT_EQ(subtype, MFVideoFormat_P010);
}

// Programs from before Windows 8 have a device for Direct3D 9. They have to go on with pictures in system memory.
TEST(VideoTransform, RefusesDevicesOfDirect3D9)
{
    wil::com_ptr<IMFAttributes> something; // for us, any object is the same as such a device
    ASSERT_HRESULT_SUCCEEDED(MFCreateAttributes(&something, 0));
    const auto transform = CreateVideoDecoder();
    EXPECT_EQ(transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                        reinterpret_cast<ULONG_PTR>(static_cast<IUnknown*>(something.get()))),
              MF_E_UNSUPPORTED_D3D_TYPE);
    TransformRunner runner(transform, HevcStream().type.get(), MFVideoFormat_NV12);
    for (const auto& sample : HevcStream().samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    EXPECT_EQ(runner.samples.size(), 30u);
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

// AV1 only tells with the first picture how many bits it has. To choose another format at that point costs time, and
// some programs lose a picture. Our own source knows more than the stream says.
TEST(VideoTransform, KnowsTheDepthInAdvance)
{
    const auto stream = ReadCompressed(OpenReader(MediaPath("av1-main10.mp4"), {.ourSource = true}).get(), kFirstVideo);
    TransformRunner runner(CreateVideoDecoder(), stream.type.get(), MFVideoFormat_P010);
    for (const auto& sample : stream.samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    EXPECT_EQ(runner.samples.size(), 30u);
    EXPECT_EQ(runner.formatChanges, 0);
}

// The brightness of the pictures as the decoder delivers them, one after the other.
std::vector<std::vector<uint16_t>> ReadBrightness(const CompressedStream& stream)
{
    std::vector<std::vector<uint16_t>> pictures;
    lc::VideoDecoder decoder(lc::ReadStreamFormat(stream.type.get()));
    const auto collect = [&] {
        for (; const AVFrame* frame = decoder.Front(); decoder.Pop())
        {
            const bool isLong = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format))->comp[0].depth > 8;
            std::vector<uint16_t>& picture = pictures.emplace_back();
            for (int y = 0; y < frame->height; ++y)
            {
                const uint8_t* row = frame->data[0] + ptrdiff_t{frame->linesize[0]} * y;
                for (int x = 0; x < frame->width; ++x)
                {
                    picture.push_back(isLong ? reinterpret_cast<const uint16_t*>(row)[x] : row[x]);
                }
            }
        }
    };
    for (const auto& sample : stream.samples)
    {
        decoder.Decode(sample.get());
        collect();
    }
    decoder.Drain();
    collect();
    return pictures;
}

// swscale would take it for full range, and make black grey.
TEST(VideoTransform, KeepsTheBrightnessOfFilmsWithoutColor)
{
    const auto path = MediaPath("hevc-grey.mp4");
    const auto expected = ReadBrightness(ReadCompressed(OpenReader(path).get(), kFirstVideo));
    const Video video = DecodeVideo(OpenReader(path).get(), MFVideoFormat_P010);
    EXPECT_EQ(MFGetAttributeUINT32(video.type.get(), MF_MT_VIDEO_NOMINAL_RANGE, 0),
              static_cast<UINT32>(MFNominalRange_16_235));
    ASSERT_EQ(video.pictures.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        const std::span values(reinterpret_cast<const uint16_t*>(video.pictures[i].data.data()),
                               video.pictures[i].data.size() / sizeof(uint16_t));
        const size_t size = expected[i].size();
        ASSERT_TRUE(std::ranges::equal(values.first(size), expected[i], {}, [](uint16_t value) { return value >> 6; }))
            << "picture " << i;
        ASSERT_TRUE(std::ranges::all_of(values.subspan(size), [](uint16_t value) { return value == 512 << 6; }))
            << "picture " << i << " has a colour";
    }
}

// Players do not know it either, but the film has to go on.
TEST(VideoTransform, DecodesFilmsWithAnUnusualMatrix)
{
    const auto path = MediaPath("hevc-ycgco.mp4");
    const auto expected = ReadBrightness(ReadCompressed(OpenReader(path).get(), kFirstVideo));
    const Video video = DecodeVideo(OpenReader(path).get(), MFVideoFormat_NV12);
    ASSERT_EQ(video.pictures.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        const auto brightness = std::span(video.pictures[i].data).first(expected[i].size());
        ASSERT_TRUE(std::ranges::equal(brightness, expected[i])) << "picture " << i;
    }
}

// The extension of Microsoft for HEIF takes the first format it is offered, but does not treat all of them well.
TEST(VideoTransform, OffersPhotosAsMicrosoftNeedsThem)
{
    struct Case
    {
        const char* file;
        bool isPhoto;
        MFVideoPrimaries primaries;
        MFVideoTransferFunction transfer;
        MFVideoTransferMatrix matrix;
        GUID expected;
    };
    const Case cases[] = {
        // Without colour
        {"hevc-grey.mp4", false, MFVideoPrimaries_Unknown, MFVideoTransFunc_Unknown, MFVideoTransferMatrix_Unknown,
         MFVideoFormat_P010},
        {"hevc-grey.mp4", true, MFVideoPrimaries_Unknown, MFVideoTransFunc_Unknown, MFVideoTransferMatrix_Unknown,
         MFVideoFormat_NV12},
        // In sRGB with the matrix of BT.601, like most photos
        {"hevc-main.mp4", false, MFVideoPrimaries_BT709, MFVideoTransFunc_sRGB, MFVideoTransferMatrix_BT601,
         MFVideoFormat_NV12},
        {"hevc-main.mp4", true, MFVideoPrimaries_BT709, MFVideoTransFunc_sRGB, MFVideoTransferMatrix_BT601,
         MFVideoFormat_P010},
        {"hevc-main.mp4", true, MFVideoPrimaries_BT709, MFVideoTransFunc_709, MFVideoTransferMatrix_BT601,
         MFVideoFormat_P010},
        // With another matrix, other primaries, or when something is not known
        {"hevc-main.mp4", true, MFVideoPrimaries_BT709, MFVideoTransFunc_sRGB, MFVideoTransferMatrix_BT709,
         MFVideoFormat_NV12},
        {"hevc-main.mp4", true, MFVideoPrimaries_DCI_P3, MFVideoTransFunc_sRGB, MFVideoTransferMatrix_BT601,
         MFVideoFormat_NV12},
        {"hevc-main.mp4", true, MFVideoPrimaries_BT709, MFVideoTransFunc_Unknown, MFVideoTransferMatrix_BT601,
         MFVideoFormat_NV12},
        {"hevc-main.mp4", true, MFVideoPrimaries_BT709, MFVideoTransFunc_sRGB, MFVideoTransferMatrix_Unknown,
         MFVideoFormat_NV12},
    };
    for (const Case& test : cases)
    {
        SCOPED_TRACE(::testing::Message() << test.file << (test.isPhoto ? " as a photo, " : " as a film, ")
                                          << test.primaries << ", " << test.transfer << ", " << test.matrix);
        const auto stream = ReadCompressed(OpenReader(MediaPath(test.file)).get(), kFirstVideo);
        const auto type = MakeType(MFMediaType_Video, MFVideoFormat_HEVC);
        // The extension does not know more than this about a photo. All sources of films know their speed.
        for (const GUID& key : {MF_MT_FRAME_SIZE, MF_MT_MPEG_SEQUENCE_HEADER, MF_MT_MPEG4_SAMPLE_DESCRIPTION})
        {
            wil::unique_prop_variant value;
            if (SUCCEEDED(stream.type->GetItem(key, &value)))
            {
                ASSERT_HRESULT_SUCCEEDED(type->SetItem(key, value));
            }
        }
        if (!test.isPhoto)
        {
            ASSERT_HRESULT_SUCCEEDED(MFSetAttributeRatio(type.get(), MF_MT_FRAME_RATE, 30, 1));
        }
        ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, test.primaries));
        ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, test.transfer));
        ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_YUV_MATRIX, test.matrix));

        TransformRunner runner(CreateVideoDecoder(), type.get());
        runner.Send(stream.samples.front().get());
        runner.Drain();
        ASSERT_EQ(runner.samples.size(), 1u);
        wil::com_ptr<IMFMediaType> offered;
        ASSERT_HRESULT_SUCCEEDED(runner.Transform()->GetOutputAvailableType(0, 0, &offered));
        GUID subtype{};
        ASSERT_HRESULT_SUCCEEDED(offered->GetGUID(MF_MT_SUBTYPE, &subtype));
        EXPECT_EQ(subtype, test.expected);
    }
}

// --- Colours --------------------------------------------------------------------------------------------------------

// The players of Windows look at the primaries to find out which matrix the pictures were made with.
TEST(Color, HasPrimariesThatFitTheMatrix)
{
    struct Case
    {
        AVColorPrimaries primaries;
        AVColorSpace matrix;
        UINT32 expected;
    };
    const Case cases[] = {
        {AVCOL_PRI_UNSPECIFIED, AVCOL_SPC_BT709, MFVideoPrimaries_BT709},
        {AVCOL_PRI_BT709, AVCOL_SPC_BT709, MFVideoPrimaries_BT709},
        {AVCOL_PRI_SMPTE170M, AVCOL_SPC_BT709, MFVideoPrimaries_BT709},
        {AVCOL_PRI_SMPTE432, AVCOL_SPC_BT709, MFVideoPrimaries_DCI_P3},
        {AVCOL_PRI_UNSPECIFIED, AVCOL_SPC_SMPTE170M, MFVideoPrimaries_SMPTE170M},
        {AVCOL_PRI_BT709, AVCOL_SPC_SMPTE170M, MFVideoPrimaries_SMPTE170M},
        {AVCOL_PRI_BT470BG, AVCOL_SPC_SMPTE170M, MFVideoPrimaries_BT470_2_SysBG},
        {AVCOL_PRI_BT709, AVCOL_SPC_BT470BG, MFVideoPrimaries_BT470_2_SysBG},
        {AVCOL_PRI_UNSPECIFIED, AVCOL_SPC_BT2020_NCL, MFVideoPrimaries_BT2020},
        {AVCOL_PRI_BT709, AVCOL_SPC_UNSPECIFIED, MFVideoPrimaries_BT709},
        {AVCOL_PRI_BT709, AVCOL_SPC_RGB, MFVideoPrimaries_BT709},
        {AVCOL_PRI_UNSPECIFIED, AVCOL_SPC_UNSPECIFIED, MFVideoPrimaries_Unknown},
    };
    for (const Case& test : cases)
    {
        const auto type = MakeType(MFMediaType_Video, MFVideoFormat_NV12);
        lc::WriteColor(type.get(), {.primaries = test.primaries, .matrix = test.matrix});
        EXPECT_EQ(MFGetAttributeUINT32(type.get(), MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_Unknown), test.expected)
            << av_color_primaries_name(test.primaries) << " with " << av_color_space_name(test.matrix);
    }
}

// --- Formats of the pictures ---------------------------------------------------------------------------------------

// A picture that ends, or begins, right at a page of memory that cannot be read.
class GuardedPicture
{
public:
    GuardedPicture(AVPixelFormat format, int width, int height, bool upsideDown)
    {
        const auto size = static_cast<size_t>(av_image_get_buffer_size(format, width, height, 1));
        const size_t page = 4096;
        const size_t room = (size + page - 1) / page * page;
        m_memory.reset(VirtualAlloc(nullptr, room + 2 * page, MEM_RESERVE, PAGE_NOACCESS));
        THROW_LAST_ERROR_IF_NULL(m_memory);
        auto* const usable = static_cast<uint8_t*>(m_memory.get()) + page;
        THROW_LAST_ERROR_IF_NULL(VirtualAlloc(usable, room, MEM_COMMIT, PAGE_READWRITE));
        uint8_t* const start = upsideDown ? usable : usable + room - size;
        for (size_t i = 0; i < size; ++i)
        {
            start[i] = static_cast<uint8_t>(i * 31 % 251);
        }
        frame->format = format;
        frame->width = width;
        frame->height = height;
        lc::ThrowIfAvFailed(av_image_fill_arrays(frame->data, frame->linesize, start, format, width, height, 1));
        // The writer keeps a reference to what it converts.
        frame->buf[0] = av_buffer_create(start, size, [](void*, uint8_t*) {}, nullptr, AV_BUFFER_FLAG_READONLY);
        if (upsideDown)
        {
            frame->data[0] += ptrdiff_t{frame->linesize[0]} * (height - 1);
            frame->linesize[0] = -frame->linesize[0];
        }
    }

    lc::FramePtr frame = lc::AllocateFrame();

private:
    wil::unique_virtualalloc_ptr<> m_memory;
};

TEST(FrameWriter, ReadsNothingBeyondThePicture)
{
    struct Case
    {
        AVPixelFormat format;
        bool upsideDown;
    };
    for (const Case& test :
         {Case{AV_PIX_FMT_YUV420P, false}, Case{AV_PIX_FMT_NV12, false}, Case{AV_PIX_FMT_YUV422P, false},
          Case{AV_PIX_FMT_YUV444P, false}, Case{AV_PIX_FMT_YUYV422, false}, Case{AV_PIX_FMT_GRAY8, false},
          Case{AV_PIX_FMT_YUV420P10LE, false}, Case{AV_PIX_FMT_BGRA, false}, Case{AV_PIX_FMT_BGRA, true},
          Case{AV_PIX_FMT_BGR24, false}, Case{AV_PIX_FMT_BGR24, true}, Case{AV_PIX_FMT_RGB555LE, true}})
    {
        const GuardedPicture picture(test.format, 101, 57, test.upsideDown);
        for (const lc::OutputFormat& format : lc::OutputFormatsFor(test.format, {}))
        {
            lc::FrameWriter writer;
            writer.SetFormat(format, 101, 57, nullptr);
            EXPECT_TRUE(writer.Write(*picture.frame)) << av_get_pix_fmt_name(test.format);
        }
    }
}

// The writer divides its work. This tries many heights, so that the parts have all kinds of sizes.
TEST(FrameWriter, CopiesWithoutLoss)
{
    const std::pair<AVPixelFormat, GUID> cases[] = {
        {AV_PIX_FMT_YUV420P, MFVideoFormat_I420}, {AV_PIX_FMT_NV12, MFVideoFormat_NV12},
        {AV_PIX_FMT_P010LE, MFVideoFormat_P010},  {AV_PIX_FMT_YUYV422, MFVideoFormat_YUY2},
        {AV_PIX_FMT_Y210LE, MFVideoFormat_Y210},  {AV_PIX_FMT_BGRA, MFVideoFormat_ARGB32},
    };
    for (const auto& [pixelFormat, subtype] : cases)
    {
        const auto formats = lc::OutputFormatsFor(pixelFormat, {});
        const auto format = std::ranges::find(formats, subtype, &lc::OutputFormat::subtype);
        ASSERT_NE(format, formats.end()) << av_get_pix_fmt_name(pixelFormat);
        for (const int height : {90, 180, 240, 242, 360, 486, 720, 1080})
        {
            const GuardedPicture picture(pixelFormat, 128, height, false);
            lc::FrameWriter writer;
            writer.SetFormat(*format, 128, height, nullptr);
            const auto written = Contents(writer.Write(*picture.frame).get());
            const std::span<const uint8_t> expected(picture.frame->data[0], written.size());
            EXPECT_TRUE(std::ranges::equal(written, expected)) << av_get_pix_fmt_name(pixelFormat) << " " << height;
        }
    }
}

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
    {"prores-interlaced.mov", MFVideoFormat_P010, 6},
    {"prores-4444.mov", MFVideoFormat_P010, 4},
    {"mpeg2-422.mxf", MFVideoFormat_NV12, 15},
    {"dv.mov", MFVideoFormat_NV12, 2},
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
        UINT32 width = 0;
        UINT32 height = 0;
        ASSERT_HRESULT_SUCCEEDED(MFGetAttributeSize(type.get(), MF_MT_FRAME_SIZE, &width, &height));
        IMFSample* first = runner.samples.front().get();
        const bool interlaced = MFGetAttributeUINT32(first, MFSampleExtension_Interlaced, FALSE) && height % 4 == 0;
        const std::vector<uint8_t> picture = ToNv12(type.get(), Contents(first), interlaced);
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
