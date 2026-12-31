#pragma once

// Draws texts whose format is written with a few signs: Markdown (.md), as programmers and many programs for notes
// write it, and notebooks of Jupyter (.ipynb), in which such texts stand between programs and what these have found
// out.

#include "image/picture_reader.h"

#include <span>
#include <string>
#include <vector>

namespace lc
{

// Only the ending of the name says what it is.
bool IsMarkdown(std::span<const uint8_t> beginning, const wchar_t* name) noexcept;
std::unique_ptr<PictureReader> OpenMarkdown(const std::vector<uint8_t>& file);

bool IsNotebook(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenNotebook(const std::vector<uint8_t>& file);

// The same text for a browser
std::string FromMarkdown(std::string_view text);

} // namespace lc
