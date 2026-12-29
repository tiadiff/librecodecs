#include "pch.h"

#include "midi/midi_file.h"
#include "common/ffmpeg.h"

extern "C"
{
#include <libavutil/intreadwrite.h>
}

namespace lc
{
namespace
{

constexpr int64_t kLongest = 24 * 60 * 60 * kTicksPerSecond; // damaged files have pauses that take years
constexpr int kUsualTempo = 500'000;                         // microseconds for a quarter note
constexpr uint8_t kUsualDrums = 9;                           // the tenth part of every cable

std::span<const uint8_t> Take(std::span<const uint8_t>& data, size_t size) noexcept
{
    const auto part = data.first(std::min(size, data.size()));
    data = data.subspan(part.size());
    return part;
}

uint8_t TakeByte(std::span<const uint8_t>& data) noexcept
{
    const auto byte = Take(data, 1);
    return byte.empty() ? uint8_t{0} : byte[0];
}

// A number with seven bits in every byte. All but the last one have the highest bit.
uint32_t TakeNumber(std::span<const uint8_t>& data) noexcept
{
    uint32_t number = 0;
    for (int i = 0; i < 4 && !data.empty(); ++i)
    {
        const uint8_t byte = TakeByte(data);
        number = number << 7 | (byte & 0x7f);
        if ((byte & 0x80) == 0)
        {
            break;
        }
    }
    return number;
}

bool Begins(std::span<const uint8_t> data, std::string_view text) noexcept
{
    return data.size() >= text.size() && std::equal(text.begin(), text.end(), data.begin());
}

std::string TextOf(std::span<const uint8_t> data)
{
    std::string text(data.begin(), data.end());
    std::erase(text, '\0');
    return text;
}

struct Track
{
    std::string name;
    std::vector<MidiWord> lyrics;
    std::vector<MidiWord> texts;
    int64_t end = 0;
    bool hasNotes = false;
};

// Everything in a file. The times are still those of the file.
struct Contents
{
    std::vector<MidiEvent> events;
    std::vector<Track> tracks;
    std::string copyright;
    int64_t end = 0;
};

// Some of what is meant for a single kind of synthesizer matters for all of them.
std::optional<MidiEvent> ReadMessage(std::span<const uint8_t> message, uint8_t cable) noexcept
{
    using Kind = MidiEvent::Kind;
    constexpr uint8_t kAny = 0xff; // for which device it is
    const auto matches = [&](std::initializer_list<uint8_t> pattern) {
        return message.size() >= pattern.size() &&
               std::equal(pattern.begin(), pattern.end(), message.begin(),
                          [](uint8_t wanted, uint8_t byte) { return wanted == kAny || wanted == byte; });
    };
    const auto reset = [](MidiStandard standard) {
        return MidiEvent{.kind = Kind::Reset, .first = static_cast<uint8_t>(standard)};
    };
    if (matches({0x7e, kAny, 0x09, 0x01}))
    {
        return reset(MidiStandard::General);
    }
    if (matches({0x7e, kAny, 0x09, 0x03}))
    {
        return reset(MidiStandard::General2);
    }
    if (matches({0x41, kAny, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00}) ||
        matches({0x41, kAny, 0x42, 0x12, 0x00, 0x00, 0x7f}))
    {
        return reset(MidiStandard::Roland);
    }
    if (matches({0x43, kAny, 0x4c, 0x00, 0x00, 0x7e, 0x00}))
    {
        return reset(MidiStandard::Yamaha);
    }
    if (matches({0x7f, kAny, 0x04, 0x01, kAny, kAny}))
    {
        return MidiEvent{.kind = Kind::Volume, .first = static_cast<uint8_t>(message[5] & 0x7f)};
    }
    const auto drums = [&](int part, bool isOn) {
        return MidiEvent{.kind = Kind::Drums, .part = static_cast<uint8_t>(16 * cable + part), .first = isOn};
    };
    if (matches({0x41, kAny, 0x42, 0x12, 0x40, kAny, 0x15, kAny}) && (message[5] & 0xf0) == 0x10)
    {
        // Roland counts the tenth part first, and then the others.
        const int number = message[5] & 0x0f;
        return drums(number == 0 ? 9 : number < 10 ? number - 1 : number, message[7] != 0);
    }
    if (matches({0x43, kAny, 0x4c, 0x08, kAny, 0x07, kAny}) && message[4] < 16)
    {
        return drums(message[4], message[6] != 0);
    }
    return std::nullopt;
}

class TrackReader
{
public:
    TrackReader(Contents& contents, int64_t start) : m_contents(contents), m_time(start) { m_track.end = start; }

