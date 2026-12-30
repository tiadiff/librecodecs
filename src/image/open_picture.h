#pragma once

// Finds out what kind of picture a file is, and opens it with what reads this kind.

#include "common/input_stream.h"
#include "image/picture_formats.h"
#include "image/picture_reader.h"

namespace lc
{

// Tells by the first bytes which of the formats it is. Returns null if it is none of them.
const PictureFormat* FindPictureFormat(std::span<const PictureFormat> formats, InputStream& input);
const PictureFormat* FindPictureFormat(InputStream& input);

// Throws when there is no picture in the file. Whoever only needs a small one says so: then a raw photo does not have
// to be larger than that.
std::unique_ptr<PictureReader> OpenPicture(const PictureFormat& format, std::unique_ptr<InputStream> input,
                                           int maxSize = 0);

// The same for one that is inside of another file. Throws if nobody knows it.
std::unique_ptr<PictureReader> OpenPicture(std::span<const uint8_t> file);

} // namespace lc
