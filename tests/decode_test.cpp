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
    {"hevc-cropped.hevc", MFVideoFormat_NV12, true, true},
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
    {"vc1.m2ts", MFVideoFormat_NV12, true, true},
    {"vc1.mkv", MFVideoFormat_NV12, false, true},
    {"mpeg2-422.mxf", MFVideoFormat_YUY2, true, false},
    {"h264-422-10.mxf", MFVideoFormat_Y210, true, true},
    {"h264-422-10.mp4", MFVideoFormat_Y210, true, true},
    {"h264-422-10.avi", MFVideoFormat_Y210, true, true},
    {"h264.avi", MFVideoFormat_NV12, true, true},
    {"h264.mpg", MFVideoFormat_NV12, true, true},
    {"hevc-422-10.mp4", MFVideoFormat_Y210, false, true},
    {"hevc-422-10-large.mp4", MFVideoFormat_Y210, false, true},
    {"hevc-422.mp4", MFVideoFormat_YUY2, false, true},
    {"prores-422hq.mov", MFVideoFormat_Y210, false, false},
    {"prores-interlaced.mov", MFVideoFormat_Y210, false, false},
    {"dnxhr-hq.mxf", MFVideoFormat_YUY2, true, false},
    {"xvid.avi", MFVideoFormat_NV12, false, false},
    {"h263-plus.avi", MFVideoFormat_NV12, false, false},
    {"huffyuv.avi", MFVideoFormat_YUY2, true, true},
    {"utvideo-rgb.avi", MFVideoFormat_RGB32, true, true},
    {"cinepak.avi", MFVideoFormat_RGB32, false, true},
    {"qtrle.mov", MFVideoFormat_RGB32, false, true},
    {"png.mov", MFVideoFormat_RGB32, false, true},
    {"smc.mov", MFVideoFormat_RGB32, false, true},
    {"msrle.avi", MFVideoFormat_RGB32, false, true},
    {"jpeg2000.mov", MFVideoFormat_YUY2, false, true},
    {"jpeg2000-10.mov", MFVideoFormat_Y210, false, true},
    {"ffv1.mkv", MFVideoFormat_NV12, true, true},
    {"theora.ogv", MFVideoFormat_NV12, true, true},
    {"sorenson.flv", MFVideoFormat_NV12, true, false},
    {"rv20.rm", MFVideoFormat_NV12, true, false},
    {"movie-hevc-eac3.mkv", MFVideoFormat_NV12, false, true},
    {"movie-av1-opus.webm", MFVideoFormat_NV12, false, true},
    {"movie-mpeg2-ac3.ts", MFVideoFormat_NV12, false, false},
    {"movie-mpeg1-mp2.mpg", MFVideoFormat_NV12, true, false},
    {"movie-flv.flv", MFVideoFormat_NV12, true, false},
    {"movie-amv.amv", MFVideoFormat_NV12, true, false},
};

std::string CaseName(const ::testing::TestParamInfo<VideoCase>& info)
{
    std::string name = info.param.file;
    std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
    return name;
}

// How many frames of a .ts file Windows hands over. Most versions keep the last one for themselves.
size_t CountDelivered(const std::filesystem::path& path)
{
    const auto stream = ReadCompressed(OpenReader(path).get(), kFirstVideo);
    return std::ranges::count_if(stream.samples, [](const auto& sample) {
        LONGLONG time = 0;
        return sample->GetSampleTime(&time) == S_OK; // large frames come in pieces, and only the first has a time
    });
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
    const auto expected = ReadChecksums(test.file);
    const auto path = MediaPath(test.file);
    const size_t delivered = path.extension() == ".ts" ? CountDelivered(path) : expected.size();
    ASSERT_TRUE(delivered == expected.size() || delivered + 1 == expected.size());
    const Video video = DecodeVideo(OpenReader(path, {.ourSource = test.ourSource}).get(), test.subtype);

    ASSERT_EQ(video.pictures.size(), delivered);
    size_t position = 0; // in the expected pictures
    for (size_t i = 0; i < delivered; ++i, ++position)
    {
        const std::string checksum = Md5(video.pictures[i].data);
        if (checksum != expected[position] && position - i < expected.size() - delivered)
        {
            ++position; // the last frame of the file, which need not be the last one shown
        }
        ASSERT_EQ(checksum, expected[position]) << "picture " << i << " is different";
        if (i > 0)
        {
            ASSERT_GT(video.pictures[i].time, video.pictures[i - 1].time) << "picture " << i << " is out of order";
        }
        if (path.extension() == ".avi")
        {
            // Here the pictures just follow each other, and the first one belongs to the beginning of the sound.
            constexpr double kMillisecond = 10'000;
            ASSERT_NEAR(static_cast<double>(video.pictures[i].time),
                        static_cast<double>(video.pictures[i].duration) * static_cast<double>(i), kMillisecond)
                << "picture " << i << " is not on time";
        }
    }
}

TEST_P(VideoFile, GpuMatchesCpu)
{
    const VideoCase& test = GetParam();
    const auto path = MediaPath(test.file);
    Video cpu;
    for (const auto& card : GraphicsCards())
    {
        const auto manager = CreateDeviceManager(card.get());
        if (!SupportsTextures(manager.get(), test.subtype))
        {
            continue;
        }
        if (cpu.pictures.empty())
        {
            cpu = DecodeVideo(OpenReader(path, {.ourSource = test.ourSource}).get(), test.subtype);
        }
        const ReaderOptions options{.ourSource = test.ourSource, .deviceManager = manager.get()};
        const Video gpu = DecodeVideo(OpenReader(path, options).get(), test.subtype);

        ASSERT_EQ(gpu.pictures.size(), cpu.pictures.size());
        for (size_t i = 0; i < cpu.pictures.size(); ++i)
        {
            ASSERT_TRUE(gpu.pictures[i].fromGpu) << "picture " << i << " is not a texture";
            ASSERT_EQ(gpu.pictures[i].time, cpu.pictures[i].time);
            const double psnr = Psnr(gpu.pictures[i].data, cpu.pictures[i].data);
            ASSERT_GE(psnr, test.isExact ? 100.0 : 40.0) << "picture " << i << " is different";
        }
    }
    if (cpu.pictures.empty())
    {
        GTEST_SKIP() << "no graphics card knows the format";
    }
}

INSTANTIATE_TEST_SUITE_P(Media, VideoFile, ::testing::ValuesIn(kVideoCases), CaseName);

} // namespace
} // namespace lctest