    void Read(std::span<const uint8_t> data)
    {
        constexpr uint32_t kNegative = 0x0fff0000; // some programs have written a pause of -4
        while (!data.empty() && !m_isFinished)
        {
            const uint32_t pause = TakeNumber(data);
            m_time += pause < kNegative ? pause : 0;
            if (data.empty())
            {
                break;
            }
            if ((data[0] & 0x80) != 0)
            {
                ReadStatus(data);
            }
            else if (m_status != 0) // the same kind of message as before
            {
                ReadMessageOfPart(m_status, data);
            }
            else
            {
                TakeByte(data);
            }
        }
        m_track.end = m_time;
        m_contents.end = std::max(m_contents.end, m_time);
        m_contents.tracks.push_back(std::move(m_track));
    }

private:
    void ReadStatus(std::span<const uint8_t>& data)
    {
        constexpr uint8_t kMessage = 0xf0;
        constexpr uint8_t kNote = 0xff; // about the piece, not for the synthesizer
        const uint8_t status = TakeByte(data);
        if (status < kMessage)
        {
            m_status = status;
            ReadMessageOfPart(status, data);
        }
        else if (status == kNote)
        {
            const uint8_t kind = TakeByte(data);
            const uint32_t size = TakeNumber(data);
            ReadNote(kind, Take(data, size));
        }
        else if (status == kMessage || status == 0xf7)
        {
            const uint32_t size = TakeNumber(data);
            if (const auto event = ReadMessage(Take(data, size), m_cable))
            {
                Add(*event);
            }
        }
    }

    void ReadMessageOfPart(uint8_t status, std::span<const uint8_t>& data)
    {
        using Kind = MidiEvent::Kind;
        MidiEvent event{.part = static_cast<uint8_t>(16 * m_cable + (status & 0x0f)),
                        .first = static_cast<uint8_t>(TakeByte(data) & 0x7f)};
        const uint8_t kind = status & 0xf0;
        const bool hasOneNumber = kind == 0xc0 || kind == 0xd0;
        event.second = hasOneNumber ? uint8_t{0} : static_cast<uint8_t>(TakeByte(data) & 0x7f);
        switch (kind)
        {
        case 0x80:
            event.kind = Kind::NoteOff;
            break;
        case 0x90:
            event.kind = event.second > 0 ? Kind::NoteOn : Kind::NoteOff;
            break;
        case 0xb0:
            event.kind = Kind::Controller;
            break;
        case 0xc0:
            event.kind = Kind::Program;
            break;
        case 0xe0:
            event.kind = Kind::PitchWheel;
            break;
        default: // how firmly a key is held
            return;
        }
        m_track.hasNotes = m_track.hasNotes || event.kind == Kind::NoteOn;
        Add(event);
    }

    void ReadNote(uint8_t kind, std::span<const uint8_t> content)
    {
        switch (kind)
        {
        case 0x01:
            m_track.texts.push_back({m_time, TextOf(content)});
            break;
        case 0x02:
            if (m_contents.copyright.empty())
            {
                m_contents.copyright = TextOf(content);
            }
            break;
        case 0x03:
            if (m_track.name.empty())
            {
                m_track.name = TextOf(content);
            }
            break;
        case 0x05:
            m_track.lyrics.push_back({m_time, TextOf(content)});
            break;
        case 0x21:
            m_cable = content.empty() ? uint8_t{0} : static_cast<uint8_t>(content[0] % kMidiCables);
            break;
        case 0x2f:
            m_isFinished = true;
            break;
        case 0x51:
            if (content.size() >= 3)
            {
                Add({.kind = MidiEvent::Kind::Tempo, .part = content[0], .first = content[1], .second = content[2]});
            }
            break;
        default:
            break;
        }
    }

    void Add(MidiEvent event)
    {
        event.time = m_time;
        m_contents.events.push_back(event);
    }

