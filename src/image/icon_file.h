#pragma once

// Shows the icons of programs for other computers: those of a Mac (.icns), and of games for the Nintendo DS (.nds) and
// newer consoles.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lc
{

bool IsMacIcon(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenMacIcon(std::span<const uint8_t> file);

// Where the icon of a game begins. 0 if it is something else.
uint32_t FindGameIcon(std::span<const uint8_t> beginning) noexcept;
constexpr size_t kGameIconSize = 0x240;
std::unique_ptr<PictureReader> OpenGameIcon(std::span<const uint8_t> icon);

// Games and programs for the PSP (.pbp), the Nintendo 3DS (.cia, .3dsx) and the Switch (.nro). Those for the
// PlayStation Vita are archives.
bool IsConsoleGame(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenConsoleGame(AVIOContext* file);

} // namespace lc
