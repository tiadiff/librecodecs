#include "pch.h"

#include "midi/words.h"
#include "common/ffmpeg.h"
#include "common/text.h"

namespace lc
{
namespace
{

constexpr int64_t kNear = kTicksPerSecond / 20; // a note and its word can be written so far apart

struct Piece
{
    int64_t time = 0;
    size_t end = 0; // of its text in the line
};

struct Line
{
    std::string text; // as it is in the file
    std::vector<Piece> pieces;
};

bool IsBlank(char character) noexcept
{
    return character == ' ' || character == '\t';
}

bool IsBreak(char character) noexcept
{
    return character == '\r' || character == '\n';
}

// Whether the pieces have the spaces between the words with them. In some files each piece is a word.
bool HasSpaces(std::span<const MidiWord> words) noexcept
{
    return std::ranges::any_of(words, [](const MidiWord& word) {
        return !word.text.empty() && (IsBlank(word.text.front()) || IsBlank(word.text.back()));
    });
}

class LineMaker
{
public:
    explicit LineMaker(bool hasSpaces) : m_hasSpaces(hasSpaces) {}

    void Add(const MidiWord& word)
    {
        constexpr int64_t kPause = 4 * kTicksPerSecond;
        constexpr size_t kWide = 40; // characters, for files that do not say where a line ends
        std::string_view text = word.text;
        while (text.starts_with('/') || text.starts_with('\\'))
        {
            Finish();
            text.remove_prefix(1);
        }
        const bool isLong = m_line.text.size() > kWide && !text.empty() && (IsBlank(text.front()) || !m_isInWord);
        if (isLong || (!m_line.pieces.empty() && word.time > m_line.pieces.back().time + kPause))
        {
            Finish();
        }
        bool isNew = true;
        for (const char character : text)
        {
            if (IsBreak(character))
            {
                Finish();
                isNew = true;
            }
            else if (!m_line.text.empty() || !IsBlank(character))
            {
                if (isNew)
                {
                    m_line.pieces.push_back({.time = word.time});
                    isNew = false;
                }
                m_line.text += character;
                m_line.pieces.back().end = m_line.text.size();
            }
        }
        EndPiece();
    }

    std::vector<Line> Take()
    {
        Finish();
        return std::move(m_lines);
    }

private:
    // A syllable in the middle of a word has a hyphen at its end.
    void EndPiece()
    {
        std::string& text = m_line.text;
        m_isInWord = text.size() > 1 && text.back() == '-' && !IsBlank(text[text.size() - 2]);
        if (text.empty())
        {
            return;
        }
        if (m_isInWord)
        {
            text.pop_back();
        }
        else if (!m_hasSpaces)
        {
            text += ' ';
        }
        m_isInWord = m_isInWord || (m_hasSpaces && !IsBlank(text.back()));
        m_line.pieces.back().end = text.size();
    }

    void Finish()
    {
        std::string& text = m_line.text;
        while (!text.empty() && IsBlank(text.back()))
        {
            text.pop_back();
        }
        if (!text.empty())
        {
            m_lines.push_back(std::move(m_line));
        }
        m_line = {};
        m_isInWord = false;
    }

