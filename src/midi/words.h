#pragma once

// Puts the words of a song together from their pieces, and finds out how long each piece is sung.

#include "midi/midi_file.h"

namespace lc
{

struct Syllable
{
    int64_t begin = 0;
    int64_t end = 0;   // not after the next one begins
    size_t length = 0; // of its text
};

struct SongLine
{
    std::wstring text;
    std::vector<Syllable> syllables; // at least one. Together they are all of the text.
};

std::vector<SongLine> ReadLines(const MidiFile& song);

} // namespace lc
