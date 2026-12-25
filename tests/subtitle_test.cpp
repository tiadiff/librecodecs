// Subtitles: how they are described, brought into a form that Windows knows, and seen in an app.

#include "pch.h"

#include "common/input_stream.h"
#include "source/demuxer.h"
#include "source/language.h"
#include "support/app_player.h"
#include "support/media.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

constexpr int64_t kSecond = lc::kTicksPerSecond;

lc::PacketPtr MakePacket(std::span<const uint8_t> data, int64_t time = 0)
{
    lc::PacketPtr packet = lc::AllocatePacket();
    lc::ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(data.size())));
    std::ranges::copy(data, packet->data);
    packet->pts = time;
    return packet;
}

lc::PacketPtr MakePacket(std::string_view text)
{
    return MakePacket({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
}

std::string TextOf(const lc::PacketPtr& packet)
{
    return packet ? std::string(reinterpret_cast<const char*>(packet->data), packet->size) : "(nothing)";
}

lc::SubtitleConverter ConverterFor(AVCodecID codec)
{
    AVCodecParameters parameters{};
    parameters.codec_id = codec;
    return lc::SubtitleConverter::Create(parameters).value();
}

std::unique_ptr<lc::Demuxer> OpenDemuxer(const std::string& name)
{
    const auto path = MediaPath(name);
    return std::make_unique<lc::Demuxer>(lc::InputStream::Create(OpenFile(path).get()), path.c_str());
}

// --- The forms they come in ------------------------------------------------------------------------------------------

TEST(Language, HasTwoLettersIfPossible)
{
    const std::pair<const wchar_t*, const wchar_t*> codes[] = {
        {L"ita", L"it"},  {L"ger", L"de"},  {L"deu", L"de"}, {L"zho", L"zh"}, {L"aar", L"aa"},      {L"zul", L"zu"},
        {L"fil", L"fil"}, {L"mul", L"mul"}, {L"it", L"it"},  {L"und", L""},   {L"pt-BR", L"pt-BR"}, {L"", L""},
    };
    for (const auto& [code, tag] : codes)
    {
        EXPECT_EQ(lc::LanguageTag(code), tag) << std::filesystem::path(code).string();
    }
}

TEST(Subtitles, AreOfferedWhenWindowsCanShowThem)
{
    const std::pair<AVCodecID, std::optional<lc::SubtitleFormat>> formats[] = {
        {AV_CODEC_ID_SUBRIP, lc::SubtitleFormat::Srt},
        {AV_CODEC_ID_MOV_TEXT, lc::SubtitleFormat::Srt},
        {AV_CODEC_ID_WEBVTT, lc::SubtitleFormat::Srt},
        {AV_CODEC_ID_ASS, lc::SubtitleFormat::Ssa},
        {AV_CODEC_ID_HDMV_PGS_SUBTITLE, lc::SubtitleFormat::Pgs},
        {AV_CODEC_ID_DVB_SUBTITLE, std::nullopt},
        {AV_CODEC_ID_DVD_SUBTITLE, std::nullopt}, // without its colours
    };
    for (const auto& [codec, format] : formats)
    {
        AVCodecParameters parameters{};
        parameters.codec_id = codec;
        const auto converter = lc::SubtitleConverter::Create(parameters);
        EXPECT_EQ(converter ? std::optional(converter->Format()) : std::nullopt, format) << avcodec_get_name(codec);
    }
    std::string header = "size: 720x576\npalette: 000000, ffffff\n";
    AVCodecParameters parameters{};
    parameters.codec_id = AV_CODEC_ID_DVD_SUBTITLE;
    parameters.extradata = reinterpret_cast<uint8_t*>(header.data());
    parameters.extradata_size = static_cast<int>(header.size());
    const auto converter = lc::SubtitleConverter::Create(parameters);
    ASSERT_TRUE(converter);
    EXPECT_EQ(std::string(converter->Header().begin(), converter->Header().end()), header);
}

// These are for other players, and Windows would show them like the rest of the text.
TEST(Subtitles, HaveNoInstructionsInTheirText)
{
    auto converter = ConverterFor(AV_CODEC_ID_SUBRIP);
    EXPECT_EQ(TextOf(converter.Convert(MakePacket("{\\an8}Up <i>there</i>"))), "Up <i>there</i>");
    EXPECT_EQ(TextOf(converter.Convert(MakePacket("One{\\i1} two{\\i0}\nthree"))), "One two\nthree");
    EXPECT_EQ(TextOf(converter.Convert(MakePacket("{He sighs}"))), "{He sighs}");
    EXPECT_EQ(TextOf(converter.Convert(MakePacket("Half {\\an8"))), "Half {\\an8");
    EXPECT_FALSE(converter.Convert(MakePacket("{\\an8}")));
    EXPECT_FALSE(converter.Convert(MakePacket(" \r\n")));
}

// A text of an MP4 file: its length, the characters, and a list of those that look different.
std::vector<uint8_t> QuickTimeText(std::string_view text, const std::vector<std::array<uint8_t, 3>>& styles)
{
    std::vector<uint8_t> sample{static_cast<uint8_t>(text.size() >> 8), static_cast<uint8_t>(text.size())};
    sample.insert(sample.end(), text.begin(), text.end());
    if (!styles.empty())
    {
        const auto count = static_cast<uint8_t>(styles.size());
        sample.insert(sample.end(), {0, 0, 0, static_cast<uint8_t>(10 + 12 * count), 's', 't', 'y', 'l', 0, count});
        for (const auto& [start, end, face] : styles)
        {
            sample.insert(sample.end(), {0, start, 0, end, 0, 1, face, 18, 255, 255, 255, 255});
        }
    }
    return sample;
}

TEST(Subtitles, KeepTheStylesOfQuickTime)
{
    auto converter = ConverterFor(AV_CODEC_ID_MOV_TEXT);
    const auto convert = [&](std::string_view text, const std::vector<std::array<uint8_t, 3>>& styles = {}) {
        return TextOf(converter.Convert(MakePacket(QuickTimeText(text, styles))));
    };
    constexpr uint8_t kBold = 1;
    constexpr uint8_t kItalic = 2;
    constexpr uint8_t kUnderlined = 4;
    EXPECT_EQ(convert("Hello"), "Hello");
    EXPECT_EQ(convert(""), "(nothing)"); // a pause
    EXPECT_EQ(convert("One\rtwo"), "One\ntwo");
    EXPECT_EQ(convert("1 < 2 & 3 > 2"), "1 &lt; 2 &amp; 3 &gt; 2");
    EXPECT_EQ(convert("One two", {{4, 7, kItalic}}), "One <i>two</i>");
    EXPECT_EQ(convert("One two three", {{0, 3, kBold}, {4, 7, kBold | kItalic}, {7, 13, kUnderlined}}),
              "<b>One</b> <b><i>two</i></b><u> three</u>");
    // The places are counted in characters, and this one has two bytes.
    EXPECT_EQ(convert("\xc3\xa8 cos\xc3\xac", {{2, 6, kItalic}}), "\xc3\xa8 <i>cos\xc3\xac</i>");
    // UTF-16, in both orders
    EXPECT_EQ(convert(std::string_view("\xfe\xff\x00H\x00\xe8", 6)), "H\xc3\xa8");
    EXPECT_EQ(convert(std::string_view("\xff\xfeH\x00\xe8\x00", 6)), "H\xc3\xa8");
    // The colour of the letters is nothing to stop at.
    EXPECT_EQ(convert("Red", {{0, 3, 0}}), "Red");
}

TEST(Subtitles, MayEndAnywhere)
{
    const std::vector<uint8_t> text = QuickTimeText("One two three", {{0, 3, 1}, {4, 7, 3}});
    for (size_t length = 0; length <= text.size(); ++length)
    {
        auto converter = ConverterFor(AV_CODEC_ID_MOV_TEXT);
        converter.Convert(MakePacket(std::span(text).first(length)));
    }
    const std::vector<uint8_t> picture{0x16, 0, 2, 1, 1, 0x80, 0, 0};
    for (size_t length = 0; length <= picture.size(); ++length)
    {
        auto converter = ConverterFor(AV_CODEC_ID_HDMV_PGS_SUBTITLE);
        const auto complete = converter.Convert(MakePacket(std::span(picture).first(length)));
        EXPECT_EQ(complete != nullptr, length == picture.size()) << length;
    }
}

// On a disc every part of a picture is a packet. In Matroska files they are together already.
TEST(Subtitles, ArePutTogether)
{
    const std::vector<uint8_t> parts[] = {{0x16, 0, 3, 7, 8, 9}, {0x15, 0, 0}, {0x80, 0, 0}};
    std::vector<uint8_t> whole;
    auto converter = ConverterFor(AV_CODEC_ID_HDMV_PGS_SUBTITLE);
    for (int round = 0; round < 2; ++round)
    {
        whole.clear();
        int64_t time = 100 * round;
        for (const auto& part : parts)
        {
            whole.insert(whole.end(), part.begin(), part.end());
            const lc::PacketPtr packet = converter.Convert(MakePacket(part, time++));
            ASSERT_EQ(packet != nullptr, part[0] == 0x80);
            if (packet)
            {
                EXPECT_EQ(packet->pts, 100 * round);
                EXPECT_EQ(std::vector<uint8_t>(packet->data, packet->data + packet->size), whole);
            }
        }
    }
    EXPECT_FALSE(converter.Convert(MakePacket(parts[0])));
    converter.Flush(); // because of a jump
    const lc::PacketPtr packet = converter.Convert(MakePacket(whole, 5));
    ASSERT_TRUE(packet);
    EXPECT_EQ(packet->pts, 5);
    EXPECT_EQ(static_cast<size_t>(packet->size), whole.size());
}

// --- Finding them in files -------------------------------------------------------------------------------------------

TEST(Demuxer, DescribesTheSubtitles)
{
    const auto demuxer = OpenDemuxer("subtitles.mkv");
    EXPECT_EQ(demuxer->Streams().size(), 1u);
    const auto& subtitles = demuxer->Subtitles();
    ASSERT_EQ(subtitles.size(), 5u);
    const std::pair<lc::SubtitleFormat, const wchar_t*> expected[] = {
        {lc::SubtitleFormat::Srt, L"it"}, {lc::SubtitleFormat::Ssa, L"en"},  {lc::SubtitleFormat::Srt, L"de"},
        {lc::SubtitleFormat::Pgs, L"fr"}, {lc::SubtitleFormat::VobSub, L""},
    };
    for (size_t i = 0; i < subtitles.size(); ++i)
    {
        EXPECT_EQ(subtitles[i].format, expected[i].first) << i;
        EXPECT_EQ(subtitles[i].language, expected[i].second) << i;
        EXPECT_EQ(subtitles[i].title, i == 1 ? L"For everybody" : L"") << i;
        EXPECT_EQ(subtitles[i].header.empty(), i != 1 && i != 4) << i;
    }
}

TEST(Demuxer, ReadsSubtitlesWhenAsked)
{
    for (const bool areWanted : {false, true})
    {
        const auto demuxer = OpenDemuxer("subtitles.mkv");
        demuxer->Select(0, true);
        demuxer->Select(1, areWanted);
        int pictures = 0;
        std::vector<std::string> texts;
        while (const auto unit = demuxer->Read())
        {
            pictures += unit->stream == 0;
            if (unit->stream == 1)
            {
                texts.push_back(TextOf(unit->packet));
            }
            EXPECT_LE(unit->stream, 1u);
        }
        EXPECT_EQ(pictures, 30);
        EXPECT_EQ(texts, areWanted ? (std::vector<std::string>{"<i>Prima</i> riga", "Seconda riga:\nperch\xc3\xa9 no?"})
                                   : std::vector<std::string>());
    }
}

// The second subtitle is seen from 1.4 to 2.6 seconds, and the pictures start again at 2.0.
TEST(Demuxer, FindsWhatIsSeenAfterAJump)
{
    constexpr size_t kFirstSubtitles = 1;
    for (const bool isWatched : {false, true})
    {
        const auto demuxer = OpenDemuxer("subtitles.mkv");
        demuxer->Select(0, true);
        demuxer->Select(kFirstSubtitles, true);
        const std::array<size_t, 1> watched{kFirstSubtitles};
        demuxer->Seek(kSecond * 23 / 10, isWatched ? std::span<const size_t>(watched) : std::span<const size_t>());
        std::vector<int64_t> subtitles;
        std::vector<int64_t> pictures;
        while (const auto unit = demuxer->Read())
        {
            (unit->stream == 0 ? pictures : subtitles).push_back(unit->packet->pts);
        }
        EXPECT_EQ(subtitles, isWatched ? std::vector<int64_t>{kSecond * 14 / 10} : std::vector<int64_t>());
        ASSERT_FALSE(pictures.empty());
        EXPECT_EQ(pictures.front(), 2 * kSecond);
        EXPECT_EQ(pictures.size(), 10u);
    }
}

// --- Seeing them -----------------------------------------------------------------------------------------------------

class AppPlayer : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!HasAppPlayer())
        {
            GTEST_SKIP() << "this computer has no MediaPlayer";
        }
    }

    // On a busy computer, Windows shows no subtitles at all in one of some hundred films, also with its own source.
    static AppPlayback PlayWithSubtitles(const std::string& name, const AppPlaybackOptions& options, size_t expected)
    {
        AppPlayback playback;
        for (int i = 0; i < 3 && playback.subtitles.size() < expected; ++i)
        {
            playback = PlayInApp(MediaPath(name), options);
        }
        return playback;
    }
};

