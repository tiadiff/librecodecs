// Teletext: which text is seen on a page, in which alphabet, where, and when.

#include "pch.h"

#include "subtitles/teletext.h"
#include "subtitles/teletext_characters.h"
#include "subtitles/teletext_converter.h"
#include "support/teletext_writer.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <random>

namespace lctest
{
namespace
{

constexpr int kPage = 0x777;
constexpr int64_t kSecond = lc::kTicksPerSecond;

// Every line with its row, and the number of a colour in front of every part.
std::vector<std::wstring> Describe(const std::vector<lc::TeletextLine>& lines)
{
    std::vector<std::wstring> result;
    for (const lc::TeletextLine& line : lines)
    {
        std::wstring text = std::to_wstring(line.row) + L':';
        for (const lc::TeletextLine::Part& part : line.parts)
        {
            text += L'<' + std::to_wstring(part.color) + L'>' + part.text;
        }
        result.push_back(text);
    }
    return result;
}

std::vector<std::wstring> LinesOf(const TeletextWriter& writer, int firstAlphabet = 0)
{
    lc::TeletextPage page(kPage, firstAlphabet);
    for (const auto& packet : lc::TeletextPage::Split(writer.Data()))
    {
        page.Read(packet);
    }
    return Describe(page.Lines());
}

using Lines = std::vector<std::wstring>;

TEST(Teletext, ShowsWhatIsInBoxes)
{
    TeletextWriter writer;
    writer.Header({}).Row(kPage, 5, "Not for the film").Row(kPage, 18, "  \x0b\x0bOne  two\x0a\x0a hidden");
    writer.Row(kPage, 19, "\x0b\x0b\x03Yellow \x06 blue-green \x07 \x07white");
    // Large letters cover the next row.
    writer.Row(kPage, 20, "\x0d\x0b\x0bLarge")
        .Row(kPage, 21,
             "\x0b\x0b"
             "covered")
        .Row(kPage, 22, "\x0b\x0bSmall");
    // Black on something bright gets the bright colour. A secret stays one, and small pictures are none of our
    // business.
    writer.Row(kPage, 23, "\x0b\x0b\x02\x1d\x04On green \x1c\x01red \x18secret \x07seen \x11!!ABC!!");
    EXPECT_EQ(LinesOf(writer), (Lines{L"18:<7>One two", L"19:<3>Yellow<6> blue-green<7> white", L"20:<7>Large",
                                      L"22:<7>Small", L"23:<2>On green<1> red<7> seen<1> ABC"}));
}

TEST(Teletext, KnowsWhatBelongsToAPage)
{
    constexpr int kOther = 0x778;
    constexpr int kElsewhere = 0x123;
    const auto text = [](const char* words) { return "\x0b\x0b" + std::string(words); };
    for (const bool isSerial : {false, true})
    {
        TeletextWriter writer;
        writer.Header({.isSerial = isSerial}).Row(kPage, 20, text("Ours"));
        writer.Header({.page = kElsewhere, .isSerial = isSerial}).Row(kElsewhere, 20, text("Elsewhere"));
        // In some broadcasts, pages with different first digits are sent at the same time.
        writer.Row(kPage, 21, text("More")).Header({.page = kOther, .isSerial = isSerial});
        writer.Row(kPage, 22, text("Theirs"));
        EXPECT_EQ(LinesOf(writer), (isSerial ? Lines{L"20:<7>Ours"} : Lines{L"20:<7>Ours", L"21:<7>More"}));

        // The page comes again, and only one of its rows is different.
        writer.Header({.erases = false, .isSerial = isSerial}).Row(kPage, 22, text("New"));
        EXPECT_EQ(LinesOf(writer).size(), isSerial ? 2u : 3u);
        writer.Header({.erases = true, .isSerial = isSerial}).Row(kPage, 23, text("Alone"));
        EXPECT_EQ(LinesOf(writer), Lines{L"23:<7>Alone"});
    }
}

TEST(Teletext, KnowsTheAlphabets)
{
    struct Case
    {
        const wchar_t* language;
        int option;
        const char* codes;
        const wchar_t* text;
    };
    const Case cases[] = {
        {L"ita", 3, "Perch@ no? { | } ~ `", L"Perché no? à ò è ì ù"},
        {L"eng", 0, "#5 _1 {", L"£5 #1 ¼"},
        {L"ger", 1, "Gr}~e, @ 5", L"Grüße, § 5"},
        {L"fra", 4, "O] est-ce, ~a?", L"Où est-ce, ça?"},
        {L"spa", 5, "@Ma|ana!", L"¡Mañana!"},
        {L"swe", 2, "{r }ngest", L"är ångest"},
        {L"nor", 2, "v{re p} |ya", L"være på øya"},
        {L"cze", 6, "p_^li~ \\lu[ou@k]", L"příliš žluťoučký"},
        {L"pol", 0, "To b`d`. Nie b_j si`.", L"To będę. Nie bój się."},
        {L"tur", 6, "~@", L"üİ"},
        {L"hrv", 5, "~to |ivot", L"što život"},
        {L"rum", 7, "}`~", L"ățî"},
        {L"rus", 4, "Priwet, mir", L"Привет, мир"},
        {L"ukr", 5, "Ki&w", L"Київ"},
        {L"srp", 5, "^ta?", L"Šta?"},
        {L"gre", 7, "Jakgl]qa", L"Καλημέρα"},
        {L"pol", 7, "#{", L"#{"}, // nobody has used this number yet
    };
    for (const Case& each : cases)
    {
        TeletextWriter writer;
        writer.Header({.option = each.option}).Row(kPage, 20, std::string("\x0b\x0b") + each.codes);
        const Lines lines = LinesOf(writer, lc::FirstAlphabet(each.language));
        ASSERT_EQ(lines.size(), 1u);
        EXPECT_EQ(lines[0], std::wstring(L"20:<7>") + each.text) << std::filesystem::path(each.language).string();
    }
    // Nobody could read these.
    TeletextWriter arabic;
    arabic.Header({.option = 7})
        .Row(kPage, 20,
             "\x0b\x0b"
             "abc");
    EXPECT_TRUE(LinesOf(arabic, lc::FirstAlphabet(L"ara")).empty());
    EXPECT_EQ(lc::FirstAlphabet(L"POL"), lc::FirstAlphabet(L"pol"));
}

// A packet tells the region, for a page or for a hundred of them, and that counts more than the language.
TEST(Teletext, KnowsTheRegion)
{
    constexpr int kForPage = 28;
    constexpr int kForMagazine = 29;
    constexpr int kEasternEurope = 4;
    const auto lines = [](TeletextWriter& writer) {
        return LinesOf(writer.Row(kPage, 20, "\x0b\x0bShta"), lc::FirstAlphabet(L"ita"));
    };
    TeletextWriter page;
    EXPECT_EQ(lines(page.Header({}).Region(kPage, kForPage, kEasternEurope)), Lines{L"20:<7>Схта"});
    // It ends with the page.
    EXPECT_EQ(lines(page.Header({})), Lines{L"20:<7>Shta"});
    TeletextWriter magazine;
    magazine.Region(kPage, kForMagazine, kEasternEurope);
    EXPECT_EQ(lines(magazine.Header({})), Lines{L"20:<7>Схта"});
    EXPECT_EQ(lines(magazine.Header({})), Lines{L"20:<7>Схта"});
}

TEST(Teletext, AddsLetters)
{
    constexpr int kRow = 40; // and the number of the row
    constexpr int kPlace = 0x04;
    constexpr int kSpecial = 0x0f;
    constexpr int kPlain = 0x10; // and from here on with accents
    constexpr int kAcute = kPlain + 2;
    constexpr int kOgonek = kPlain + 14;
    TeletextWriter writer;
    writer.Header({}).Additions(kPage, {{kRow + 20, kPlace, 0},
                                        {2, kAcute, 'S'},
                                        {8, kOgonek, 'E'},
                                        {10, kPlain, '*'},
                                        {11, kSpecial, 0x55}, // a note
                                        {40, kPlace, 0},      // the last row
                                        {4, kSpecial, 0x39}});
    writer.Row(kPage, 20, "\x0b\x0bSMIEJE").Row(kPage, 24, "\x0b\x0bIt s");
    EXPECT_EQ(LinesOf(writer), (Lines{L"20:<7>ŚMIEJEĘ @♪", L"24:<7>It’s"}));

    // The row is sent again without them, so they do not belong to it any more.
    writer.Header({.erases = false}).Row(kPage, 20, "\x0b\x0bSOLO");
    EXPECT_EQ(LinesOf(writer), (Lines{L"20:<7>SOLO", L"24:<7>It’s"}));
}

TEST(Teletext, RepairsSingleMistakes)
{
    constexpr int kSpecial = 0x0f;
    const auto write = [](uint8_t inHeader, uint8_t inAdditions, uint8_t inText) {
        TeletextWriter writer;
        writer.Header({}).Damage(39, inHeader); // in the number of the page
        writer.Additions(kPage, {{60, 0x04, 0}, {2, kSpecial, 0x55}}).Damage(38, inAdditions);
        writer.Row(kPage, 20, "\x0b\x0b La la").Damage(36, inText);
        return LinesOf(writer);
    };
    EXPECT_EQ(write(0, 0, 0), Lines{L"20:<7>♪La la"});
    EXPECT_EQ(write(0x10, 0x10, 0), Lines{L"20:<7>♪La la"});
    EXPECT_EQ(write(0x18, 0, 0), Lines());                // the page is another one, or none
    EXPECT_EQ(write(0, 0x18, 0), Lines{L"20:<7>La la"});  // the place of the additional letter is lost
    EXPECT_EQ(write(0, 0, 0x10), Lines{L"20:<7>♪ a la"}); // nobody knows which letter it was
}

TEST(Teletext, SurvivesDamage)
{
    TeletextWriter writer;
    writer.Region(kPage, 29, 4).Header({}).Additions(kPage, {{60, 0x04, 0}, {2, 0x0f, 0x55}}).Region(kPage, 28, 1);
    writer.Row(kPage, 20, "\x0b\x0b\x0dOne").Row(kPage, 24, "\x0b\x0b\x1dTwo");
    const std::vector<uint8_t>& intact = writer.Data();
    lc::TeletextConverter converter(kPage, "ita");
    const auto convert = [&](std::span<const uint8_t> data) {
        lc::PacketPtr packet = lc::AllocatePacket();
        lc::ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(data.size())));
        std::ranges::copy(data, packet->data);
        packet->pts = 0;
        converter.Convert(*packet);
    };
    for (size_t length = 0; length <= intact.size(); ++length)
    {
        convert(std::span(intact).first(length));
    }
    std::mt19937 random(1);
    for (int round = 0; round < 2000; ++round)
    {
        std::vector<uint8_t> damaged = intact;
        for (int i = 0; i < 12; ++i)
        {
            damaged[random() % damaged.size()] = static_cast<uint8_t>(random());
        }
        convert(damaged);
    }
}