    Contents& m_contents;
    Track m_track;
    int64_t m_time;
    uint8_t m_status = 0; // of the last message for a part
    uint8_t m_cable = 0;
    bool m_isFinished = false;
};

// Turns the times of a file into ours. It has to be asked about later and later ones.
class Clock
{
public:
    explicit Clock(int division) noexcept
    {
        if (division < 0) // so many parts of a picture of a film, whatever the tempo is
        {
            constexpr int kDropFrame = 29; // American television has 30 in 1.001 seconds
            const int pictures = -(division >> 8);
            const bool isAmerican = pictures == kDropFrame;
            m_parts = std::max(1, (isAmerican ? 30 : pictures) * (division & 0xff));
            m_length = isAmerican ? kTicksPerSecond + kTicksPerSecond / 1000 : kTicksPerSecond;
            m_isFixed = true;
        }
        else
        {
            m_parts = std::max(1, division);
            m_length = int64_t{10} * kUsualTempo;
        }
    }

    int64_t TimeOf(int64_t time) const noexcept
    {
        const int64_t distance = av_rescale(std::max<int64_t>(time - m_start, 0), m_length, m_parts);
        const bool isTooLong = distance < 0 || distance > kLongest; // it is negative if there is no number for it
        return isTooLong ? kLongest : std::min(m_startTime + distance, kLongest);
    }

