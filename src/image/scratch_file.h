#pragma once

// Draws the stage of games that children have made with Scratch (.sb3, .sb2), as it is when somebody opens them.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

// Null when it is something else. Throws when it is damaged.
std::unique_ptr<PictureReader> OpenStage(const ZipFile& archive);

} // namespace lc