// Many programs only play the sound, or give the player a place for the pictures later.
TEST_F(AppPlayer, PlaysWithoutAPlaceForThePictures)
{
    for (const auto& [name, ourSource] : {std::pair("hevc-main.mp4", false), std::pair("av1-main10.mp4", false),
                                          std::pair("ffv1.mkv", true), std::pair("h264-422-10.ts", true)})
    {
        const AppPlaybackOptions options{.ourSource = ourSource, .showsPictures = false};
        EXPECT_HRESULT_SUCCEEDED(PlayInApp(MediaPath(name), options).result) << name;
    }
}

TEST_F(AppPlayer, ShowsSubtitles)
{
    if (!lc::SubtitleFeed::IsSupported())
    {
        GTEST_SKIP() << "this version of Windows cannot do that";
    }
    const AppPlayback playback = PlayWithSubtitles("subtitles.mkv", {.ourSource = true, .tracks = 5}, 10);
    EXPECT_HRESULT_SUCCEEDED(playback.result);
    ASSERT_EQ(playback.languages.size(), 5u);
    const std::map<std::wstring, std::array<const wchar_t*, 2>> expected = {
        {L"it", {L"Prima riga", L"Seconda riga:\nperch\u00e9 no?"}},
        {L"en", {L"First line", L"Second line"}},
        {L"de", {L"Erste Zeile", L"Zweite Zeile"}},
        {L"fr", {L"", L""}}, // pictures
        {L"", {L"", L""}},
    };
    for (size_t track = 0; track < playback.languages.size(); ++track)
    {
        const std::wstring& language = playback.languages[track];
        SCOPED_TRACE(std::filesystem::path(language).string());
        ASSERT_TRUE(expected.contains(language));
        std::vector<SeenSubtitle> seen;
        std::ranges::copy_if(playback.subtitles, std::back_inserter(seen),
                             [&](const SeenSubtitle& subtitle) { return subtitle.track == track; });
        ASSERT_EQ(seen.size(), 2u);
        for (size_t i = 0; i < seen.size(); ++i)
        {
            EXPECT_EQ(seen[i].text, expected.at(language)[i]);
            EXPECT_NEAR(seen[i].start, i == 0 ? 0.5 : 1.4, 0.001);
        }
    }
}