    void SetTempo(int64_t time, int microseconds) noexcept
    {
        if (!m_isFixed && microseconds > 0)
        {
            m_startTime = TimeOf(time);
            m_start = time;
            m_length = int64_t{10} * microseconds;
        }
    }

private:
    int64_t m_parts = 1;  // of a quarter note, or of a second
    int64_t m_length = 0; // how long all of them take
    int64_t m_start = 0;
    int64_t m_startTime = 0;
    bool m_isFixed = false;
};

constexpr std::string_view kTrack = "MTrk";
constexpr size_t kChunkHeader = 8; // the kind and the size

size_t FindTrack(std::span<const uint8_t> data) noexcept
{
    return static_cast<size_t>(std::ranges::search(data, kTrack).begin() - data.begin());
}

bool BeginsChunk(std::span<const uint8_t> data) noexcept
{
    const auto isLetter = [](uint8_t byte) { return byte >= 'A' && byte <= 'z'; };
    return data.size() >= kChunkHeader && std::ranges::all_of(data.first(4), isLetter);
}

Contents ReadTracks(std::span<const uint8_t> data, int format)
{
    constexpr int kSeparatePieces = 2;
    Contents contents;
    while (data.size() >= kChunkHeader)
    {
        const auto header = Take(data, kChunkHeader);
        size_t size = AV_RB32(header.data() + 4);
        // Old files have lost some bytes on their way through the network. Then a track ends where the next one begins.
        const bool isRight =
            size >= data.size() || data.size() - size < kChunkHeader || BeginsChunk(data.subspan(size));
        const auto content = Take(data, isRight && size <= data.size() ? size : FindTrack(data));
        if (Begins(header, kTrack))
        {
            TrackReader(contents, format == kSeparatePieces ? contents.end : 0).Read(content);
        }
    }
    return contents;
}

bool IsHeading(const MidiWord& word) noexcept
{
    return word.text.starts_with('@');
}

// Karaoke files have the words as texts, with a mark where a line begins. In others, texts are remarks, and the words
// are lyrics. Several tracks can have the same ones.
std::vector<MidiWord> ChooseWords(std::vector<Track>& tracks)
{
    if (tracks.empty())
    {
        return {};
    }
    const auto lyrics = std::ranges::max_element(tracks, {}, [](const Track& track) { return track.lyrics.size(); });
    const auto isKaraoke = [](const MidiWord& word) { return word.text.starts_with("@K"); };
    const auto beginsLine = [](const MidiWord& word) {
        return word.text.starts_with('/') || word.text.starts_with('\\');
    };
    const bool hasKaraoke = std::ranges::any_of(tracks, [&](const Track& track) {
        constexpr ptrdiff_t kCertain = 4;
        return std::ranges::any_of(track.texts, isKaraoke) ||
               std::ranges::count_if(track.texts, beginsLine) >= kCertain;
    });
    if (hasKaraoke)
    {
        for (Track& track : tracks)
        {
            std::erase_if(track.texts, IsHeading);
        }
        const auto texts = std::ranges::max_element(tracks, {}, [](const Track& track) { return track.texts.size(); });
        if (texts->texts.size() > lyrics->lyrics.size())
        {
            return std::move(texts->texts);
        }
    }
    return std::move(lyrics->lyrics);
}

// Whether a title says more than the name of the file. Many programs have one ready for those who do not enter any.
bool IsTitle(std::string_view text)
{
    constexpr std::string_view kNone[] = {
        "",       "all",     "bass",           "conduct",      "conductor", "control channel", "control track", "drums",
        "guitar", "hitbit",  "lyrics",         "master track", "midi",      "nameless",        "new title",     "piano",
        "seq-1",  "strings", "tempo track",    "track 0",      "track 1",   "untitled",        "untitled song", "vocal",
        "vocals", "voice",   "winjammer demo", "words"};
    const size_t begin = std::min(text.find_first_not_of(' '), text.size());
    std::string name(text.substr(begin, text.find_last_not_of(' ') + 1 - begin));
    std::ranges::transform(name, name.begin(), [](char letter) {
        return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 'a' - 'A') : letter;
    });
    return std::ranges::find(kNone, name) == std::end(kNone);
}

// Karaoke files begin with some lines about the song. Otherwise the name of the first track is that of the piece,
// unless it is that of an instrument.
void ReadTitle(const Contents& contents, MidiFile& file)
{
    constexpr std::string_view kTitle = "@T";
    for (const Track& track : contents.tracks)
    {
        for (const MidiWord& word : track.texts)
        {
            if (word.text.starts_with(kTitle))
            {
                std::string& text = file.title.empty() ? file.title : file.artist;
                if (text.empty())
                {
                    text = word.text.substr(kTitle.size());
                }
            }
        }
    }
    if (file.title.empty() && !contents.tracks.empty())
    {
        const Track& first = contents.tracks.front();
        if ((!first.hasNotes || contents.tracks.size() == 1) && IsTitle(first.name))
        {
            file.title = first.name;
        }
    }
}

// Files from Windows have the notes in a RIFF file, sometimes with a title of its own.
std::span<const uint8_t> OpenRiff(std::span<const uint8_t> data, MidiFile& file)
{
    std::span<const uint8_t> notes;
    Take(data, kMidiBeginning);
    while (data.size() >= kChunkHeader)
    {
        const auto header = Take(data, kChunkHeader);
        const size_t size = AV_RL32(header.data() + 4);
        auto content = Take(data, size);
        Take(data, size & 1);
        if (Begins(header, "data") && notes.empty())
        {
            notes = content;
        }
        else if (Begins(header, "LIST") && Begins(content, "INFO"))
        {
            Take(content, 4);
            while (content.size() >= kChunkHeader)
            {
                const auto name = Take(content, kChunkHeader);
                const size_t length = AV_RL32(name.data() + 4);
                const std::string text = TextOf(Take(content, length));
                Take(content, length & 1);
                std::string* const place = Begins(name, "INAM")   ? &file.title
                                           : Begins(name, "IART") ? &file.artist
                                           : Begins(name, "ICOP") ? &file.copyright
                                                                  : nullptr;
                if (place)
                {
                    *place = text;
                }
            }
        }
    }
    return notes;
}

// Whether every track ends where the next one begins.
bool IsIntact(std::span<const uint8_t> data) noexcept
{
    while (BeginsChunk(data))
    {
        const auto header = Take(data, kChunkHeader);
        const size_t size = AV_RB32(header.data() + 4);
        if (size > data.size())
        {
            return false;
        }
        Take(data, size);
    }
    return data.empty();
}

// Files that somebody has sent as a text have two bytes wherever there was the one for a new line.
std::vector<uint8_t> UndoTextMode(std::span<const uint8_t> data)
{
    for (size_t i = 0; i < data.size(); ++i)
    {
        if (data[i] == '\n' && (i == 0 || data[i - 1] != '\r'))
        {
            return {};
        }
    }
    std::vector<uint8_t> result;
    for (size_t i = 0; i < data.size(); ++i)
    {
        const bool isExtra = data[i] == '\r' && i + 1 < data.size() && data[i + 1] == '\n';
        if (!isExtra)
        {
            result.push_back(data[i]);
        }
    }
    return result;
}

template <typename Item>
void KeepInOrder(std::vector<Item>& items) noexcept
{
    for (size_t i = items.size(); i > 1; --i)
    {
        items[i - 2].time = std::min(items[i - 2].time, items[i - 1].time);
    }
}

// In damaged files nothing happens for hours, and then the song goes on, or something that is none.
void ShortenPauses(MidiFile& file)
{
    constexpr int64_t kLongestPause = 120 * kTicksPerSecond;
    constexpr int64_t kPause = 2 * kTicksPerSecond;
    int64_t last = 0; // as it was before
    int64_t change = 0;
    auto word = file.words.begin();
    for (MidiEvent& event : file.events)
    {
        const bool isNote = event.kind == MidiEvent::Kind::NoteOn || event.kind == MidiEvent::Kind::NoteOff;
        for (; word != file.words.end() && word->time < event.time; ++word)
        {
            word->time -= std::min(change, word->time);
        }
        if (isNote)
        {
            change += event.time - last > kLongestPause ? event.time - last - kPause : 0;
            last = event.time;
        }
        event.time -= change;
    }
    for (; word != file.words.end(); ++word)
    {
        word->time -= std::min(change, word->time);
    }
    // What was prepared during a pause is there before the note that ends it.
    KeepInOrder(file.events);
    KeepInOrder(file.words);
}

// The notes end some time after their keys. Many files have a pause at their end for that, but some have a very long
// one.
int64_t DurationOf(const std::vector<MidiEvent>& events, int64_t end) noexcept
{
    constexpr int64_t kShortest = 3 * kTicksPerSecond;
    constexpr int64_t kLongestEnd = 6 * kTicksPerSecond;
    const auto last = std::find_if(events.rbegin(), events.rend(), [](const MidiEvent& event) {
        return event.kind == MidiEvent::Kind::NoteOn || event.kind == MidiEvent::Kind::NoteOff;
    });
    const int64_t lastKey = last == events.rend() ? 0 : last->time;
    return std::clamp(end, lastKey + kShortest, lastKey + kLongestEnd);
}

} // namespace

