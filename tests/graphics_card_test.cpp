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
template <typename Film>
std::vector<lc::FramePtr> DecodeOnCpu(const Film& film)
{
    std::vector<lc::FramePtr> frames;
    ForEachFrame(film, nullptr, [&](const AVFrame& frame) { frames.emplace_back(av_frame_clone(&frame)); });
    return frames;
}

// Compares them with those of a card. Tells which ones are really from there, and not from somebody who has helped.
template <typename Film>
std::vector<bool> ExpectSameFilm(const Film& film, ID3D11Device* card, const std::vector<lc::FramePtr>& expected)
{
    lc::TextureReader reader;
    std::vector<bool> isFromCard;
    ForEachFrame(film, card, [&](const AVFrame& frame) {
        const size_t i = isFromCard.size();
        ASSERT_LT(i, expected.size());
        isFromCard.push_back(frame.format == AV_PIX_FMT_D3D11);
        const lc::FramePtr picture = isFromCard[i] ? reader.Read(frame) : nullptr;
        ExpectSamePicture(picture ? *picture : frame, *expected[i]);
    });
    EXPECT_EQ(isFromCard.size(), expected.size());
    return isFromCard;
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

class DifficultFilms : public ::testing::TestWithParam<const char*>
{
};

// The range extensions, which FFmpeg only knows with a patch of ours, and what drivers fail with. The standard defines
// every bit of the result, and a card that would make mistakes must not be asked.
TEST_P(DifficultFilms, AreExactOnEveryCard)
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
        ExpectSameFilm(path, card.get(), expected);
    }
}

INSTANTIATE_TEST_SUITE_P(Media, DifficultFilms,
                         ::testing::Values("hevc-420-12.mp4", "hevc-422.mp4", "hevc-422-10.mp4", "hevc-422-12.mp4",
                                           "hevc-444.mp4", "hevc-444-10.mp4", "hevc-444-12.mp4", "hevc-444-many.mp4",
                                           "hevc-nine-references.mp4", "vp9-resized.webm"),
                         [](const auto& info) {
                             std::string name = std::filesystem::path(info.param).stem().string();
                             std::ranges::replace(name, '-', '_');
                             return name;
                         });

// A picture may refer to more others than a card can know, or to some of another size. That does not have to be so from
// the beginning.
TEST(GraphicsCard, HandsOverInTheMiddleOfAFilm)
{
    size_t cards = 0;
    for (const char* file : {"hevc-nine-references.mp4", "vp9-resized.webm"})
    {
        SCOPED_TRACE(file);
        const auto path = MediaPath(file);
        const std::vector<lc::FramePtr> expected = DecodeOnCpu(path);
        ASSERT_FALSE(expected.empty());
        for (const auto& card : GraphicsCards())
        {
            const std::vector<bool> isFromCard = ExpectSameFilm(path, card.get(), expected);
            if (!isFromCard.empty() && isFromCard.front())
            {
                ++cards;
                EXPECT_FALSE(isFromCard.back());
                EXPECT_TRUE(std::ranges::is_partitioned(isFromCard, std::identity{})) << "it went back and forth";
            }
        }
    }
    if (cards == 0)
    {
        GTEST_SKIP() << "no graphics card for these films";
    }
}

// What follows in a broadcast or a conversation may be larger than the textures.
TEST(GraphicsCard, FollowsFilmsThatGrow)
{
    constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    CompressedStream film = ReadCompressed(OpenReader(MediaPath("av1-small.mp4")).get(), kStream);
    const CompressedStream rest = ReadCompressed(OpenReader(MediaPath("av1-main.mp4")).get(), kStream);
    std::ranges::copy(rest.samples, std::back_inserter(film.samples));
    const std::vector<lc::FramePtr> expected = DecodeOnCpu(film);
    ASSERT_EQ(expected.size(), 36u);
    EXPECT_EQ(expected.front()->width, 256);
    EXPECT_EQ(expected.back()->width, 320);
    size_t cards = 0;
    for (const auto& card : GraphicsCards())
    {
        const std::vector<bool> isFromCard = ExpectSameFilm(film, card.get(), expected);
        if (!isFromCard.empty() && isFromCard.front())
        {
            ++cards;
            EXPECT_TRUE(isFromCard.back()) << "the card has given up";
        }
    }
    if (cards == 0)
    {
        GTEST_SKIP() << "no graphics card for AV1";
    }
}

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
        ExpectSameFilm(largeFilm, card.get(), expected);
        EXPECT_EQ(FirstFormat(largeFilm, card.get()), AV_PIX_FMT_Y210LE) << "the pictures are from the processor";
    }
}

} // namespace
} // namespace lctest
