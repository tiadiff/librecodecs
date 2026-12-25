// Subtitles: how they are described, brought into a form that Windows knows, and seen in an app.

#include "pch.h"

#include "common/input_stream.h"
#include "source/demuxer.h"
#include "source/language.h"
#include "subtitles/disc_pictures.h"
#include "support/app_player.h"
#include "support/media.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <map>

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

std::vector<uint8_t> ContentOf(const AVPacket& packet)
{
    return {packet.data, packet.data + packet.size};
}

std::string TextOf(const AVPacket& packet)
{
    return {reinterpret_cast<const char*>(packet.data), static_cast<size_t>(packet.size)};
}

std::string TextOf(const std::vector<lc::PacketPtr>& packets)
{
    return packets.empty() ? "(nothing)" : TextOf(*packets[0]);
}

// What would become of a stream in a file.
std::vector<lc::SubtitleLanguage> LanguagesOf(AVCodecID codec, std::span<const uint8_t> header = {},
                                              const char* language = nullptr, SIZE film = {1920, 1080})
{
    const std::unique_ptr<AVFormatContext, lc::FreeDirectly<avformat_free_context>> file(avformat_alloc_context());
    AVStream* stream = avformat_new_stream(file.get(), nullptr);
    THROW_IF_NULL_ALLOC(stream);
    stream->codecpar->codec_type = AVMEDIA_TYPE_SUBTITLE;
    stream->codecpar->codec_id = codec;
    if (!header.empty())
    {
        stream->codecpar->extradata = static_cast<uint8_t*>(av_mallocz(header.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        THROW_IF_NULL_ALLOC(stream->codecpar->extradata);
        stream->codecpar->extradata_size = static_cast<int>(header.size());
        std::ranges::copy(header, stream->codecpar->extradata);
    }
    av_dict_set(&stream->metadata, "language", language, 0);
    return lc::ReadLanguages(*stream, film);
}

std::unique_ptr<lc::SubtitleConverter> ConverterFor(AVCodecID codec, std::span<const uint8_t> header = {})
{
    return std::move(LanguagesOf(codec, header).at(0).converter);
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
        {L"ita", L"it"},      {L"ger", L"de"},  {L"deu", L"de"},  {L"zho", L"zh"},  {L"aar", L"aa"},
        {L"zul", L"zu"},      {L"fil", L"fil"}, {L"mul", L"mul"}, {L"it", L"it"},   {L"und", L""},
        {L"pt-BR", L"pt-BR"}, {L"", L""},       {L"ITA", L"it"},  {L"Oth", L"oth"},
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
        {AV_CODEC_ID_DVB_SUBTITLE, lc::SubtitleFormat::Pgs},
        {AV_CODEC_ID_DVB_TELETEXT, std::nullopt},            // without a page that has some
        {AV_CODEC_ID_DVD_SUBTITLE, lc::SubtitleFormat::Pgs}, // without its colours
        {AV_CODEC_ID_ARIB_CAPTION, std::nullopt},
    };
    for (const auto& [codec, format] : formats)
    {
        const auto languages = LanguagesOf(codec);
        EXPECT_EQ(languages.empty() ? std::nullopt : std::optional(languages[0].converter->Format()), format)
            << avcodec_get_name(codec);
        EXPECT_LE(languages.size(), 1u);
    }
    constexpr std::string_view kHeader = "size: 720x576\npalette: 000000, ffffff\n";
    const std::vector<uint8_t> header(kHeader.begin(), kHeader.end());
    const auto converter = ConverterFor(AV_CODEC_ID_DVD_SUBTITLE, header);
    EXPECT_EQ(converter->Format(), lc::SubtitleFormat::VobSub);
    EXPECT_EQ(converter->Header(), header);
}

// These are for other players, and Windows would show them like the rest of the text.
// The names of the languages are those of the computer.
TEST(Language, NamesTracks)
{
    const auto names = [](const std::vector<lc::TrackInfo>& tracks) { return lc::NamesOf(tracks); };
    using Names = std::vector<std::wstring>;
    const std::wstring italian = names({{.language = L"it"}}).at(0);
    const std::wstring english = names({{.language = L"en"}}).at(0);
    EXPECT_GT(italian.size(), 2u);
    EXPECT_NE(italian, english);
    EXPECT_EQ(
        names({{.language = L"it"}, {.language = L"en"}, {.language = L"it"}, {.language = L"it", .note = L"777"}}),
        (Names{italian + L" 1", english, italian + L" 2", italian + L" (777)"}));
    EXPECT_EQ(names({{.language = L"it", .title = L"Commento", .note = L"AD"}, {.language = L"it"}, {.note = L"AD"}}),
              (Names{L"Commento", italian, L"AD"}));

    // A title that says nothing about the language
    EXPECT_EQ(names({{.language = L"it", .title = L"5.1"}, {.language = L"en", .title = L"5.1"}}),
              (Names{L"5.1 (" + italian + L')', L"5.1 (" + english + L')'}));
    EXPECT_EQ(names({{.language = L"it", .title = L"5.1"}, {.language = L"it", .title = L"5.1"}, {.title = L"5.1"}}),
              (Names{L"5.1 (" + italian + L") 1", L"5.1 (" + italian + L") 2", L"5.1"}));

    EXPECT_EQ(names({{}, {}}), (Names{L"", L""})) << "nothing is known";
    EXPECT_EQ(names({{.language = L"qaa"}}), Names{L"qaa"}) << "Windows does not know this one";
}

TEST(Language, KnowsWhatTheUserUnderstands)
{
    const std::vector<std::wstring> languages = lc::PreferredLanguages();
    ASSERT_FALSE(languages.empty());
    for (const std::wstring& language : languages)
    {
        EXPECT_GE(language.size(), 2u);
        EXPECT_EQ(language.find(L'-'), std::wstring::npos);
    }
}

// Otherwise the media player of Windows 11 shows an empty line for them.
TEST(Subtitles, AlwaysHaveANumber)
{
    const std::vector<lc::SubtitleTrack> tracks{{}, {.note = L"777"}, {}};
    EXPECT_EQ(lc::LabelsOf(tracks), (std::vector<std::wstring>{L"1", L"777", L"2"}));
    EXPECT_EQ(lc::LabelsOf(std::span(tracks).first(1)), std::vector<std::wstring>{L"1"});
}

TEST(Subtitles, HaveNoInstructionsInTheirText)
{
    auto converter = ConverterFor(AV_CODEC_ID_SUBRIP);
    EXPECT_EQ(TextOf(converter->Convert(*MakePacket("{\\an8}Up <i>there</i>"))), "Up <i>there</i>");
    EXPECT_EQ(TextOf(converter->Convert(*MakePacket("One{\\i1} two{\\i0}\nthree"))), "One two\nthree");
    EXPECT_EQ(TextOf(converter->Convert(*MakePacket("{He sighs}"))), "{He sighs}");
    EXPECT_EQ(TextOf(converter->Convert(*MakePacket("Half {\\an8"))), "Half {\\an8");
    EXPECT_TRUE(converter->Convert(*MakePacket("{\\an8}")).empty());
    EXPECT_TRUE(converter->Convert(*MakePacket(" \r\n")).empty());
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
        return TextOf(converter->Convert(*MakePacket(QuickTimeText(text, styles))));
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
        converter->Convert(*MakePacket(std::span(text).first(length)));
    }
    const std::vector<uint8_t> picture{0x16, 0, 2, 1, 1, 0x80, 0, 0};
    for (size_t length = 0; length <= picture.size(); ++length)
    {
        auto converter = ConverterFor(AV_CODEC_ID_HDMV_PGS_SUBTITLE);
        const auto complete = converter->Convert(*MakePacket(std::span(picture).first(length)));
        EXPECT_EQ(complete.size(), length == picture.size() ? 1u : 0u) << length;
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
            const auto packets = converter->Convert(*MakePacket(part, time++));
            ASSERT_EQ(packets.size(), part[0] == 0x80 ? 1u : 0u);
            if (!packets.empty())
            {
                EXPECT_EQ(packets[0]->pts, 100 * round);
                EXPECT_EQ(ContentOf(*packets[0]), whole);
            }
        }
    }
    EXPECT_TRUE(converter->Convert(*MakePacket(parts[0])).empty());
    converter->Flush(); // because of a jump
    const auto packets = converter->Convert(*MakePacket(whole, 5));
    ASSERT_EQ(packets.size(), 1u);
    EXPECT_EQ(packets[0]->pts, 5);
    EXPECT_EQ(ContentOf(*packets[0]), whole);
}