// --- Subtitles -------------------------------------------------------------------------------------------------------

struct Shown
{
    double time = 0;
    std::string text;

    bool operator==(const Shown&) const = default;
};
std::ostream& operator<<(std::ostream& stream, const Shown& shown)
{
    return stream << shown.time << ": " << shown.text;
}

// What a converter makes of a packet. The text begins with the place on the screen.
std::vector<Shown> Convert(lc::SubtitleConverter& converter, const TeletextWriter& writer, double time = 0)
{
    std::vector<Shown> result;
    for (const auto& packet : converter.Convert(*writer.Packet(static_cast<int64_t>(time * kSecond))))
    {
        std::string text(reinterpret_cast<const char*>(packet->data), packet->size);
        text.erase(0, text.find('{'));
        result.push_back({static_cast<double>(packet->pts) / kSecond, text});
    }
    return result;
}

TEST(TeletextSubtitles, AreSeenFromTheBeginningOfThePage)
{
    lc::TeletextConverter converter(kPage, "ita");
    EXPECT_EQ(converter.Format(), lc::SubtitleFormat::Ssa);
    EXPECT_EQ(converter.End(), lc::SubtitleEnd::Replaced);
    EXPECT_FALSE(converter.Header().empty());

    // The rest of the page comes in other packets. Its alphabet has brackets that would be instructions in a subtitle.
    constexpr TeletextHeader kHeader{.option = 7};
    EXPECT_EQ(Convert(converter, TeletextWriter().Header(kHeader), 1), std::vector<Shown>());
    EXPECT_EQ(Convert(converter, TeletextWriter().Row(kPage, 20, "   \x0b\x0bOne"), 1.04),
              (std::vector<Shown>{{1, "{\\an1}One"}}));
    EXPECT_EQ(Convert(converter, TeletextWriter().Row(kPage, 22, "   \x0b\x0b\x02Two {\\}"), 1.08),
              (std::vector<Shown>{{1, "{\\an1}One\\N{\\c&H00FF00&}Two (/)"}}));
    // Many stations send it again and again.
    TeletextWriter again;
    again.Header(kHeader).Row(kPage, 20, "   \x0b\x0bOne").Row(kPage, 22, "   \x0b\x0b\x02Two {\\}");
    EXPECT_EQ(Convert(converter, again, 3), std::vector<Shown>());

    // Another page ends it, and then it has something else, all in one packet.
    TeletextWriter mixed;
    mixed.Header(kHeader).Header({.page = 0x778}).Header(kHeader).Row(kPage, 20, "   \x0b\x0bThree");
    EXPECT_EQ(Convert(converter, mixed, 4), (std::vector<Shown>{{4, ""}, {4, "{\\an1}Three"}}));
    // After a jump, nobody knows what was there.
    converter.Flush();
    EXPECT_EQ(Convert(converter, again, 5).size(), 1u);
}