bool IsMidi(std::span<const uint8_t> beginning) noexcept
{
    return Begins(beginning, "MThd") ||
           (Begins(beginning, "RIFF") && beginning.size() >= kMidiBeginning && Begins(beginning.subspan(8), "RMID"));
}

MidiFile ReadMidi(std::span<const uint8_t> data)
{
    constexpr size_t kHeader = 14;
    MidiFile file;
    const std::vector<uint8_t> repaired = IsIntact(data) ? std::vector<uint8_t>() : UndoTextMode(data);
    if (!repaired.empty() && IsIntact(repaired))
    {
        data = repaired;
    }
    if (Begins(data, "RIFF"))
    {
        data = OpenRiff(data, file);
    }
    THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, !Begins(data, "MThd") || data.size() < kHeader);
    const size_t firstTrack = FindTrack(data);
    THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, firstTrack < kHeader - 1 || firstTrack == data.size());
    // How finely a quarter note is divided comes last, also if a byte before it is missing.
    const bool isIntact = firstTrack >= kHeader;
    const int format = AV_RB16(data.data() + 8);
    const int division = static_cast<int16_t>(AV_RB16(data.data() + (isIntact ? kHeader : firstTrack) - 2));
    Contents contents = ReadTracks(data.subspan(firstTrack), format);

    if (file.title.empty())
    {
        ReadTitle(contents, file);
    }
    std::ranges::stable_sort(contents.events, {}, &MidiEvent::time);
    file.words = ChooseWords(contents.tracks);
    std::ranges::stable_sort(file.words, {}, &MidiWord::time);
    Clock clock(division);
    auto word = file.words.begin();
    const auto setTimesUpTo = [&](int64_t time) {
        for (; word != file.words.end() && word->time <= time; ++word)
        {
            word->time = clock.TimeOf(word->time);
        }
    };
    for (MidiEvent& event : contents.events)
    {
        const int64_t time = event.time;
        setTimesUpTo(time);
        event.time = clock.TimeOf(time);
        if (event.kind == MidiEvent::Kind::Tempo)
        {
            clock.SetTempo(time, event.part << 16 | event.first << 8 | event.second);
        }
    }
    setTimesUpTo(INT64_MAX);
    const int64_t end = clock.TimeOf(contents.end);

    std::erase_if(contents.events, [](const MidiEvent& event) { return event.kind == MidiEvent::Kind::Tempo; });
    file.events = std::move(contents.events);
    const auto isNote = [](const MidiEvent& event) { return event.kind == MidiEvent::Kind::NoteOn; };
    THROW_HR_IF(MF_E_INVALID_FILE_FORMAT, std::ranges::none_of(file.events, isNote));
    ShortenPauses(file);
    file.duration = DurationOf(file.events, end);
    if (file.copyright.empty())
    {
        file.copyright = std::move(contents.copyright);
    }
    return file;
}

} // namespace lc
