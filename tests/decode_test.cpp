// Decodes files through the source reader of Windows and compares every picture.

#include "pch.h"

#include "support/media.h"

#include <gtest/gtest.h>
#include <mfreadwrite.h>

#include <cmath>

namespace lctest
{
namespace
{

constexpr auto kFirstVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

struct VideoCase
{
    const char* file;
    GUID subtype;
    bool ourSource; // a container Windows cannot open
    bool isExact;   // the standard defines the result bit by bit, for others it depends on the processor
};

const VideoCase kVideoCases[] = {
    {"hevc-main.mp4", MFVideoFormat_NV12, false, true},
    {"hevc-main.mkv", MFVideoFormat_NV12, false, true},
    {"hevc-main.ts", MFVideoFormat_NV12, false, true},
    {"hevc-main.hevc", MFVideoFormat_NV12, true, true},
    {"hevc-main10-hdr.mp4", MFVideoFormat_P010, false, true},
    {"av1-main.mp4", MFVideoFormat_NV12, false, true},
    {"av1-main.mkv", MFVideoFormat_NV12, false, true},
    {"av1-main10.mp4", MFVideoFormat_P010, false, true},
    {"av1-main.ivf", MFVideoFormat_NV12, true, true},
    {"vp9-profile0.webm", MFVideoFormat_NV12, false, true},
    {"vp9-profile2.webm", MFVideoFormat_P010, false, true},
    {"vp8.webm", MFVideoFormat_NV12, false, true},
    {"mpeg2.ts", MFVideoFormat_NV12, false, false},
    {"mpeg2.mpg", MFVideoFormat_NV12, true, false},
    {"mpeg2-interlaced.ts", MFVideoFormat_NV12, false, false},
    {"mpeg1.mpg", MFVideoFormat_NV12, true, false},
    {"ffv1.mkv", MFVideoFormat_NV12, true, true},
    {"theora.ogv", MFVideoFormat_NV12, true, true},
    {"sorenson.flv", MFVideoFormat_NV12, true, false},
    {"rv20.rm", MFVideoFormat_NV12, true, false},
    {"movie-hevc-eac3.mkv", MFVideoFormat_NV12, false, true},
    {"movie-av1-opus.webm", MFVideoFormat_NV12, false, true},
    {"movie-mpeg2-ac3.ts", MFVideoFormat_NV12, false, false},
    {"movie-flv.flv", MFVideoFormat_NV12, true, false},
};

std::string CaseName(const ::testing::TestParamInfo<VideoCase>& info)
{
    std::string name = info.param.file;
    std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
    return name;
}

class VideoFile : public ::testing::TestWithParam<VideoCase>
{
};

TEST_P(VideoFile, MatchesIndependentDecoder)
{
    const VideoCase& test = GetParam();
    if (!test.isExact && sizeof(void*) == 4)
    {
        GTEST_SKIP() << "the checksums come from a 64-bit program";
    }
    auto expected = ReadChecksums(test.file);
    const auto path = MediaPath(test.file);
    if (path.extension() == ".ts")
    {
        // The TS source of most versions of Windows keeps the last frame of a file for itself.
        const auto stream = ReadCompressed(OpenReader(path).get(), kFirstVideo);
        ASSERT_GE(stream.samples.size() + 1, expected.size());
        expected.resize(std::min(expected.size(), stream.samples.size()));
    }
    const Video video = DecodeVideo(OpenReader(path, {.ourSource = test.ourSource}).get(), test.subtype);

    ASSERT_EQ(video.pictures.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        ASSERT_EQ(Md5(video.pictures[i].data), expected[i]) << "picture " << i << " is different";
        if (i > 0)
        {
            ASSERT_GT(video.pictures[i].time, video.pictures[i - 1].time) << "picture " << i << " is out of order";
        }
    }
}

TEST_P(VideoFile, GpuMatchesCpu)
{
    const auto manager = CreateDeviceManager();
    if (!manager)
    {
        GTEST_SKIP() << "no GPU with video support";
    }
    const VideoCase& test = GetParam();
    if (!SupportsTextures(manager.get(), test.subtype))
    {
        GTEST_SKIP() << "the GPU does not know the format";
    }
    const auto path = MediaPath(test.file);
    const Video cpu = DecodeVideo(OpenReader(path, {.ourSource = test.ourSource}).get(), test.subtype);
    const Video gpu = DecodeVideo(OpenReader(path, {.ourSource = test.ourSource, .deviceManager = manager.get()}).get(),
                                  test.subtype);

    ASSERT_EQ(gpu.pictures.size(), cpu.pictures.size());
    for (size_t i = 0; i < cpu.pictures.size(); ++i)
    {
        ASSERT_TRUE(gpu.pictures[i].fromGpu) << "picture " << i << " is not a texture";
        ASSERT_EQ(gpu.pictures[i].time, cpu.pictures[i].time);
        const double psnr = Psnr(gpu.pictures[i].data, cpu.pictures[i].data);
        ASSERT_GE(psnr, test.isExact ? 100.0 : 40.0) << "picture " << i << " is different";
    }
}

INSTANTIATE_TEST_SUITE_P(Media, VideoFile, ::testing::ValuesIn(kVideoCases), CaseName);

} // namespace
} // namespace lctest
