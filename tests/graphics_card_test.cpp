// What the graphics cards of the computer do has to look like the work of the processor. Every card gets its turn.

#include "pch.h"

#include "codecs/decoded_texture.h"
#include "codecs/video_decoder.h"
#include "support/media.h"

#include <gtest/gtest.h>

#include <map>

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

// The same film from an encoder that takes the standard of HEVC at its word. Nothing in the middle layer refers to
// other pictures of that layer, so they are marked as if nobody needed them. But those of the highest layer do.
void MarkMiddleLayer(IMFSample* sample)
{
    wil::com_ptr<IMFMediaBuffer> buffer;
    THROW_IF_FAILED(sample->ConvertToContiguousBuffer(&buffer));
    BYTE* data = nullptr;
    DWORD length = 0;
    THROW_IF_FAILED(buffer->Lock(&data, nullptr, &length));
    const auto unlock = wil::scope_exit([&] { buffer->Unlock(); });
    for (DWORD i = 0; i + 4 < length; ++i)
    {
        const bool isStart = data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1;
        const int type = data[i + 3] >> 1 & 0x3f;
        const int layer = (data[i + 4] & 7) - 1;
        if (isStart && type < 16 && layer == 1)
        {
            data[i + 3] &= ~2; // the types with an odd number are for pictures that others of the layer refer to
        }
    }
}

// For a player that is late, the decoder leaves out pictures that no other refers to. The others have to be the same as
// before, whoever decodes them, and shown when they were. They are compared with those of the same card, because the
// standards of MPEG-2 and VC-1 allow small differences.
TEST(GraphicsCard, LeavesOutWhatNoOtherPictureNeeds)
{
    struct Case
    {
        const char* file;
        bool canLeaveOut; // not every decoder of FFmpeg does, and not every film has such pictures
    };
    // Half of the pictures in h264.mpg do not say when they are shown. They follow the one before, so none may be
    // missing.
    for (const auto& [file, canLeaveOut] :
         {Case{"hevc-main10-hdr.mp4", true}, Case{"hevc-422-10-large.mp4", true}, Case{"hevc-layers.mp4", true},
          Case{"hevc-nine-references.mp4", true}, Case{"h264.flv", true}, Case{"h264.mpg", false},
          Case{"mpeg2.mpg", true}, Case{"vc1.mkv", false}, Case{"vp8.webm", false}, Case{"vp9-profile0.webm", false},
          Case{"vp9-resized.webm", false}, Case{"av1-main.mp4", false}})
    {
        SCOPED_TRACE(file);
        constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        const CompressedStream film = ReadCompressed(OpenReader(MediaPath(file), {.ourSource = true}).get(), kStream);
        if (file == std::string_view("hevc-layers.mp4"))
        {
            std::ranges::for_each(film.samples, [](const auto& sample) { MarkMiddleLayer(sample.get()); });
        }
        std::vector<wil::com_ptr<ID3D11Device>> devices = GraphicsCards();
        devices.insert(devices.begin(), nullptr); // the processor
        std::map<double, std::vector<int64_t>> timesOnProcessor;
        for (const auto& device : devices)
        {
            const auto decode = [&](double leftOut) {
                lc::TextureReader reader;
                std::vector<lc::FramePtr> frames;
                const auto keep = [&](const AVFrame& frame) {
                    const bool isTexture = frame.format == AV_PIX_FMT_D3D11;
                    frames.push_back(isTexture ? reader.Read(frame) : lc::FramePtr(av_frame_clone(&frame)));
                };
                ForEachFrame(film, device.get(), keep, leftOut);
                return frames;
            };
            const std::vector<lc::FramePtr> all = decode(0);
            size_t before = all.size();
            for (const double leftOut : {0.4, 1.0})
            {
                SCOPED_TRACE(leftOut);
                const std::vector<lc::FramePtr> some = decode(leftOut);
                EXPECT_GE(some.size(), std::max<size_t>(1, all.size() / 4));
                EXPECT_TRUE(canLeaveOut ? some.size() < before : some.size() <= before) << some.size();
                before = some.size();
                auto same = all.begin();
                std::vector<int64_t> times;
                for (const lc::FramePtr& picture : some)
                {
                    times.push_back(picture->best_effort_timestamp);
                    same = std::ranges::find(same, all.end(), times.back(),
                                             [](const lc::FramePtr& other) { return other->best_effort_timestamp; });
                    ASSERT_TRUE(same != all.end()) << "nothing was shown at " << times.back();
                    ExpectSamePicture(*picture, **same);
                    ++same;
                }
                // Which pictures remain does not depend on who decodes them. A card may give up in the middle of the
                // film: then another decoder begins again, and must neither lose one nor bring one back.
                const auto [onProcessor, isFirst] = timesOnProcessor.try_emplace(leftOut, times);
                EXPECT_TRUE(isFirst || times == onProcessor->second) << "other pictures than from the processor";
            }
        }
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

// Some display adapters advertise HEVC Main 12 but offer only a ten-bit surface. A different
// adapter may supply all twelve bits. It must neither change the pictures nor wake up for small clips.
TEST(GraphicsCard, GetsHelpWithLargeMain12)
{
    constexpr auto stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    const auto smallFilm = MediaPath("hevc-420-12.mp4");
    const auto largeFilm = MediaPath("hevc-420-12-large.mp4");
    const auto cards = GraphicsCards();
    std::vector<wil::com_ptr<ID3D11Device>> displayOnly;
    bool native = false;
    for (const auto& card : cards)
    {
        if (FirstFormat(largeFilm, card.get()) == AV_PIX_FMT_D3D11)
        {
            native = true;
        }
        else if (FirstFormat(smallFilm, card.get()) == AV_PIX_FMT_YUV420P12LE)
        {
            displayOnly.push_back(card);
        }
    }
    if (!native || displayOnly.empty())
    {
        GTEST_SKIP() << "requires two cards with different Main 12 support";
    }
    const auto check = [&](const std::filesystem::path& path, bool helper) {
        const auto data = ReadCompressed(OpenReader(path).get(), stream);
        const auto expected = DecodeOnCpu(data);
        ASSERT_EQ(expected.size(), helper ? 12u : 8u);
        for (const auto& card : displayOnly)
        {
            lc::VideoDecoder decoder(lc::ReadStreamFormat(data.type.get()));
            decoder.SetDevice(card.get());
            size_t index = 0;
            const auto collect = [&] {
                for (; const AVFrame* picture = decoder.Front(); decoder.Pop())
                {
                    ASSERT_LT(index, expected.size());
                    EXPECT_EQ(decoder.UsesGpu(), helper);
                    ASSERT_EQ(picture->format, AV_PIX_FMT_YUV420P12LE);
                    ExpectSamePicture(*picture, *expected[index]);
                    ++index;
                }
            };
            for (const auto& sample : data.samples)
            {
                decoder.Decode(sample.get());
                collect();
                if (::testing::Test::HasFatalFailure())
                {
                    return;
                }
            }
            decoder.Drain();
            collect();
            EXPECT_EQ(index, expected.size());
        }
    };
    check(smallFilm, false);
    check(largeFilm, true);
}

} // namespace
} // namespace lctest
