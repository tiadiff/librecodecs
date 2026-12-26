// What the graphics cards of the computer do has to look like the work of the processor. Every card gets its turn.

#include "pch.h"

#include "codecs/decoded_texture.h"
#include "support/media.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

void ExpectSamePicture(const AVFrame& actual, const AVFrame& expected)
{
    ASSERT_EQ(actual.width, expected.width);
    ASSERT_EQ(actual.height, expected.height);
    EXPECT_EQ(actual.best_effort_timestamp, expected.best_effort_timestamp);
    for (int component = 0; component < 3; ++component)
    {
        EXPECT_EQ(NumbersOf(actual, component), NumbersOf(expected, component)) << "component " << component;
    }
}

// The pictures of a film from the processor.
std::vector<lc::FramePtr> DecodeOnCpu(const std::filesystem::path& path)
{
    std::vector<lc::FramePtr> frames;
    ForEachFrame(path, nullptr, [&](const AVFrame& frame) { frames.emplace_back(av_frame_clone(&frame)); });
    return frames;
}

// Where the first picture of a film comes from. AV_PIX_FMT_D3D11 is the card itself.
AVPixelFormat FirstFormat(const std::filesystem::path& path, ID3D11Device* card)
{
    AVPixelFormat format = AV_PIX_FMT_NONE;
    ForEachFrame(path, card, [&](const AVFrame& frame) {
        format = format == AV_PIX_FMT_NONE ? static_cast<AVPixelFormat>(frame.format) : format;
    });
    return format;
}

// --- Decoding -------------------------------------------------------------------------------------------------------

class RangeExtensions : public ::testing::TestWithParam<const char*>
{
};

// FFmpeg does not do this by itself, see the port. The standard defines every bit of the result, and a card that would
// make mistakes must not be asked.
TEST_P(RangeExtensions, AreExactOnEveryCard)
{
    const auto cards = GraphicsCards();
    if (cards.empty())
    {
        GTEST_SKIP() << "no graphics card";
    }
    const auto path = MediaPath(GetParam());
    const std::vector<lc::FramePtr> expected = DecodeOnCpu(path);
    ASSERT_FALSE(expected.empty());
    for (const auto& card : cards)
    {
        lc::TextureReader reader;
        size_t count = 0;
        ForEachFrame(path, card.get(), [&](const AVFrame& frame) {
            ASSERT_LT(count, expected.size());
            const lc::FramePtr picture = frame.format == AV_PIX_FMT_D3D11 ? reader.Read(frame) : nullptr;
            ExpectSamePicture(picture ? *picture : frame, *expected[count++]);
        });
        EXPECT_EQ(count, expected.size());
    }
}

INSTANTIATE_TEST_SUITE_P(Media, RangeExtensions,
                         ::testing::Values("hevc-420-12.mp4", "hevc-422.mp4", "hevc-422-10.mp4", "hevc-422-12.mp4",
                                           "hevc-444.mp4", "hevc-444-10.mp4", "hevc-444-12.mp4", "hevc-444-many.mp4",
                                           "hevc-444-too-many.mp4"),
                         [](const auto& info) {
                             std::string name(info.param, std::strlen(info.param) - std::strlen(".mp4"));
                             std::ranges::replace(name, '-', '_');
                             return name;
                         });

// The card of the player is often the one that cannot decode what cameras record, and the one in the processor can.
TEST(GraphicsCard, GetsHelpWithLargeFilms)
{
    const auto largeFilm = MediaPath("hevc-422-10-large.mp4");
    const auto smallFilm = MediaPath("hevc-422-10.mp4");
    const std::vector<lc::FramePtr> expected = DecodeOnCpu(largeFilm);
    ASSERT_EQ(expected.size(), 12u);
    EXPECT_EQ(expected[0]->format, AV_PIX_FMT_YUV422P10LE);

    std::vector<wil::com_ptr<ID3D11Device>> helpless;
    const std::vector<wil::com_ptr<ID3D11Device>> cards = GraphicsCards();
    std::ranges::copy_if(cards, std::back_inserter(helpless),
                         [&](const auto& card) { return FirstFormat(smallFilm, card.get()) != AV_PIX_FMT_D3D11; });
    if (helpless.empty() || helpless.size() == cards.size())
    {
        GTEST_SKIP() << "not the right graphics cards for this";
    }
    for (const auto& card : helpless)
    {
        // Another card does not have to wake up for what is no trouble for the processor.
        EXPECT_EQ(FirstFormat(smallFilm, card.get()), AV_PIX_FMT_YUV422P10LE);

        size_t count = 0;
        ForEachFrame(largeFilm, card.get(), [&](const AVFrame& frame) {
            ASSERT_LT(count, expected.size());
            EXPECT_EQ(frame.format, AV_PIX_FMT_Y210LE) << "picture " << count << " is from the processor";
            ExpectSamePicture(frame, *expected[count++]);
        });
        EXPECT_EQ(count, expected.size());
    }
}

} // namespace
} // namespace lctest
