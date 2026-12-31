#pragma once

// Shows what is in the files that people who make games give to each other: packages of Unity (.unitypackage), and the
// single things in a project of Unreal Engine (.uasset). Both programs put small pictures into them.

#include "image/picture_reader.h"

#include "common/ffmpeg.h"

namespace lc
{

bool IsUnrealAsset(std::span<const uint8_t> beginning) noexcept;
// Throws when there is no picture. Programs and sounds have none.
std::unique_ptr<PictureReader> OpenUnrealAsset(std::span<const uint8_t> file);

// The beginning has to be long enough for the first name in the archive.
bool IsUnityPackage(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenUnityPackage(AVIOContext* file);

} // namespace lc