// --- Pictures --------------------------------------------------------------------------------------------------------

// A picture for a Blu-ray Disc, with the colours that Windows shows.
struct DiscPicture
{
    SIZE screen{};
    POINT place{};
    SIZE size{};
    std::vector<uint32_t> pixels;
};

int Number(std::span<const uint8_t> data, size_t place, int bytes = 2)
{
    int number = 0;
    for (int i = 0; i < bytes; ++i)
    {
        number = number << 8 | data[place + i];
    }
    return number;
}

// Windows expects the matrix for SD, and mixes up red and blue.
uint32_t ColorInWindows(std::span<const uint8_t> color)
{
    const double luma = (color[0] - 16) / 219.0;
    const double first = luma + 1.402 * (color[1] - 128) / 224.0;
    const double last = luma + 1.772 * (color[2] - 128) / 224.0;
    const double green = (luma - 0.299 * first - 0.114 * last) / 0.587;
    const auto toByte = [](double value) { return static_cast<uint32_t>(std::clamp(value, 0.0, 1.0) * 255 + 0.5); };
    return static_cast<uint32_t>(color[3]) << 24 | toByte(last) << 16 | toByte(green) << 8 | toByte(first);
}

DiscPicture ReadDiscPicture(std::span<const uint8_t> data)
{
    DiscPicture picture;
    std::array<uint32_t, 256> colors{};
    std::vector<uint8_t> runs;
    while (data.size() >= 3)
    {
        const uint8_t kind = data[0];
        const auto part = data.subspan(3, static_cast<size_t>(Number(data, 1)));
        data = data.subspan(3 + part.size());
        switch (kind)
        {
        case 0x16:
            picture.screen = {Number(part, 0), Number(part, 2)};
            picture.place = {Number(part, 15), Number(part, 17)};
            break;
        case 0x14:
            for (size_t i = 2; i + 5 <= part.size(); i += 5)
            {
                colors[part[i]] = ColorInWindows(part.subspan(i + 1, 4));
            }
            break;
        case 0x15:
        {
            const bool isFirst = (part[3] & 0x80) != 0;
            if (isFirst)
            {
                picture.size = {Number(part, 7), Number(part, 9)};
            }
            const auto content = part.subspan(isFirst ? 11 : 4);
            runs.insert(runs.end(), content.begin(), content.end());
            break;
        }
        default:
            break;
        }
    }
    for (size_t i = 0; i < runs.size();)
    {
        uint8_t color = runs[i++];
        size_t length = 1;
        if (color == 0)
        {
            const uint8_t flags = runs.at(i++);
            length = flags & 0x3f;
            length = (flags & 0x40) != 0 ? length << 8 | runs.at(i++) : length;
            color = (flags & 0x80) != 0 ? runs.at(i++) : uint8_t{0};
        }
        picture.pixels.insert(picture.pixels.end(), length, colors[color]);
    }
    return picture;
}

