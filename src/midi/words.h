#pragma once

// Makes subtitles out of the words of a song.

#include "midi/midi_file.h"

namespace lc
{

struct WordLine
{
    int64_t begin = 0;
    int64_t end = 0;
    std::string text; // UTF-8, with the tags of SRT
};

// What is sung is in bold, and below it is the line after it.
std::vector<WordLine> ToLines(std::span<const MidiWord> words, int64_t duration);

} // namespace lc