    const bool m_hasSpaces;
    std::vector<Line> m_lines;
    Line m_line;
    bool m_isInWord = false;
};

SongLine Convert(const Line& line)
{
    constexpr size_t kLongest = 200; // nobody can read more than that
    SongLine result{.text = ToWide(line.text.c_str()).substr(0, kLongest)};
    size_t begin = 0;
    for (const Piece& piece : line.pieces)
    {
        const bool isLast = &piece == &line.pieces.back();
        const size_t length = isLast ? line.text.size() : piece.end;
        const size_t end = std::min(ToWide(line.text.substr(0, length).c_str()).size(), result.text.size());
        if (end > begin)
        {
            result.syllables.push_back({.begin = piece.time, .end = piece.time, .length = end - begin});
            begin = end;
        }
    }
    return result;
}

struct Note
{
    int64_t begin = 0;
    int64_t end = 0;
};

// The notes of a part, one after the other. Those that begin at the same time count as one.
std::vector<Note> NotesOf(const MidiFile& song, int part)
{
    std::vector<Note> notes;
    std::array<size_t, 128> pressed;
    pressed.fill(SIZE_MAX);
    for (const MidiEvent& event : song.events)
    {
        const bool begins = event.kind == MidiEvent::Kind::NoteOn;
        if (event.part != part || (!begins && event.kind != MidiEvent::Kind::NoteOff))
        {
            continue;
        }
        size_t& note = pressed[event.first % pressed.size()];
        if (note != SIZE_MAX)
        {
            notes[note].end = std::max(notes[note].end, event.time);
            note = SIZE_MAX;
        }
        if (begins)
        {
            if (notes.empty() || event.time > notes.back().begin + kNear / 5)
            {
                notes.push_back({event.time, event.time});
            }
            note = notes.size() - 1;
        }
    }
    return notes;
}

// The notes that are sung. Files with words mostly have a part for them, with a note for nearly every piece.
std::vector<Note> FindMelody(const MidiFile& song)
{
    constexpr int kDrums = 9;
    constexpr double kLeast = 0.6;
    std::vector<Note> melody;
    double best = kLeast;
    for (int part = 0; part < kMidiParts; ++part)
    {
        const std::vector<Note> notes = part % 16 == kDrums ? std::vector<Note>() : NotesOf(song, part);
        size_t found = 0;
        size_t useful = 0; // notes, while somebody sings
        auto word = song.words.begin();
        for (const Note& note : notes)
        {
            word = std::find_if(word, song.words.end(),
                                [&](const MidiWord& each) { return each.time >= note.begin - kNear; });
            const bool isSung = word != song.words.end() && word->time <= note.begin + kNear;
            found += isSung;
            useful += note.begin >= song.words.front().time - kNear && note.begin <= song.words.back().time + kNear;
            word += isSung;
        }
        const double share = 2.0 * static_cast<double>(found) / static_cast<double>(useful + song.words.size());
        if (share > best)
        {
            best = share;
            melody = notes;
        }
    }
    return melody;
}

// Without a melody, nobody knows how long a word is before a pause.
void FindEnds(std::vector<SongLine>& lines, const std::vector<Note>& melody)
{
    constexpr int64_t kUsual = kTicksPerSecond;
    constexpr int64_t kShortest = kTicksPerSecond / 10;
    std::vector<Syllable*> syllables;
    for (SongLine& line : lines)
    {
        for (Syllable& syllable : line.syllables)
        {
            syllables.push_back(&syllable);
        }
    }
    auto note = melody.begin();
    for (size_t i = 0; i < syllables.size(); ++i)
    {
        Syllable& syllable = *syllables[i];
        const int64_t next = i + 1 < syllables.size() ? syllables[i + 1]->begin : INT64_MAX;
        int64_t end = syllable.begin;
        note = std::find_if(note, melody.end(), [&](const Note& each) { return each.begin >= syllable.begin - kNear; });
        for (; note != melody.end() && note->begin < next - kNear; ++note)
        {
            const bool belongs = note->begin <= syllable.begin + kNear || note->begin <= end + kNear;
            end = belongs ? std::max(end, note->end) : end;
        }
        end = end == syllable.begin ? syllable.begin + kUsual : std::max(end, syllable.begin + kShortest);
        syllable.end = end + kShortest > next ? next : end;
    }
}

} // namespace

std::vector<SongLine> ReadLines(const MidiFile& song)
{
    LineMaker maker(HasSpaces(song.words));
    for (const MidiWord& word : song.words)
    {
        maker.Add(word);
    }
    std::vector<SongLine> lines;
    for (const Line& line : maker.Take())
    {
        SongLine converted = Convert(line);
        if (!converted.syllables.empty())
        {
            lines.push_back(std::move(converted));
        }
    }
    if (!lines.empty())
    {
        FindEnds(lines, FindMelody(song));
    }
    return lines;
}

} // namespace lc