TEST(TeletextSubtitles, DoNotBelieveDamagedPackets)
{
    lc::TeletextConverter converter(kPage, "ita");
    Convert(converter, TeletextWriter().Header({}).Row(kPage, 20, "\x0b\x0bOne"), 1);
    const lc::PacketPtr damaged = TeletextWriter().Row(kPage, 20, "\x0b\x0bTwo").Packet();
    damaged->flags |= AV_PKT_FLAG_CORRUPT;
    EXPECT_TRUE(converter.Convert(*damaged).empty());
    // The beginning of another page may be missing.
    EXPECT_TRUE(Convert(converter, TeletextWriter().Row(kPage, 20, "\x0b\x0bThree"), 2).empty());
}

TEST(TeletextSubtitles, AreWhereTheyShouldBe)
{
    // The place is a number, as on the keys of a calculator.
    struct Case
    {
        std::vector<std::pair<int, std::string>> rows; // the column of the first letter, and the text
        int firstRow;
        const char* place;
    };
    const std::string word = "A word";
    const std::string sentence = "This one has more words in it";
    const std::vector<Case> centered = {
        {{{17, word}}, 22, "2"},   {{{5, sentence}, {17, word}}, 20, "2"},
        {{{4, word}}, 22, "1"},    {{{31, word}}, 22, "3"},
        {{{5, sentence}}, 3, "8"},
    };
    // In others, everything begins at the left edge. Long lines are not in the middle there.
    const std::vector<Case> aligned = {
        {{{3, sentence + " too"}}, 22, "2"}, // the first one, so that nobody knows yet
        {{{3, sentence}, {3, word}}, 20, "1"},
        {{{3, sentence + " too"}}, 22, "1"},
        {{{3, word}}, 1, "7"},
        {{{30, word}}, 1, "9"},
    };
    for (const auto& cases : {centered, aligned})
    {
        lc::TeletextConverter converter(kPage, "ita");
        for (const Case& each : cases)
        {
            TeletextWriter writer;
            writer.Header({});
            int row = each.firstRow;
            for (const auto& [column, text] : each.rows)
            {
                writer.Row(kPage, row++, std::string(column - 2, ' ') + "\x0b\x0b" + text);
            }
            const std::vector<Shown> shown = Convert(converter, writer);
            ASSERT_EQ(shown.size(), 1u);
            EXPECT_EQ(shown[0].text.substr(0, 6), std::string("{\\an") + each.place + "}") << each.rows[0].second;
        }
    }
}

