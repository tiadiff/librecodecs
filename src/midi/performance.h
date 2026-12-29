#pragma once

// Lets everybody play MIDI files who can play a Matroska file: what is read from this one looks like a recording of the
// piece, with its words as subtitles. The sound only comes into being when somebody asks for it.

#include "common/input_stream.h"

namespace lc
{

// Returns such a recording if a file has nothing but notes. Every other file stays as it is.
std::unique_ptr<InputStream> PerformNotes(std::unique_ptr<InputStream> file);

// Whether this is one of those. Then the size and the format of the sound say nothing about the file.
bool IsPerformance(const InputStream& stream) noexcept;

} // namespace lc