// How different two colours are, in the component where they differ most.
int Difference(uint32_t first, uint32_t second)
{
    int most = 0;
    for (int shift = 0; shift < 32; shift += 8)
    {
        most = std::max(most,
                        std::abs(static_cast<int>(first >> shift & 0xff) - static_cast<int>(second >> shift & 0xff)));
    }
    return most;
}

constexpr uint32_t kWhite = 0xffffffff;
constexpr uint32_t kYellow = 0xffffff00;

TEST(DiscPictures, HaveRunsOfEveryLength)
{
    lc::Overlay overlay{.screen = {1920, 1080}, .place = {7, 300}, .size = {900, 100}};
    overlay.colors = {0xffff0000, 0x8000ff00, 0xff0000ff, 0xff123456};
    std::vector<uint32_t> expected;
    size_t length = 1;
    for (uint8_t color = 0; expected.size() < 90'000; color = (color + 1) % 5, length = length * 3 / 2 + 1)
    {
        length = length > 1200 ? 1 : length;
        const size_t count = std::min(length, 90'000 - expected.size());
        overlay.pixels.insert(overlay.pixels.end(), count, color);
        expected.insert(expected.end(), count, color == 0 ? 0 : overlay.colors[color - 1]);
    }
    const DiscPicture picture = ReadDiscPicture(lc::WriteDiscPicture(overlay, 3));
    EXPECT_EQ(picture.screen.cx, 1920);
    EXPECT_EQ(picture.screen.cy, 1080);
    EXPECT_EQ(picture.place.x, 7);
    EXPECT_EQ(picture.place.y, 300);
    EXPECT_EQ(picture.size.cx, 900);
    EXPECT_EQ(picture.size.cy, 100);
    ASSERT_EQ(picture.pixels.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        ASSERT_LE(Difference(picture.pixels[i], expected[i]), 2) << i;
    }
}

// This is too large for a part of a picture.
TEST(DiscPictures, MayBeLarge)
{
    lc::Overlay overlay{.screen = {720, 576}, .size = {720, 500}, .colors = {0xffffffff, 0xff000000}};
    for (int i = 0; i < 720 * 500; ++i)
    {
        overlay.pixels.push_back(static_cast<uint8_t>(1 + i % 2));
    }
    const std::vector<uint8_t> data = lc::WriteDiscPicture(overlay, 0);
    EXPECT_GT(data.size(), 5u * 65'000);
    const DiscPicture picture = ReadDiscPicture(data);
    ASSERT_EQ(picture.pixels.size(), overlay.pixels.size());
    EXPECT_EQ(picture.pixels[1000], 0xffffffff);
    EXPECT_EQ(picture.pixels[1001], 0xff000000);
}

// The packets of subtitles in a file, from one of its tracks.
std::vector<lc::PacketPtr> ReadSubtitles(const std::string& name, size_t track)
{
    const auto demuxer = OpenDemuxer(name);
    const size_t stream = demuxer->Streams().size() + track;
    demuxer->Select(stream, true);
    std::vector<lc::PacketPtr> packets;
    while (auto unit = demuxer->Read())
    {
        packets.push_back(std::move(unit->packet));
    }
    return packets;
}

// The same rectangles, a white and a yellow one, come from a disc and from a broadcast.
TEST(DiscPictures, HaveTheRightColors)
{
    const std::pair<const char*, size_t> tracks[] = {{"subtitles.m2ts", 0}, {"subtitles.mkv", 3}, {"broadcast.ts", 2}};
    for (const auto& [name, track] : tracks)
    {
        SCOPED_TRACE(name);
        const std::vector<lc::PacketPtr> packets = ReadSubtitles(name, track);
        ASSERT_EQ(packets.size(), 2u);
        for (const bool isSecond : {false, true})
        {
            const DiscPicture picture = ReadDiscPicture(ContentOf(*packets[isSecond]));
            EXPECT_EQ(picture.screen.cx, 1920);
            EXPECT_EQ(picture.screen.cy, 1080);
            ASSERT_EQ(picture.pixels.size(), size_t{1} * picture.size.cx * picture.size.cy);
            const LONG width = isSecond ? 600 : 200;
            EXPECT_EQ(picture.place.x + picture.size.cx / 2, 960);
            EXPECT_EQ(picture.place.y, 920);
            EXPECT_EQ(picture.size.cy, 80);
            const auto isVisible = [](uint32_t color) { return color >> 24 != 0; };
            EXPECT_EQ(std::ranges::count_if(picture.pixels, isVisible), width * 80);
            const uint32_t middle = picture.pixels[size_t{40} * picture.size.cx + picture.size.cx / 2];
            EXPECT_LE(Difference(middle, isSecond ? kYellow : kWhite), 6) << std::hex << middle;
        }
    }
}

// The colours of a DVD are in another file. Without it, letters still have to be different from what is around them.
TEST(DvdPictures, CanBeSeenWithoutTheirColors)
{
    const auto demuxer = OpenDemuxer("subtitles.mkv");
    demuxer->Select(5, true);
    const std::optional<lc::Demuxer::Unit> unit = demuxer->Read();
    ASSERT_TRUE(unit);
    const auto converter = ConverterFor(AV_CODEC_ID_DVD_SUBTITLE);
    const auto pictures = converter->Convert(*unit->packet);
    ASSERT_EQ(pictures.size(), 1u);
    const DiscPicture picture = ReadDiscPicture(ContentOf(*pictures[0]));
    EXPECT_EQ(picture.screen.cx, 1920); // the size of the film
    EXPECT_GE(picture.size.cx, 200);
    const uint32_t middle =
        picture.pixels.at(size_t{1} * (picture.size.cy / 2) * picture.size.cx + picture.size.cx / 2);
    EXPECT_LE(Difference(middle, kWhite), 1) << std::hex << middle;
}

// A picture for a DVD. Every point has the number of its colour, and 0 is transparent.
std::vector<uint8_t> WriteDvdPicture(const std::vector<std::string>& rows)
{
    std::vector<uint8_t> data(4); // the size, and where the instructions are
    const auto add = [&](size_t number) {
        data.push_back(static_cast<uint8_t>(number >> 8));
        data.push_back(static_cast<uint8_t>(number));
    };
    std::array<size_t, 2> fields{}; // the even rows, and then the odd ones
    for (size_t field = 0; field < fields.size(); ++field)
    {
        fields[field] = data.size();
        for (size_t i = field; i < rows.size(); i += 2)
        {
            // Points of the same colour are a number with one to four hexadecimal digits: the more, the longer.
            const std::string& row = rows[i];
            std::string digits;
            for (size_t start = 0; start < row.size();)
            {
                const size_t length = std::min(row.find_first_not_of(row[start], start), row.size()) - start;
                char number[8];
                sprintf_s(number, "%0*x",
                          length < 4    ? 1
                          : length < 16 ? 2
                          : length < 64 ? 3
                                        : 4,
                          static_cast<unsigned>(length << 2 | (row[start] - '0')));
                digits += number;
                start += length;
            }
            digits += digits.size() % 2 != 0 ? "0" : "";
            for (size_t k = 0; k < digits.size(); k += 2)
            {
                data.push_back(static_cast<uint8_t>(std::stoi(digits.substr(k, 2), nullptr, 16)));
            }
        }
    }
    const size_t instructions = data.size();
    add(0);                                  // the time
    add(instructions);                       // the last ones refer to themselves
    const auto addPlace = [&](size_t last) { // from 0 on, with 12 bits for each number
        data.push_back(0);
        add(last);
    };
    const uint8_t colors[] = {0x01, 0x03, 0x32, 0x10, 0x04, 0xff, 0xf0}; // seen from now on, numbers, opacity
    data.insert(data.end(), std::begin(colors), std::end(colors));
    data.push_back(0x05);
    addPlace(rows[0].size() - 1);
    addPlace(rows.size() - 1);
    data.push_back(0x06);
    add(fields[0]);
    add(fields[1]);
    data.push_back(0xff);
    const size_t size = data.size();
    data[0] = static_cast<uint8_t>(size >> 8);
    data[1] = static_cast<uint8_t>(size);
    data[2] = static_cast<uint8_t>(instructions >> 8);
    data[3] = static_cast<uint8_t>(instructions);
    return data;
}

// Nobody knows which colours the letters have, but they can be read when they are bright and their outline is dark.
TEST(DvdPictures, HaveADarkOutline)
{
    for (const auto& [outline, middle, inside] : {std::tuple('2', '3', '1'), std::tuple('1', '2', '3')})
    {
        std::vector<std::string> rows(20, std::string(100, '0'));
        for (const auto& [margin, color] :
             {std::pair(size_t{1}, outline), std::pair(size_t{3}, middle), std::pair(size_t{4}, inside)})
        {
            for (size_t i = margin; i < rows.size() - margin; ++i)
            {
                rows[i].replace(margin, rows[i].size() - 2 * margin, rows[i].size() - 2 * margin, color);
            }
        }
        const auto converter = ConverterFor(AV_CODEC_ID_DVD_SUBTITLE);
        const auto pictures = converter->Convert(*MakePacket(WriteDvdPicture(rows)));
        ASSERT_EQ(pictures.size(), 1u);
        const DiscPicture picture = ReadDiscPicture(ContentOf(*pictures[0]));
        ASSERT_EQ(picture.size.cx, 98);
        ASSERT_EQ(picture.size.cy, 18);
        const auto at = [&](size_t x, size_t y) { return picture.pixels.at(y * 98 + x); };
        EXPECT_LE(Difference(at(0, 0), 0xff000000), 1) << std::hex << at(0, 0);
        EXPECT_LE(Difference(at(2, 2), 0xff7f7f7f), 1) << std::hex << at(2, 2);
        EXPECT_LE(Difference(at(50, 9), kWhite), 1) << std::hex << at(50, 9);
    }
}

// Whatever the resolution of the film is.
TEST(DvdPictures, HaveTheirPlaceOnAWholeScreen)
{
    const auto screenFor = [](SIZE film) {
        const auto converter = std::move(LanguagesOf(AV_CODEC_ID_DVD_SUBTITLE, {}, nullptr, film).at(0).converter);
        const auto pictures = converter->Convert(*MakePacket(WriteDvdPicture({"0110", "0110"})));
        const SIZE screen = ReadDiscPicture(ContentOf(*pictures.at(0))).screen;
        return std::pair(screen.cx, screen.cy);
    };
    EXPECT_EQ(screenFor({720, 576}), std::pair(720L, 576L));
    EXPECT_EQ(screenFor({352, 288}), std::pair(720L, 576L));
    EXPECT_EQ(screenFor({704, 480}), std::pair(720L, 480L));
    EXPECT_EQ(screenFor({352, 240}), std::pair(720L, 480L));
    EXPECT_EQ(screenFor({1920, 1080}), std::pair(1920L, 1080L));
}

// Nobody should miss a film because of them.
TEST(Subtitles, MayBeDescribedWrongly)
{
    constexpr std::string_view kSize = "size: 99999x99999\n";
    EXPECT_TRUE(
        LanguagesOf(AV_CODEC_ID_DVD_SUBTITLE, std::span(reinterpret_cast<const uint8_t*>(kSize.data()), kSize.size()))
            .empty());
    const std::vector<uint8_t> tooMany(size_t{65} * 5);
    EXPECT_EQ(LanguagesOf(AV_CODEC_ID_DVB_SUBTITLE, tooMany).size(), 64u);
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
                texts.push_back(TextOf(*unit->packet));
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
        demuxer->Watch(isWatched ? std::vector<size_t>{kFirstSubtitles} : std::vector<size_t>());
        demuxer->Seek(kSecond * 23 / 10);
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

// What Demuxer::Read() delivers of a track, and the time of the last frame before.
struct Delivered
{
    double start = 0;
    double duration = 0;
    double after = 0;
};

double Seconds(int64_t time)
{
    return static_cast<double>(time) / kSecond;
}

std::vector<Delivered> ReadTrack(lc::Demuxer& demuxer, size_t stream)
{
    std::vector<Delivered> subtitles;
    double last = 0;
    while (const auto unit = demuxer.Read())
    {
        if (unit->stream == stream)
        {
            subtitles.push_back({Seconds(unit->packet->pts), Seconds(unit->packet->duration), last});
        }
        else if (unit->stream < demuxer.Streams().size())
        {
            last = std::max(last, Seconds(unit->packet->dts));
        }
    }
    return subtitles;
}

void SelectEverything(lc::Demuxer& demuxer)
{
    for (size_t i = 0; i < demuxer.Streams().size() + demuxer.Subtitles().size(); ++i)
    {
        demuxer.Select(i, true);
    }
}

// Windows has to know it before they are seen. Most files only say it afterwards.
TEST(Demuxer, KnowsHowLongSubtitlesAreSeen)
{
    struct Case
    {
        const char* name;
        size_t track;
        std::vector<std::pair<double, double>> times; // from one to the other
    };
    const Case cases[] = {
        {"subtitles.m2ts", 0, {{0.5, 1.1}, {1.4, 2.6}}},
        {"subtitles.mkv", 3, {{0.5, 1.1}, {1.4, 2.6}}},
        {"broadcast.ts", 0, {{0.5, 1.1}, {1.4, 1.7}, {1.7, 2.0}, {2.0, 2.6}}},
        {"broadcast.ts", 1, {{0.5, 1.1}, {2.1, 2.6}}},
        {"broadcast.ts", 2, {{0.5, 1.1}, {1.4, 2.6}}},
        {"subtitles.vob", 0, {{6.5, 7.1}, {7.4, 8.6}}},
        {"subtitles.vob", 1, {{6.5, 7.1}, {7.4, 8.6}}},
    };
    for (const Case& each : cases)
    {
        for (const bool isWatched : {false, true})
        {
            SCOPED_TRACE(std::string(each.name) + (isWatched ? ", watched" : ""));
            const auto demuxer = OpenDemuxer(each.name);
            const size_t stream = demuxer->Streams().size() + each.track;
            SelectEverything(*demuxer);
            demuxer->Watch(isWatched ? std::vector<size_t>{stream} : std::vector<size_t>());
            const std::vector<Delivered> subtitles = ReadTrack(*demuxer, stream);
            ASSERT_EQ(subtitles.size(), each.times.size());
            for (size_t i = 0; i < subtitles.size(); ++i)
            {
                const auto& [start, end] = each.times[i];
                EXPECT_NEAR(subtitles[i].start, start, 0.02);
                EXPECT_NEAR(subtitles[i].duration, end - start, 0.02);
                if (isWatched)
                {
                    EXPECT_LE(subtitles[i].after, start + 0.25) << "it is late"; // pictures come before their time
                }
            }
        }
    }
}

// Nobody wants to have half of a film in the memory, only because the name of a place is seen for a while.
TEST(Demuxer, DividesLongSubtitles)
{
    const auto demuxer = OpenDemuxer("long-subtitle.m2ts");
    SelectEverything(*demuxer);
    demuxer->Watch({1});
    const std::vector<Delivered> parts = ReadTrack(*demuxer, 1);
    ASSERT_GE(parts.size(), 3u);
    EXPECT_NEAR(parts.front().start, 0.5, 0.001);
    EXPECT_NEAR(parts.back().start + parts.back().duration, 12.5, 0.001);
    for (size_t i = 1; i < parts.size(); ++i)
    {
        EXPECT_NEAR(parts[i].start, parts[i - 1].start + parts[i - 1].duration, 1e-6);
        EXPECT_LE(parts[i].after, parts[i].start + 0.001);
    }
}

TEST(Demuxer, ShowsWhatIsThereWhenSomebodyBeginsToWatch)
{
    const auto demuxer = OpenDemuxer("subtitles.m2ts");
    SelectEverything(*demuxer);
    while (const auto unit = demuxer->Read())
    {
        if (unit->stream == 0 && unit->packet->dts > kSecond * 18 / 10)
        {
            break;
        }
    }
    demuxer->Watch({1});
    const auto unit = demuxer->Read();
    ASSERT_TRUE(unit);
    EXPECT_EQ(unit->stream, 1u);
    EXPECT_NEAR(Seconds(unit->packet->pts), 1.4, 0.001);
    EXPECT_NEAR(Seconds(unit->packet->duration), 1.2, 0.001);
}

// There are two pictures in every second.
TEST(Demuxer, ReadsAheadForThoseWhoWatch)
{
    const auto demuxer = OpenDemuxer("long-subtitle.m2ts");
    SelectEverything(*demuxer);
    ASSERT_TRUE(demuxer->Read());
    EXPECT_FALSE(demuxer->ReadAhead());
    demuxer->Watch({1});
    int count = 0;
    while (demuxer->ReadAhead())
    {
        ASSERT_LT(++count, 100);
    }
    EXPECT_GE(count, 9);
    EXPECT_LE(count, 13);
    int pictures = 1;
    while (const auto unit = demuxer->Read())
    {
        pictures += unit->stream == 0;
    }
    EXPECT_EQ(pictures, 26);
}

TEST(Demuxer, FindsPagesThatNobodyAnnounces)
{
    for (const auto& [name, languages] : {std::pair("broadcast.ts", std::vector<std::wstring>{L"it", L"en", L"fr"}),
                                          std::pair("teletext.ts", std::vector<std::wstring>{L"it", L"it"})})
    {
        const auto demuxer = OpenDemuxer(name);
        const auto& subtitles = demuxer->Subtitles();
        ASSERT_EQ(subtitles.size(), languages.size());
        EXPECT_EQ(subtitles[0].note, L"777");
        EXPECT_EQ(subtitles[1].note.substr(0, 3), L"778");
        for (size_t i = 0; i < subtitles.size(); ++i)
        {
            EXPECT_EQ(subtitles[i].language, languages[i]);
        }
    }
    // What does not allow to look around is taken at its word.
    const std::vector<uint8_t> file = ReadFile(MediaPath("teletext.ts"));
    const auto stream = ChangeCapabilities(StreamFromMemory(file).get(), MFBYTESTREAM_IS_REMOTE);
    const lc::Demuxer slow(lc::InputStream::Create(stream.get()), L"teletext.ts");
    EXPECT_TRUE(slow.Subtitles().empty());
}

// In the first seconds of this DVD, nobody speaks, and after them comes a long part with nothing in it.
TEST(Demuxer, FindsSubtitlesThatComeLate)
{
    const std::vector<uint8_t> film = ReadSilentDvd("subtitles.vob");
    lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(film).get()), L"film.vob");
    EXPECT_EQ(demuxer.Streams().size(), 1u);
    ASSERT_EQ(demuxer.Subtitles().size(), 2u);
    EXPECT_EQ(lc::LabelsOf(demuxer.Subtitles()), (std::vector<std::wstring>{L"1", L"2"}));
    SelectEverything(demuxer);
    demuxer.Watch({1, 2});
    for (const double start : {0.0, 0.1, 7.3, 0.3}) // close to the beginning, it opens the file once more
    {
        SCOPED_TRACE(start);
        if (start > 0)
        {
            demuxer.Seek(static_cast<int64_t>(start * kSecond));
        }
        std::map<size_t, std::vector<double>> times;
        std::vector<int64_t> pictures;
        while (const auto unit = demuxer.Read())
        {
            if (unit->stream == 0)
            {
                pictures.push_back(unit->packet->dts);
            }
            else if (Seconds(unit->packet->pts) > start)
            {
                times[unit->stream].push_back(std::round(Seconds(unit->packet->pts) * 10) / 10);
            }
        }
        EXPECT_GE(pictures.size(), start < 1 ? 840u : 660u);
        EXPECT_TRUE(std::ranges::is_sorted(pictures));
        const std::vector<double> expected = start < 1 ? std::vector<double>{6.5, 7.4} : std::vector<double>{7.4};
        EXPECT_EQ(times[1], expected);
        EXPECT_EQ(times[2], expected);
    }
}

// The number of units in every track, after the first piece of the sound or of the subtitles has got another number. A
// film may begin with any of its languages.
std::vector<int> CountAfterChange(const std::string& name, uint8_t before, uint8_t after)
{
    constexpr std::array<uint8_t, 4> kPrivateData{0, 0, 1, 0xbd};
    constexpr size_t kHeaderSize = 9; // and then its last byte says how much more there is
    std::vector<uint8_t> file = ReadFile(MediaPath(name));
    const auto packet = std::ranges::search(file, kPrivateData).begin();
    const auto content = packet + static_cast<ptrdiff_t>(kHeaderSize + packet[kHeaderSize - 1]);
    EXPECT_EQ(*content, before);
    *content = after;

    lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), L"film.vob");
    SelectEverything(demuxer);
    std::vector<int> counts(demuxer.Streams().size() + demuxer.Subtitles().size());
    while (const auto unit = demuxer.Read())
    {
        ++counts.at(unit->stream);
    }
    return counts;
}