TEST(TeletextSubtitles, HaveThePagesThatAreAnnounced)
{
    // Two bytes for every page: which kind it is, and its number, where the first digit 8 is a 0.
    std::vector<uint8_t> pages{1 << 3 | 1, 0x00, 2 << 3 | 7, 0x77, 5 << 3 | 0, 0x88, 3 << 3 | 2, 0x00};
    pages.resize(pages.size() + AV_INPUT_BUFFER_PADDING_SIZE);
    AVCodecParameters parameters{};
    parameters.codec_id = AV_CODEC_ID_DVB_TELETEXT;
    parameters.extradata = pages.data();
    parameters.extradata_size = 8;
    const auto languages = lc::ReadTeletextLanguages(parameters, "ita,ita,eng,fra");
    ASSERT_EQ(languages.size(), 2u);
    EXPECT_EQ(languages[0].code, "ita");
    EXPECT_EQ(languages[0].note, L"777");
    EXPECT_EQ(languages[1].code, "eng");
    EXPECT_EQ(languages[1].note, L"888 CC");
    EXPECT_EQ(
        Convert(*languages[1].converter, TeletextWriter().Header({.page = 0x888}).Row(0x888, 2, "\x0b\x0bHi")).size(),
        1u);
    // Some do not say the languages of all of them.
    EXPECT_EQ(lc::ReadTeletextLanguages(parameters, "ita").size(), 2u);
}

} // namespace
} // namespace lctest
