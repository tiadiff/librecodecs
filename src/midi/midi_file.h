#pragma once

// Reads MIDI files. They have no sound, but say which keys of which instruments are pressed when, and sometimes the
// words that are sung to it.

namespace lc
{

// For which synthesizers a file was made. They choose some of their sounds in different ways.
enum class MidiStandard : uint8_t
{
    General,
    General2,
    Roland,
    Yamaha,
};

struct MidiEvent
{
    enum class Kind : uint8_t
    {
        NoteOff, // the key
        NoteOn,  // the key, and how fast it was pressed
        Controller,
        Program,
        PitchWheel, // the lower and the upper seven bits
        Reset,      // the standard
        Volume,     // of everything
        Drums,      // whether the part plays them
        Tempo,      // only while a file is read
    };

    int64_t time = 0; // in units of 100 ns
    Kind kind = Kind::NoteOff;
    uint8_t part = 0; // there are 16 for each cable that would go to a synthesizer
    uint8_t first = 0;
    uint8_t second = 0;
};

constexpr int kMidiCables = 4;
constexpr int kMidiParts = 16 * kMidiCables;

// A piece of the words, often a syllable.
struct MidiWord
{
    int64_t time = 0;
    std::string text; // as it is in the file
};

struct MidiFile
{
    std::vector<MidiEvent> events; // in the order of their times
    std::vector<MidiWord> words;
    std::string title; // like the others, as it is in the file
    std::string artist;
    std::string copyright;
    int64_t duration = 0; // with the time that the last notes need to fade
};

// So much of the beginning is enough to see whether a file is one.
constexpr size_t kMidiBeginning = 12;
bool IsMidi(std::span<const uint8_t> beginning) noexcept;

// Throws MF_E_INVALID_FILE_FORMAT if there is nothing to play. Of a damaged file, everything that can be read counts.
MidiFile ReadMidi(std::span<const uint8_t> data);

} // namespace lc
