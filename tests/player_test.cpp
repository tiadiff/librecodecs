// Whether files play in the media engine of Windows, and with that in Store apps and newer desktop programs.

#include "pch.h"

#include "support/player.h"
#include "support/media.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

struct PlayerCase
{
    const char* name;
    bool hasVideo;
    bool hasAudio;
    bool ourSource = false;
};

std::ostream& operator<<(std::ostream& stream, const PlayerCase& test)
{
    return stream << test.name;
}

class PlayerFile : public ::testing::TestWithParam<PlayerCase>
{
};

TEST_P(PlayerFile, PlaysToTheEnd)
{
    const PlayerCase& test = GetParam();
    const Playback playback = Play(MediaPath(test.name), test.ourSource);
    if (playback.result == MF_E_CANNOT_CREATE_SINK && !test.hasVideo)
    {
        GTEST_SKIP() << "this computer has nothing to play sound with";
    }
    EXPECT_HRESULT_SUCCEEDED(playback.result);
    EXPECT_EQ(playback.pictures > 1, test.hasVideo) << playback.pictures;
    EXPECT_EQ(playback.hasAudio, test.hasAudio);
}

// To jump, the engine stops the source while some of its threads still ask for the next samples.
TEST(Player, JumpsToOtherPlaces)
{
    constexpr int kJumps = 25;
    const Playback playback = Play(MediaPath("movie-long.flv"), true, kJumps);
    EXPECT_HRESULT_SUCCEEDED(playback.result);
    EXPECT_GT(playback.pictures, kJumps);
}

constexpr PlayerCase kPlayerCases[] = {
    {"hevc-main.mp4", true, false},
    {"hevc-main10-hdr.mp4", true, false},
    {"hevc-422-10.mp4", true, false},
    {"hevc-422-10-large.mp4", true, false},
    {"hevc-444.mp4", true, false},
    {"hevc-main.ts", true, false},
    {"movie-hevc-eac3.mkv", true, true},
    {"av1-main10.mp4", true, false},
    {"prores-422hq.mov", true, false},
    {"cinepak.avi", true, false},
    {"dts-51.mkv", false, true},
    {"truehd-51.mkv", false, true},
    {"hevc-main.hevc", true, false, true},
    {"av1-main.ivf", true, false, true},
    {"av2-main.ivf", true, false, true},
    {"av2-main10.mp4", true, false, true},
    {"av2-stereo.obu", true, false, true},
    {"mpeg2.mpg", true, false, true},
    {"h264.mpg", true, false, true},
    {"movie-mpeg1-mp2.mpg", true, true, true},
    {"truehd.m2ts", false, true, true},
    {"vc1.m2ts", true, false, true},
    {"mpeg2-422.mxf", true, false, true},
    {"h264.flv", true, false, true},
    {"h264-422-10.mxf", true, false, true},
    {"dv.mov", true, false, true},
    {"ffv1.mkv", true, false, true},
    {"huffyuv.avi", true, false, true},
    {"sorenson.flv", true, false, true},
    {"movie-flv.flv", true, true, true},
    {"movie-amv.amv", true, true, true},
    {"movie.swf", true, true, true},
    {"movie.wtv", true, true, true},
    {"movie.avi", true, true, true},
    {"movie.rm", true, true, true},
    {"movie.wmv", true, true},
    {"late.wmv", true, true, true},
    {"movie-av1-opus.webm", true, true, true},
    {"theora.ogv", true, false, true},
    {"rv20.rm", true, false, true},
    {"opus.ogg", false, true, true},
    {"wavpack.wv", false, true, true},
    {"msrle-palettes.avi", true, false},
    {"alac.m4a", false, true},
    {"pcm.mkv", false, true},
    {"flac.flac", false, true},
    {"adpcm.wav", false, true}, // the decoder of Windows does not know 48 kHz
    {"flac-32.flac", false, true, true},
    {"h264-422-10.mp4", true, false, true},
    {"h264-422-10.ts", true, false, true},
    {"aac-51-side.mp4", false, true, true},
};

INSTANTIATE_TEST_SUITE_P(Media, PlayerFile, ::testing::ValuesIn(kPlayerCases), [](const auto& info) {
    std::string name = info.param.name;
    std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
    return name;
});

} // namespace
} // namespace lctest
