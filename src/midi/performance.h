#pragma once

// Lets everybody play MIDI files who can play a Matroska file: what is read from this one looks like a recording of the
// piece. If it has words, that is a film which shows them. Both only come into being when somebody asks for them.

#include "common/input_stream.h"

namespace lc
{

// Returns such a recording if a file has nothing but notes. Every other file stays as it is.
std::unique_ptr<InputStream> PerformNotes(std::unique_ptr<InputStream> file, bool withPictures);

// Whether this is one of those. Then the size and the format of the sound say nothing about the file.
bool IsPerformance(const InputStream& stream) noexcept;

} // namespace lc