// There, every part of a picture is on its own.
TEST_F(AppPlayer, ShowsSubtitlesOfBluRayDiscs)
{
    if (!lc::SubtitleFeed::IsSupported())
    {
        GTEST_SKIP() << "this version of Windows cannot do that";
    }
    const AppPlayback playback = PlayWithSubtitles("subtitles.m2ts", {.ourSource = true, .tracks = 1}, 2);
    EXPECT_HRESULT_SUCCEEDED(playback.result);
    EXPECT_EQ(playback.languages.size(), 1u);
    ASSERT_EQ(playback.subtitles.size(), 2u);
    EXPECT_NEAR(playback.subtitles[0].start, 0.5, 0.001);
    EXPECT_NEAR(playback.subtitles[1].start, 1.4, 0.001);
}

TEST_F(AppPlayer, ShowsSubtitlesAfterAJump)
{
    if (!lc::SubtitleFeed::IsSupported())
    {
        GTEST_SKIP() << "this version of Windows cannot do that";
    }
    // Forward to where the second subtitle has been on the screen for a while, and back to before the first one.
    const auto expectAfter = [](double from, double to, const std::vector<std::wstring>& expected) {
        std::vector<std::wstring> texts;
        const AppPlaybackOptions options{.ourSource = true, .tracks = 1, .jump = std::pair(from, to)};
        const AppPlayback playback = PlayWithSubtitles("subtitles.mp4", options, expected.size());
        for (const SeenSubtitle& subtitle : playback.subtitles)
        {
            texts.push_back(subtitle.text.substr(0, subtitle.text.find(L' ')));
        }
        EXPECT_EQ(texts, expected);
    };
    expectAfter(0.7, 2.3, {L"Prima", L"Seconda"});
    expectAfter(1.6, 0.2, {L"Prima", L"Seconda", L"Prima", L"Seconda"});
}

} // namespace
} // namespace lctest