TEST(Demuxer, KnowsTheOrderOnDvds)
{
    const std::vector<int> sounds = CountAfterChange("dvd-pcm.mpg", 0xa0, 0xa1);
    ASSERT_EQ(sounds.size(), 2u);
    EXPECT_GT(sounds[0], 5);
    EXPECT_EQ(sounds[1], 1);
    const std::vector<int> subtitles = CountAfterChange("subtitles.vob", 0x20, 0x22);
    ASSERT_EQ(subtitles.size(), 4u); // the first ones are the pictures
    EXPECT_EQ(subtitles[1], 1);
    EXPECT_EQ(subtitles[2], 2);
    EXPECT_EQ(subtitles[3], 1);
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
    EXPECT_NEAR(playback.subtitles[0].duration, 0.6, 0.001);
    EXPECT_LE(Difference(playback.subtitles[0].color, kWhite), 3);
    EXPECT_NEAR(playback.subtitles[1].start, 1.4, 0.001);
    EXPECT_NEAR(playback.subtitles[1].duration, 1.2, 0.001);
    EXPECT_LE(Difference(playback.subtitles[1].color, kYellow), 6) << std::hex << playback.subtitles[1].color;
}

TEST_F(AppPlayer, ShowsSubtitlesOfBroadcasts)
{
    if (!lc::SubtitleFeed::IsSupported())
    {
        GTEST_SKIP() << "this version of Windows cannot do that";
    }
    struct Expected
    {
        std::wstring text;
        uint32_t color = kWhite; // of the last letter
    };
    const std::map<std::wstring, std::vector<Expected>> expected = {
        {L"it", {{L"Perché no?\nCosì è bello", kYellow}, {L"Una"}, {L"Una parola"}, {L"Una parola dopo"}}},
        {L"en", {{L"Why not?"}, {L"Word by word"}}},
        {L"fr", {{}, {L"", kYellow}}},
    };
    const AppPlayback playback = PlayWithSubtitles("broadcast.ts", {.ourSource = true, .tracks = 3}, 8);
    EXPECT_HRESULT_SUCCEEDED(playback.result);
    ASSERT_EQ(playback.languages.size(), expected.size());
    for (size_t track = 0; track < playback.languages.size(); ++track)
    {
        const std::wstring& language = playback.languages[track];
        const std::wstring& name = playback.names[track];
        SCOPED_TRACE(std::filesystem::path(language).string());
        ASSERT_TRUE(expected.contains(language));
        EXPECT_GT(name.size(), 3u); // in the language of the computer
        EXPECT_EQ(name.find(L"(777)") != std::wstring::npos, language == L"it");
        EXPECT_EQ(name.find(L"(778 CC)") != std::wstring::npos, language == L"en");
        std::vector<SeenSubtitle> subtitles;
        std::ranges::copy_if(playback.subtitles, std::back_inserter(subtitles),
                             [&](const SeenSubtitle& subtitle) { return subtitle.track == track; });
        ASSERT_EQ(subtitles.size(), expected.at(language).size());
        for (size_t i = 0; i < subtitles.size(); ++i)
        {
            const SeenSubtitle& subtitle = subtitles[i];
            const auto& [text, color] = expected.at(language)[i];
            EXPECT_EQ(subtitle.text, text);
            EXPECT_LT(Difference(subtitle.color, color), 6) << std::hex << subtitle.color;
            EXPECT_NEAR(subtitle.seenAt, subtitle.start, 0.25);
            // Windows ignores outlines, and nobody could read white letters in front of snow.
            EXPECT_EQ(subtitle.background, text.empty() ? 0 : 0xbf000000) << std::hex << subtitle.background;
        }
    }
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
