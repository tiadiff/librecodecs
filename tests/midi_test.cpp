// MIDI files, which only say which keys are pressed, and the synthesizer that plays them. Most of these tests have
// instruments of their own. Those with the ones of Windows are skipped where somebody has removed them.

#include "pch.h"

#include "midi/performer.h"
#include "midi/song_screen.h"
#include "properties/file_properties.h"
#include "source/demuxer.h"
#include "support/media.h"
#include "support/player.h"

#include <gtest/gtest.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlwapi.h>

#include <cmath>
#include <numbers>

namespace lctest
{
namespace
{

using Bytes = std::vector<uint8_t>;
using lc::MidiEvent;
using Kind = lc::MidiEvent::Kind;

constexpr int64_t kSecond = 10'000'000;
constexpr int kRate = lc::Synthesizer::kRate;

// --- Files ----------------------------------------------------------------------------------------------------------

void Append(Bytes& data, uint32_t number, int size, bool isBigEndian = false)
{
    for (int i = 0; i < size; ++i)
    {
        data.push_back(static_cast<uint8_t>(number >> (8 * (isBigEndian ? size - 1 - i : i))));
    }
}

void Append(Bytes& data, std::string_view text)
{
    data.insert(data.end(), text.begin(), text.end());
}

void Append(Bytes& data, const Bytes& more)
{
    data.insert(data.end(), more.begin(), more.end());
}

struct Message
{
    uint32_t pause = 0; // since the one before
    Bytes data;
};

Bytes Text(uint8_t kind, std::string_view text)
{
    Bytes data{0xff, kind, static_cast<uint8_t>(text.size())};
    Append(data, text);
    return data;
}

Bytes Tempo(uint32_t microseconds)
{
    Bytes data{0xff, 0x51, 3};
    Append(data, microseconds, 3, true);
    return data;
}

Bytes MakeTrack(const std::vector<Message>& messages, uint32_t endPause = 0)
{
    Bytes content;
    const auto addPause = [&](uint32_t pause) {
        for (int shift = 21; shift > 0; shift -= 7)
        {
            if (pause >> shift != 0)
            {
                content.push_back(static_cast<uint8_t>((pause >> shift & 0x7f) | 0x80));
            }
        }
        content.push_back(static_cast<uint8_t>(pause & 0x7f));
    };
    for (const Message& message : messages)
    {
        addPause(message.pause);
        Append(content, message.data);
    }
    addPause(endPause);
    Append(content, {0xff, 0x2f, 0});
    Bytes track;
    Append(track, "MTrk");
    Append(track, static_cast<uint32_t>(content.size()), 4, true);
    Append(track, content);
    return track;
}

// So many ticks are a quarter note, which takes half a second without a tempo.
constexpr int kDivision = 100;

Bytes MakeMidi(const std::vector<Bytes>& tracks, int format = 1, int division = kDivision)
{
    Bytes file;
    Append(file, "MThd");
    Append(file, 6, 4, true);
    Append(file, static_cast<uint32_t>(format), 2, true);
    Append(file, static_cast<uint32_t>(tracks.size()), 2, true);
    Append(file, static_cast<uint32_t>(division), 2, true);
    for (const Bytes& track : tracks)
    {
        Append(file, track);
    }
    return file;
}

const Message kNote{0, {0x90, 60, 100}};
const Message kNoteEnd{100, {0x80, 60, 0}};

std::vector<double> TimesOf(const lc::MidiFile& file, Kind kind)
{
    std::vector<double> times;
    for (const MidiEvent& event : file.events)
    {
        if (event.kind == kind)
        {
            times.push_back(static_cast<double>(event.time) / kSecond);
        }
    }
    return times;
}

TEST(MidiFile, FollowsTheTempo)
{
    const Bytes tempo = MakeTrack({{200, Tempo(1'000'000)}, {200, Tempo(250'000)}});
    const Bytes notes = MakeTrack({{100, {0x90, 60, 100}}, {200, {0x90, 62, 100}}, {200, {0x90, 64, 100}}});
    const lc::MidiFile file = lc::ReadMidi(MakeMidi({tempo, notes}));
    EXPECT_EQ(TimesOf(file, Kind::NoteOn), (std::vector{0.5, 2.0, 3.25}));
    EXPECT_NEAR(static_cast<double>(file.duration) / kSecond, 6.25, 0.01);
}

// If a message is of the same kind as the one before, its first byte can be left out. No force at all ends a note.
TEST(MidiFile, KnowsShortForms)
{
    const lc::MidiFile file =
        lc::ReadMidi(MakeMidi({MakeTrack({{0, {0x93, 60, 100}}, {100, {60, 0}}, {0, {64, 1}}, {100, {64, 0}}})}));
    ASSERT_EQ(file.events.size(), 4u);
    EXPECT_EQ(TimesOf(file, Kind::NoteOn), (std::vector{0.0, 0.5}));
    EXPECT_EQ(TimesOf(file, Kind::NoteOff), (std::vector{0.5, 1.0}));
    EXPECT_EQ(file.events[2].part, 3);
    EXPECT_EQ(file.events[2].first, 64);
    EXPECT_EQ(file.events[2].second, 1);
}

TEST(MidiFile, PlaysSeparatePiecesOneAfterTheOther)
{
    const Bytes piece = MakeTrack({kNote, kNoteEnd}, 100);
    EXPECT_EQ(TimesOf(lc::ReadMidi(MakeMidi({piece, piece}, 1)), Kind::NoteOn), (std::vector{0.0, 0.0}));
    EXPECT_EQ(TimesOf(lc::ReadMidi(MakeMidi({piece, piece}, 2)), Kind::NoteOn), (std::vector{0.0, 1.0}));
}

TEST(MidiFile, CanCountThePicturesOfAFilm)
{
    const int division = (-25 & 0xff) << 8 | 40; // a thousand for a second, whatever the tempo is
    const Bytes track = MakeTrack({{0, Tempo(100'000)}, {1500, {0x90, 60, 100}}});
    EXPECT_EQ(TimesOf(lc::ReadMidi(MakeMidi({track}, 0, division)), Kind::NoteOn), (std::vector{1.5}));
}

TEST(MidiFile, UnderstandsWhatIsMeantForSomeSynthesizers)
{
    const std::vector<Message> messages = {
        {0, {0xf0, 5, 0x7e, 0x7f, 0x09, 0x01, 0xf7}},
        {0, {0xf0, 10, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7}},
        {0, {0xf0, 8, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e, 0x00, 0xf7}},
        {0, {0xf0, 7, 0x7f, 0x7f, 0x04, 0x01, 0x00, 0x40, 0xf7}},
        {0, {0xf0, 10, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1a, 0x15, 0x02, 0x0f, 0xf7}},
        {0, {0xf0, 3, 0x01, 0x02, 0xf7}}, // nobody knows this one
        kNote,
    };
    const lc::MidiFile file = lc::ReadMidi(MakeMidi({MakeTrack(messages)}));
    ASSERT_EQ(file.events.size(), 6u);
    const lc::MidiStandard standards[] = {lc::MidiStandard::General, lc::MidiStandard::Roland,
                                          lc::MidiStandard::Yamaha};
    for (size_t i = 0; i < 3; ++i)
    {
        EXPECT_EQ(file.events[i].kind, Kind::Reset);
        EXPECT_EQ(file.events[i].first, static_cast<uint8_t>(standards[i]));
    }
    EXPECT_EQ(file.events[3].kind, Kind::Volume);
    EXPECT_EQ(file.events[3].first, 0x40);
    EXPECT_EQ(file.events[4].kind, Kind::Drums);
    EXPECT_EQ(file.events[4].part, 10);
}

TEST(MidiFile, FindsTheTitle)
{
    const auto titleOf = [](const std::vector<Bytes>& tracks) { return lc::ReadMidi(MakeMidi(tracks)).title; };
    const Bytes notes = MakeTrack({{0, Text(3, "Violin")}, kNote});
    EXPECT_EQ(titleOf({MakeTrack({{0, Text(3, "A Song")}}), notes}), "A Song");
    EXPECT_EQ(titleOf({MakeTrack({{0, Text(3, " Untitled ")}}), notes}), "") << "the name of the file says more";
    EXPECT_EQ(titleOf({notes, notes}), "") << "that is an instrument";
    EXPECT_EQ(titleOf({notes}), "Violin") << "there is nothing else that it could be";
}

// Files of Windows have everything in a RIFF file.
TEST(MidiFile, ReadsRiffFiles)
{
    const Bytes notes = MakeMidi({MakeTrack({{0, Text(3, "Another Title")}, kNote, kNoteEnd})}, 0);
    Bytes info;
    Append(info, "INFOINAM");
    Append(info, 7, 4);
    Append(info, std::string_view("A Song\0\0", 8));
    Append(info, "ICOP");
    Append(info, 6, 4);
    Append(info, "Nobody");
    Bytes content;
    Append(content, "RMIDdata");
    Append(content, static_cast<uint32_t>(notes.size()), 4);
    Append(content, notes);
    content.resize(content.size() + notes.size() % 2);
    Append(content, "LIST");
    Append(content, static_cast<uint32_t>(info.size()), 4);
    Append(content, info);
    Bytes file;
    Append(file, "RIFF");
    Append(file, static_cast<uint32_t>(content.size()), 4);
    Append(file, content);
    ASSERT_TRUE(lc::IsMidi(file));
    const lc::MidiFile midi = lc::ReadMidi(file);
    EXPECT_EQ(midi.title, "A Song");
    EXPECT_EQ(midi.copyright, "Nobody");
    EXPECT_EQ(TimesOf(midi, Kind::NoteOff), (std::vector{0.5}));
    for (size_t size = 0; size < file.size(); ++size)
    {
        try
        {
            lc::ReadMidi(std::span(file).first(size));
        }
        catch (const wil::ResultException&)
        {
        }
    }
}

TEST(MidiFile, HasSomethingToPlay)
{
    const auto isRefused = [](const Bytes& file) {
        try
        {
            lc::ReadMidi(file);
            return false;
        }
        catch (const wil::ResultException& error)
        {
            return error.GetErrorCode() == MF_E_INVALID_FILE_FORMAT;
        }
    };
    EXPECT_TRUE(isRefused({}));
    EXPECT_TRUE(isRefused(MakeMidi({})));
    EXPECT_TRUE(isRefused(MakeMidi({MakeTrack({{0, Text(3, "A Song")}})})));
    EXPECT_FALSE(isRefused(MakeMidi({MakeTrack({kNote})})));
}

// Many files have been on the way for thirty years.
TEST(MidiFile, CanBeDamaged)
{
    const Bytes first = MakeTrack({{0, Text(3, "A Song")}, {0, Tempo(500'000)}});
    const Bytes second = MakeTrack({kNote, kNoteEnd, {100, {0x90, 62, 100}}});
    const std::vector<double> expected{0.0, 1.0};
    const Bytes file = MakeMidi({first, second});
    EXPECT_EQ(TimesOf(lc::ReadMidi(file), Kind::NoteOn), expected);

    Bytes shorter = file;
    shorter.erase(shorter.begin() + 11); // of the number of tracks
    EXPECT_EQ(TimesOf(lc::ReadMidi(shorter), Kind::NoteOn), expected);
    shorter = file;
    shorter.erase(shorter.begin() + 28); // a letter of the title, so that the next track is not where it should be
    EXPECT_EQ(TimesOf(lc::ReadMidi(shorter), Kind::NoteOn), expected);

    // Sent as a text, so that every line feed became two bytes.
    const Bytes withLines = MakeMidi({MakeTrack({{0, {0x90, 10, 10}}, {10, {0x80, 10, 0}}, {90, {0x90, 62, 100}}})});
    Bytes longer;
    for (const uint8_t byte : withLines)
    {
        Append(longer, byte == '\n' ? Bytes{'\r', '\n'} : Bytes{byte});
    }
    EXPECT_GT(longer.size(), withLines.size());
    EXPECT_EQ(TimesOf(lc::ReadMidi(longer), Kind::NoteOn), (std::vector{0.0, 0.5}));

    // A pause that was meant to be negative, and one that takes days.
    const Bytes odd =
        MakeTrack({kNote, {0x0ffffffc, {0x80, 60, 0}}, {100, {0x90, 62, 1}}, {100'000'000, {0x90, 64, 1}}});
    EXPECT_EQ(TimesOf(lc::ReadMidi(MakeMidi({odd})), Kind::NoteOn), (std::vector{0.0, 0.5, 2.5}));
    const Bytes late = MakeTrack({kNote, {100'000'000, {0xc0, 12}}, {100, {0x90, 64, 1}}, kNoteEnd});
    const lc::MidiFile shortened = lc::ReadMidi(MakeMidi({late}));
    EXPECT_EQ(TimesOf(shortened, Kind::NoteOn), (std::vector{0.0, 2.0}));
    EXPECT_TRUE(std::ranges::is_sorted(shortened.events, {}, &MidiEvent::time)) << "or nothing goes on";

    for (size_t size = 0; size < file.size(); ++size)
    {
        try
        {
            EXPECT_LE(lc::ReadMidi(std::span(file).first(size)).events.size(), 3u);
        }
        catch (const wil::ResultException&)
        {
        }
    }
}

// --- Words ----------------------------------------------------------------------------------------------------------

std::vector<std::wstring> LinesOf(const lc::MidiFile& file)
{
    std::vector<std::wstring> lines;
    for (const lc::SongLine& line : lc::ReadLines(file))
    {
        lines.push_back(line.text);
    }
    return lines;
}

using Texts = std::vector<std::wstring>;

TEST(MidiWords, BecomeLines)
{
    const Bytes karaoke = MakeTrack({{0, Text(1, "@KMIDI KARAOKE FILE")},
                                     {0, Text(1, "@TThe Title")},
                                     {0, Text(1, "@TThe Singer")},
                                     {200, Text(1, "\\Hel")},
                                     {50, Text(1, "lo")},
                                     {50, Text(1, " you")},
                                     {200, Text(1, "/Good")},
                                     {50, Text(1, "bye")}});
    const Bytes notes = MakeTrack({kNote, {1000, {0x80, 60, 0}}});
    const lc::MidiFile file = lc::ReadMidi(MakeMidi({karaoke, notes}));
    EXPECT_EQ(file.title, "The Title");
    EXPECT_EQ(file.artist, "The Singer");
    EXPECT_EQ(LinesOf(file), (Texts{L"Hello you", L"Goodbye"}));

    const std::vector<lc::Syllable> syllables = lc::ReadLines(file).front().syllables;
    ASSERT_EQ(syllables.size(), 3u);
    const double begins[] = {1, 1.25, 1.5};
    const size_t lengths[] = {3, 2, 4};
    for (size_t i = 0; i < syllables.size(); ++i)
    {
        EXPECT_EQ(syllables[i].begin, static_cast<int64_t>(begins[i] * kSecond));
        EXPECT_EQ(syllables[i].length, lengths[i]);
    }
    EXPECT_EQ(syllables[0].end, syllables[1].begin);
    EXPECT_EQ(syllables[2].end, 5 * kSecond / 2) << "until the next line";
}

// Other files have them as lyrics, with the end of a line at the end of a word, and hyphens within words.
TEST(MidiWords, CanBeLyrics)
{
    const Bytes lyrics = MakeTrack({{0, Text(5, "Hel-")},
                                    {50, Text(5, "lo ")},
                                    {50, Text(5, "you\r")},
                                    {50, Text(5, "and me")},
                                    {50, Text(1, "Chorus")},
                                    kNote});
    EXPECT_EQ(LinesOf(lc::ReadMidi(MakeMidi({lyrics}))), (Texts{L"Hello you", L"and me"}));

    const Bytes words = MakeTrack({{0, Text(5, "Good")}, {50, Text(5, "mor-")}, {50, Text(5, "ning")}, kNote});
    EXPECT_EQ(LinesOf(lc::ReadMidi(MakeMidi({words}))), (Texts{L"Good morning"}));
    const Bytes remarks = MakeTrack({{0, Text(1, "Verse 1")}, {50, Text(1, "Verse 2")}, kNote});
    EXPECT_TRUE(LinesOf(lc::ReadMidi(MakeMidi({remarks}))).empty()) << "nobody sings that";
}

// The syllables of a line are all of its text, also if a letter needs several bytes, or if there is too much of it.
TEST(MidiWords, HaveTheRightLengths)
{
    const Bytes lyrics = MakeTrack({{0, Text(5, "perch\xc3\xa9 ")},
                                    {50, Text(5, "\xe2\x82")},
                                    {50, Text(5, "\xac\r")},
                                    {50, Text(5, std::string(100, 'a'))},
                                    {50, Text(5, std::string(90, 'b'))},
                                    {50, Text(5, std::string(100, 'c'))},
                                    {50, Text(5, std::string(100, 'd'))},
                                    kNote});
    const std::vector<lc::SongLine> lines = lc::ReadLines(lc::ReadMidi(MakeMidi({lyrics})));
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines.front().text, L"perch\u00e9 \u20ac");
    EXPECT_EQ(lines.back().syllables.size(), 3u) << "nobody can read more than that";
    for (const lc::SongLine& line : lines)
    {
        size_t length = 0;
        for (const lc::Syllable& syllable : line.syllables)
        {
            EXPECT_GT(syllable.length, 0u);
            EXPECT_GE(syllable.end, syllable.begin);
            length += syllable.length;
        }
        EXPECT_EQ(length, line.text.size());
        EXPECT_LE(length, 200u);
    }
}

// A word is as long as the note that is sung with it. The drums are not a melody, even if they always fit.
TEST(MidiWords, AreAsLongAsTheirNotes)
{
    std::vector<Message> words;
    std::vector<Message> melody;
    std::vector<Message> drums;
    for (int i = 0; i < 4; ++i)
    {
        words.push_back({i == 0 ? 0u : 400u, Text(5, i == 3 ? "last" : "word ")});
        melody.push_back({i == 0 ? 0u : 100u, {0x93, 60, 100}});
        melody.push_back({300, {0x83, 60, 0}});
        drums.push_back({i == 0 ? 0u : 390u, {0x99, 40, 100}});
        drums.push_back({10, {0x89, 40, 0}});
    }
    const auto endsOf = [&](const std::vector<Bytes>& tracks) {
        const std::vector<lc::SongLine> lines = lc::ReadLines(lc::ReadMidi(MakeMidi(tracks)));
        std::vector<double> ends;
        for (const lc::Syllable& syllable : lines.front().syllables)
        {
            ends.push_back(static_cast<double>(syllable.end) / kSecond);
        }
        return ends;
    };
    EXPECT_EQ(endsOf({MakeTrack(words), MakeTrack(melody), MakeTrack(drums)}), (std::vector{1.5, 3.5, 5.5, 7.5}));
    EXPECT_EQ(endsOf({MakeTrack(words), MakeTrack(drums)}), (std::vector{1.0, 3.0, 5.0, 7.0}));
}

// --- Words on the screen --------------------------------------------------------------------------------------------

// The words are white, and become yellow when they are sung.
struct Letters
{
    int white = 0;
    int yellow = 0;
    double middleOfYellow = 0; // from the left to the right
};

Letters LookAt(lc::SongScreen& screen, double seconds)
{
    constexpr int kWidth = lc::SongScreen::kWidth;
    constexpr int kHeight = lc::SongScreen::kHeight;
    std::vector<uint8_t> picture(lc::SongScreen::kSize);
    screen.Draw(static_cast<int64_t>(seconds * kSecond), picture);
    Letters letters;
    for (int y = 0; y < kHeight; ++y)
    {
        for (int x = 0; x < kWidth; ++x)
        {
            const uint8_t* const chroma = picture.data() + ptrdiff_t{kWidth} * (kHeight + y / 2) + (x & ~1);
            if (picture[ptrdiff_t{kWidth} * y + x] > 150)
            {
                const bool isYellow = chroma[0] < 90;
                letters.white += !isYellow;
                letters.yellow += isYellow;
                letters.middleOfYellow += isYellow ? x : 0;
            }
        }
    }
    letters.middleOfYellow /= std::max(letters.yellow, 1);
    return letters;
}

std::unique_ptr<lc::SongScreen> Show(const std::vector<Message>& words)
{
    return lc::SongScreen::Create(
        lc::ReadMidi(MakeMidi({MakeTrack(words), MakeTrack({kNote, {3000, {0x80, 60, 0}}})})));
}

TEST(SongScreen, ShowsWhatIsSung)
{
    const auto screen = Show({{0, Text(1, "@KMIDI KARAOKE FILE")},
                              {0, Text(1, "@TThe Title")},
                              {1200, Text(1, "\\Hel")}, // after six seconds
                              {200, Text(1, "lo ")},
                              {200, Text(1, "you")}});
    ASSERT_TRUE(screen);
    const Letters title = LookAt(*screen, 1);
    EXPECT_GT(title.white, 1000);
    EXPECT_EQ(title.yellow, 0);

    const Letters waiting = LookAt(*screen, 5.95);
    EXPECT_GT(waiting.white, 1000);
    EXPECT_LT(waiting.yellow, 200) << "the last dot before somebody sings";
    int sung = 0;
    for (const double time : {6.2, 6.7, 7.2, 7.7, 8.2, 8.7})
    {
        const Letters letters = LookAt(*screen, time);
        EXPECT_GT(letters.white, 0) << time;
        EXPECT_GT(letters.yellow, sung) << time;
        sung = letters.yellow;
    }
    const Letters all = LookAt(*screen, 9.5);
    EXPECT_LT(all.white, all.yellow / 10) << "only at the edges";
    EXPECT_NEAR(LookAt(*screen, 14).white, title.white, 10) << "nobody sings any more";
}

// The place of a picture in a film may not depend on what was seen before.
TEST(SongScreen, IsTheSameAfterAJump)
{
    std::vector<Message> words;
    for (int line = 0; line < 12; ++line)
    {
        words.push_back({100, Text(5, "Some words ")});
        words.push_back({100, Text(5, "to sing\r")});
    }
    const auto screen = Show(words);
    ASSERT_TRUE(screen);
    std::vector<uint8_t> first(lc::SongScreen::kSize);
    std::vector<uint8_t> second(lc::SongScreen::kSize);
    screen->Draw(kSecond * 5, first);
    screen->Draw(kSecond * 11, second);
    EXPECT_NE(first, second);
    screen->Draw(kSecond * 5, second);
    EXPECT_EQ(first, second);
}

TEST(SongScreen, ReadsHebrewFromTheRight)
{
    const auto screen =
        Show({{0, Text(5, "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d ")}, {400, Text(5, "\xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d\r")}});
    ASSERT_TRUE(screen);
    EXPECT_GT(LookAt(*screen, 0.5).middleOfYellow, lc::SongScreen::kWidth / 2.0);
}

TEST(SongScreen, NeedsWords)
{
    EXPECT_FALSE(Show({{0, Text(3, "A Song")}}));
}

// --- Instruments ----------------------------------------------------------------------------------------------------

Bytes MakeChunk(std::string_view name, const Bytes& content)
{
    Bytes chunk;
    Append(chunk, name);
    Append(chunk, static_cast<uint32_t>(content.size()), 4);
    Append(chunk, content);
    chunk.resize(chunk.size() + content.size() % 2);
    return chunk;
}

Bytes MakeList(std::string_view kind, const std::vector<Bytes>& parts)
{
    Bytes content;
    Append(content, kind);
    for (const Bytes& part : parts)
    {
        Append(content, part);
    }
    return MakeChunk(kind == "DLS " ? "RIFF" : "LIST", content);
}

Bytes Numbers(std::initializer_list<std::pair<uint32_t, int>> numbers)
{
    Bytes data;
    for (const auto& [number, size] : numbers)
    {
        Append(data, number, size);
    }
    return data;
}

struct Connection
{
    uint16_t source;
    uint16_t control;
    uint16_t destination;
    int scale;
};

int Time(double seconds)
{
    return seconds == 0 ? INT_MIN : static_cast<int>(std::lround(1200 * std::log2(seconds) * 65536));
}

constexpr double kTone = 441;     // Hz, at key 69
constexpr uint32_t kPeriod = 100; // samples
constexpr int kDrums = INT_MIN;

// An instrument with a pure tone. The keys of the drums are a group.
Bytes MakeInstrument(int bank, int program, const std::vector<Connection>& connections)
{
    Bytes list = Numbers({{8, 4}, {static_cast<uint32_t>(connections.size()), 4}});
    for (const Connection& connection : connections)
    {
        Append(list, Numbers({{connection.source, 2}, {connection.control, 2}, {connection.destination, 2}, {0, 2}}));
        Append(list, static_cast<uint32_t>(connection.scale), 4);
    }
    const uint32_t group = bank == kDrums ? 7 : 0;
    const Bytes region = MakeList(
        "rgn ",
        {MakeChunk("rgnh", Numbers({{0, 2}, {127, 2}, {0, 2}, {127, 2}, {0, 2}, {group, 2}})),
         MakeChunk("wsmp",
                   Numbers({{20, 4}, {69, 2}, {0, 2}, {0, 4}, {0, 4}, {1, 4}, {16, 4}, {0, 4}, {0, 4}, {kPeriod, 4}})),
         MakeChunk("wlnk", Numbers({{0, 2}, {0, 2}, {1, 4}, {0, 4}}))});
    return MakeList(
        "ins ",
        {MakeChunk("insh", Numbers({{1, 4}, {static_cast<uint32_t>(bank), 4}, {static_cast<uint32_t>(program), 4}})),
         MakeList("lrgn", {region}), MakeList("lart", {MakeChunk("art1", list)})});
}

Bytes MakeBank()
{
    constexpr int kWaveRate = 44100;
    Bytes samples;
    for (int i = 0; i < static_cast<int>(kPeriod); ++i)
    {
        const double value = 16000 * std::sin(2 * std::numbers::pi * kTone * i / kWaveRate);
        Append(samples, static_cast<uint32_t>(std::lround(value)), 2);
    }
    const Bytes wave = MakeList(
        "wave", {MakeChunk("fmt ", Numbers({{1, 2}, {1, 2}, {kWaveRate, 4}, {2 * kWaveRate, 4}, {2, 2}, {16, 2}})),
                 MakeChunk("data", samples)});
    constexpr int kFull = 1000 << 16;
    const std::vector<Connection> organ = {{0, 0, 0x20a, kFull}, {0, 0, 0x209, Time(0.5)}, {1, 0x81, 3, 50 << 16}};
    const std::vector<Connection> fading = {{0, 0, 0x206, Time(0.1)}, {0, 0, 0x207, Time(2)}, {0, 0, 0x20a, 0}};
    return MakeList("DLS ", {MakeChunk("colh", Numbers({{4, 4}})),
                             MakeList("lins", {MakeInstrument(0, 0, organ), MakeInstrument(0, 1, fading),
                                               MakeInstrument(8 << 8, 1, organ), MakeInstrument(kDrums, 0, organ)}),
                             MakeChunk("ptbl", Numbers({{8, 4}, {1, 4}, {0, 4}})), MakeList("wvpl", {wave})});
}

std::shared_ptr<const lc::SoundBank> OwnBank()
{
    static const auto s_bank = std::make_shared<const lc::SoundBank>(MakeBank());
    return s_bank;
}

TEST(SoundBank, FindsTheClosestInstrument)
{
    const auto bank = OwnBank();
    ASSERT_EQ(bank->Instruments().size(), 4u);
    const auto* piano = bank->Find(false, 0, 0);
    const auto* variation = bank->Find(false, 8, 1);
    ASSERT_TRUE(piano && variation);
    EXPECT_EQ(variation->bank, 8);
    EXPECT_EQ(bank->Find(false, 3, 0), piano) << "there is no such variation";
    EXPECT_EQ(bank->Find(false, 0, 5), nullptr);
    const auto* drums = bank->Find(true, 0, 0);
    ASSERT_TRUE(drums);
    EXPECT_TRUE(drums->isDrums);
    EXPECT_EQ(bank->Find(true, 0, 25), drums) << "a set that is not there";
}

TEST(SoundBank, CanBeDamaged)
{
    const Bytes file = MakeBank();
    for (size_t size = 0; size < file.size(); size += size < 1200 ? 1 : 97)
    {
        try
        {
            const lc::SoundBank bank(Bytes(file.begin(), file.begin() + static_cast<ptrdiff_t>(size)));
            EXPECT_FALSE(bank.Instruments().empty());
        }
        catch (const wil::ResultException& error)
        {
            EXPECT_EQ(error.GetErrorCode(), MF_E_INVALID_FILE_FORMAT);
        }
    }
}

// --- The synthesizer ------------------------------------------------------------------------------------------------

class Instrument
{
public:
    explicit Instrument(std::shared_ptr<const lc::SoundBank> bank = OwnBank()) : m_synthesizer(std::move(bank))
    {
        Control(91, 0); // not in a room, but directly
        Control(91, 0, 9);
    }

    void Send(Kind kind, int first, int second = 0, int part = 0)
    {
        m_synthesizer.Send({.kind = kind,
                            .part = static_cast<uint8_t>(part),
                            .first = static_cast<uint8_t>(first),
                            .second = static_cast<uint8_t>(second)});
    }
    void Press(int key, int force = 127, int part = 0) { Send(Kind::NoteOn, key, force, part); }
    void Release(int key, int part = 0) { Send(Kind::NoteOff, key, 0, part); }
    void Control(int number, int value, int part = 0) { Send(Kind::Controller, number, value, part); }

    std::vector<float> Play(double seconds)
    {
        const auto blocks = static_cast<size_t>(std::lround(seconds * kRate / lc::Synthesizer::kBlock));
        std::vector<float> sound(blocks * kSize);
        for (size_t i = 0; i < blocks; ++i)
        {
            m_synthesizer.Play(std::span(sound).subspan(i * kSize, kSize));
        }
        return sound;
    }

    void Skip(double seconds) { m_synthesizer.Skip(std::lround(seconds * kRate / lc::Synthesizer::kBlock)); }

private:
    static constexpr size_t kSize = size_t{2} * lc::Synthesizer::kBlock;
    lc::Synthesizer m_synthesizer;
};

double Level(std::span<const float> sound, size_t side = 0)
{
    double sum = 0;
    for (size_t i = side; i < sound.size(); i += 2)
    {
        sum += sound[i] * sound[i];
    }
    return std::sqrt(sum / (static_cast<double>(sound.size()) / 2));
}

double Decibels(double level, double reference)
{
    return 20 * std::log10(level / reference);
}

// Of a pure tone, from the places where it goes through zero.
double Frequency(const std::vector<float>& sound)
{
    double first = -1;
    double last = -1;
    int periods = -1;
    for (size_t i = 2; i < sound.size(); i += 2)
    {
        if (sound[i - 2] < 0 && sound[i] >= 0)
        {
            last = static_cast<double>(i / 2) - sound[i] / (sound[i] - sound[i - 2]);
            first = periods < 0 ? last : first;
            ++periods;
        }
    }
    return periods > 0 ? periods * kRate / (last - first) : 0;
}

double Cents(double frequency, double reference)
{
    return 1200 * std::log2(frequency / reference);
}

TEST(Synthesizer, PlaysTheRightTones)
{
    for (const int key : {33, 57, 69, 76, 100})
    {
        Instrument instrument;
        instrument.Press(key);
        const double expected = kTone * std::exp2((key - 69) / 12.0);
        EXPECT_NEAR(Cents(Frequency(instrument.Play(1)), expected), 0, 0.5) << key;
    }
}

TEST(Synthesizer, FollowsTheWheel)
{
    Instrument instrument;
    instrument.Press(69);
    instrument.Send(Kind::PitchWheel, 0x7f, 0x7f);
    EXPECT_NEAR(Cents(Frequency(instrument.Play(1)), kTone), 200, 1);
    instrument.Control(101, 0); // how far the wheel goes
    instrument.Control(100, 0);
    instrument.Control(6, 12);
    EXPECT_NEAR(Cents(Frequency(instrument.Play(1)), kTone), 1200, 1);
    instrument.Send(Kind::PitchWheel, 0, 0x40);
    instrument.Control(100, 1); // the tuning
    instrument.Control(6, 32);
    EXPECT_NEAR(Cents(Frequency(instrument.Play(1)), kTone), -50, 1);
    instrument.Control(100, 2);
    instrument.Control(6, 76);
    EXPECT_NEAR(Cents(Frequency(instrument.Play(1)), kTone), 1150, 1);
}

TEST(Synthesizer, IsAsLoudAsTheStandardSays)
{
    const auto play = [](int force, int volume, int expression) {
        Instrument instrument;
        instrument.Control(7, volume);
        instrument.Control(11, expression);
        instrument.Press(69, force);
        return Level(instrument.Play(0.5));
    };
    const double loudest = play(127, 127, 127);
    EXPECT_NEAR(loudest, 16000 / 32768.0 / std::numbers::sqrt2, 0.005);
    const auto expected = [](int value) { return 40 * std::log10(value / 127.0); };
    EXPECT_NEAR(Decibels(play(64, 127, 127), loudest), expected(64), 0.1);
    EXPECT_NEAR(Decibels(play(127, 30, 127), loudest), expected(30), 0.1);
    EXPECT_NEAR(Decibels(play(127, 127, 90), loudest), expected(90), 0.1);
    EXPECT_LT(play(127, 0, 127), 1e-6);
}

TEST(Synthesizer, HasTwoSides)
{
    const auto play = [](int side) {
        Instrument instrument;
        instrument.Control(10, side);
        instrument.Press(69);
        const auto sound = instrument.Play(0.5);
        return std::pair(Level(sound, 0), Level(sound, 1));
    };
    const auto [left, right] = play(64);
    EXPECT_NEAR(left, right, 1e-6);
    const auto [farLeft, nothing] = play(0);
    EXPECT_NEAR(nothing, 0, 1e-6);
    const auto [middleLeft, middleRight] = play(96);
    EXPECT_LT(middleLeft, middleRight);
    // The power is the same everywhere.
    EXPECT_NEAR(farLeft * farLeft, left * left + right * right, 1e-4);
    EXPECT_NEAR(middleLeft * middleLeft + middleRight * middleRight, left * left + right * right, 1e-4);
}

TEST(Synthesizer, LetsNotesFade)
{
    Instrument instrument;
    instrument.Press(69);
    const double held = Level(instrument.Play(1));
    instrument.Release(69);
    // It takes half a second to go down by 96 dB.
    instrument.Play(0.1);
    EXPECT_NEAR(Decibels(Level(instrument.Play(0.01)), held), -96 * 0.21, 1);
    instrument.Play(0.5);
    EXPECT_EQ(Level(instrument.Play(0.1)), 0);

    // This one rises slowly, and ends although its key is held.
    instrument.Send(Kind::Program, 1);
    instrument.Press(69);
    const double rising = Level(instrument.Play(0.05));
    instrument.Play(0.05);
    const double loudest = Level(instrument.Play(0.02));
    EXPECT_LT(rising, 0.5 * loudest);
    instrument.Play(0.98);
    EXPECT_NEAR(Decibels(Level(instrument.Play(0.02)), loudest), -48, 1.5);
    instrument.Play(1);
    EXPECT_EQ(Level(instrument.Play(0.1)), 0);
}

TEST(Synthesizer, HasAPedal)
{
    Instrument instrument;
    instrument.Control(64, 127);
    instrument.Press(69);
    const double held = Level(instrument.Play(0.2));
    instrument.Release(69);
    EXPECT_NEAR(Level(instrument.Play(0.5)), held, 0.01);
    instrument.Control(64, 0);
    instrument.Play(0.6);
    EXPECT_EQ(Level(instrument.Play(0.1)), 0);
}

// A closed hi-hat does not go on sounding as if it were open.
TEST(Synthesizer, EndsOtherDrumsOfAGroup)
{
    Instrument instrument;
    constexpr int kDrumPart = 9;
    instrument.Press(69, 127, kDrumPart);
    const double loud = Level(instrument.Play(0.2));
    instrument.Press(81, 10, kDrumPart);
    instrument.Play(0.03);
    EXPECT_LT(Level(instrument.Play(0.1)), 0.02 * loud);
    // Instruments that are not drums play several notes at the same time.
    instrument.Press(69);
    instrument.Press(81);
    EXPECT_GT(Level(instrument.Play(0.1)), 1.3 * loud);
}

TEST(Synthesizer, VibratesWithTheModulationWheel)
{
    Instrument instrument;
    instrument.Press(69);
    instrument.Control(1, 127);
    double lowest = 1e9;
    double highest = 0;
    for (int i = 0; i < 40; ++i)
    {
        const double frequency = Frequency(instrument.Play(0.02));
        lowest = std::min(lowest, frequency);
        highest = std::max(highest, frequency);
    }
    EXPECT_NEAR(Cents(highest, kTone), 50, 8);
    EXPECT_NEAR(Cents(lowest, kTone), -50, 8);
}

TEST(Synthesizer, SkipsToTheSameSound)
{
    const auto play = [](bool skips) {
        Instrument instrument;
        instrument.Press(69);
        instrument.Press(76, 90);
        instrument.Send(Kind::Program, 1);
        instrument.Press(57);
        skips ? instrument.Skip(1.3) : void(instrument.Play(1.3));
        instrument.Release(76);
        instrument.Control(1, 80);
        instrument.Play(0.01); // it is faded in after nobody has listened
        return instrument.Play(0.5);
    };
    const auto played = play(false);
    const auto skipped = play(true);
    double difference = 0;
    for (size_t i = 0; i < played.size(); ++i)
    {
        difference = std::max(difference, std::abs(double{played[i]} - skipped[i]));
    }
    EXPECT_LT(difference, 1e-3);
}

TEST(Synthesizer, TakesAnything)
{
    Instrument instrument;
    uint32_t random = 1;
    const auto next = [&](uint32_t limit) {
        random = random * 1664525 + 1013904223;
        return static_cast<int>((random >> 8) % limit);
    };
    for (int i = 0; i < 20'000; ++i)
    {
        instrument.Send(static_cast<Kind>(next(9)), next(128), next(128), next(lc::kMidiParts + 3));
        if (i % 50 == 0)
        {
            for (const float value : instrument.Play(0.002))
            {
                ASSERT_TRUE(std::isfinite(value)) << i;
            }
        }
    }
}

// --- Pieces ---------------------------------------------------------------------------------------------------------

lc::MidiFile MakePiece(int keys, int force)
{
    std::vector<Message> messages;
    for (int second = 0; second < 6; ++second)
    {
        for (int i = 0; i < keys; ++i)
        {
            messages.push_back({0, {0x90, static_cast<uint8_t>(40 + i), static_cast<uint8_t>(force)}});
        }
        for (int i = 0; i < keys; ++i)
        {
            messages.push_back({i == 0 ? 200u : 0u, {0x80, static_cast<uint8_t>(40 + i), 0}});
        }
    }
    return lc::ReadMidi(MakeMidi({MakeTrack(messages)}));
}

std::vector<int16_t> Perform(lc::Performer& performer, double begin, double seconds)
{
    std::vector<int16_t> sound(static_cast<size_t>(std::lround(seconds * kRate)) * 2);
    performer.Play(static_cast<int64_t>(std::lround(begin * kRate)), sound);
    return sound;
}

int Peak(const std::vector<int16_t>& sound)
{
    const auto [lowest, highest] = std::ranges::minmax(sound);
    return std::max(-int{lowest}, int{highest});
}

// If it is too loud, everything gets quieter. Nothing is cut off, so the tone stays pure.
TEST(Performer, IsNeverTooLoud)
{
    const lc::MidiFile quiet = MakePiece(1, 40);
    const lc::MidiFile loud = MakePiece(60, 127);
    lc::Performer first(quiet, OwnBank());
    lc::Performer second(loud, OwnBank());
    EXPECT_LT(Peak(Perform(first, 0, 6)), 5000);
    const int peak = Peak(Perform(second, 0, 6));
    EXPECT_GT(peak, 28000);
    EXPECT_LT(peak, 32000);
}

TEST(Performer, JumpsToTheSameSound)
{
    const lc::MidiFile piece = MakePiece(3, 100);
    lc::Performer performer(piece, OwnBank());
    const std::vector<int16_t> all = Perform(performer, 0, 8);
    for (const double begin : {4.0, 1.0, 5.0, 0.0, 6.0})
    {
        const std::vector<int16_t> part = Perform(performer, begin, 1);
        const auto expected = std::span(all).subspan(static_cast<size_t>(begin * kRate) * 2, part.size());
        int difference = 0;
        for (size_t i = 0; i < part.size(); ++i)
        {
            difference = std::max(difference, std::abs(part[i] - expected[i]));
        }
        EXPECT_LE(difference, 12) << begin << " s"; // what was in the room for longer than two seconds
    }
    EXPECT_EQ(Peak(Perform(performer, 100, 1)), 0) << "after the end";
}

// --- With the instruments of Windows --------------------------------------------------------------------------------

class MidiPlayback : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!lc::SoundBank::OfWindows())
        {
            GTEST_SKIP() << "this Windows has no instruments";
        }
    }

    static std::unique_ptr<lc::Demuxer> Open(const Bytes& file, const wchar_t* name)
    {
        auto demuxer = std::make_unique<lc::Demuxer>(lc::InputStream::Create(StreamFromMemory(file).get()), name);
        for (size_t i = 0; i < demuxer->Streams().size() + demuxer->Subtitles().size(); ++i)
        {
            demuxer->Select(i, true);
        }
        return demuxer;
    }
};

TEST_F(MidiPlayback, HasAllInstruments)
{
    const auto bank = lc::SoundBank::OfWindows();
    for (int program = 0; program < 128; ++program)
    {
        const auto* instrument = bank->Find(false, 0, static_cast<uint8_t>(program));
        ASSERT_TRUE(instrument) << program;
        EXPECT_EQ(instrument->program, program);
        Instrument player(bank);
        player.Send(Kind::Program, program);
        player.Press(60, 100);
        EXPECT_GT(Level(player.Play(0.5)), 0.001) << program;
    }
    EXPECT_TRUE(bank->Find(true, 0, 0));
    EXPECT_EQ(lc::SoundBank::OfWindows(), bank) << "it is only there once";
}

TEST_F(MidiPlayback, IsInTune)
{
    Instrument player(lc::SoundBank::OfWindows());
    player.Send(Kind::Program, 79); // an ocarina, which has nearly no overtones
    player.Press(69);
    player.Play(0.3);
    EXPECT_NEAR(Cents(Frequency(player.Play(1)), 440), 0, 5);
}

TEST_F(MidiPlayback, LooksLikeARecording)
{
    const auto demuxer = Open(ReadFile(MediaPath("song.kar")), L"song.kar");
    ASSERT_EQ(demuxer->Streams().size(), 2u);
    ASSERT_EQ(demuxer->Streams()[0].kind, lc::MediaKind::Video);
    EXPECT_TRUE(demuxer->Subtitles().empty()) << "the words are in the pictures";
    EXPECT_TRUE(demuxer->CanSeek());
    EXPECT_TRUE(demuxer->HasOnlyNotes());
    EXPECT_NEAR(static_cast<double>(demuxer->Duration()) / kSecond, 6, 0.1);

    std::vector<int16_t> sound;
    int64_t pictures = 0;
    while (const auto unit = demuxer->Read())
    {
        const AVPacket& packet = *unit->packet;
        if (unit->stream == 1)
        {
            EXPECT_EQ(packet.pts, static_cast<int64_t>(sound.size() / 2) * kSecond / kRate);
            const auto* samples = reinterpret_cast<const int16_t*>(packet.data);
            sound.insert(sound.end(), samples, samples + packet.size / sizeof(int16_t));
        }
        else
        {
            EXPECT_NEAR(static_cast<double>(packet.pts) / kSecond, static_cast<double>(pictures) / 30, 0.0006);
            EXPECT_EQ(static_cast<size_t>(packet.size), lc::SongScreen::kSize);
            EXPECT_NE(packet.flags & AV_PKT_FLAG_KEY, 0);
            ++pictures;
        }
    }
    EXPECT_NEAR(static_cast<double>(pictures) / 30, 6, 0.1);
    EXPECT_NEAR(static_cast<double>(sound.size()) / 2 / kRate, 6, 0.1);
    EXPECT_GT(Peak(sound), 3000);
    EXPECT_LT(Peak({sound.end() - kRate / 50, sound.end()}), 100);

    for (const double target : {2.5, 0.5, 5.0, 0.0})
    {
        demuxer->Seek(static_cast<int64_t>(target * kSecond));
        std::array<std::optional<double>, 2> times;
        while (!times[0] || !times[1])
        {
            const auto unit = demuxer->Read();
            ASSERT_TRUE(unit) << target;
            std::optional<double>& time = times[unit->stream];
            time = time.value_or(static_cast<double>(unit->packet->pts) / kSecond);
        }
        for (const std::optional<double>& time : times)
        {
            EXPECT_LE(*time, target + 0.0001);
            EXPECT_GT(*time, target - 0.21);
        }
    }
}

// Without words there is nothing to look at.
TEST_F(MidiPlayback, HasNoPicturesWithoutWords)
{
    const auto demuxer = Open(MakeMidi({MakeTrack({kNote, kNoteEnd})}), L"song.mid");
    ASSERT_EQ(demuxer->Streams().size(), 1u);
    EXPECT_EQ(demuxer->Streams()[0].kind, lc::MediaKind::Audio);
}

TEST_F(MidiPlayback, HasATitleInExplorer)
{
    wil::com_ptr<IStream> stream;
    ASSERT_HRESULT_SUCCEEDED(SHCreateStreamOnFileEx(MediaPath("song.kar").c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0,
                                                    FALSE, nullptr, &stream));
    const auto properties = lc::ReadFileProperties(stream.get());
    const auto textOf = [&](const PROPERTYKEY& key) {
        wil::unique_prop_variant value;
        THROW_IF_FAILED(properties->GetValue(key, &value));
        wil::unique_cotaskmem_string text;
        THROW_IF_FAILED(PropVariantToStringAlloc(value, &text));
        return std::wstring(text.get());
    };
    EXPECT_EQ(textOf(PKEY_Title), L"Fra Martino");
    EXPECT_EQ(textOf(PKEY_Music_Artist), L"Traditional");
    EXPECT_NE(textOf(PKEY_Media_Duration), L"");
    EXPECT_EQ(textOf(PKEY_Audio_EncodingBitrate), L"") << "there is no sound in the file";
    EXPECT_EQ(textOf(PKEY_Audio_SampleRate), L"");
}

TEST_F(MidiPlayback, WorksInThePlayerOfWindows)
{
    const Playback playback = Play(MediaPath("song.kar"), true, 2);
    if (playback.result == MF_E_CANNOT_CREATE_SINK)
    {
        GTEST_SKIP() << "this computer has nothing to play sound with";
    }
    EXPECT_HRESULT_SUCCEEDED(playback.result);
    EXPECT_TRUE(playback.hasAudio);
    EXPECT_GT(playback.pictures, 0);
}

} // namespace
} // namespace lctest
