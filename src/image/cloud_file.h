#pragma once

// Reads clouds of points, which laser scanners, drones, cars and some phones make: .las, .pcd, and texts with a line
// for every point (.pts, .xyz).

#include "image/model_file.h"

namespace lc
{

// Nothing if it is something else, which only the name says in case of a text. Throws when a part is missing.
std::optional<Model> ReadCloud(InputStream& input, const wchar_t* name);

} // namespace lc
