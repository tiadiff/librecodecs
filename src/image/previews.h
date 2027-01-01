#pragma once

// Many programs put a picture of what is inside into their files, so that people recognise them: drawings, models,
// books, documents of a Mac. Explorer only shows it on computers that have the program. The others see white sheets.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lc
{

// The finished picture that painting programs store beside the layers. Throws when there is none.
std::unique_ptr<PictureReader> OpenPainting(InputStream& input);

// The picture in the file of another program. Null if nobody knows what kind of file it is. Throws when there is none.
// Some kinds can only be told apart by the name of the file. If the picture in a document is smaller than what is
// wanted, the document is drawn. 0 means that it is always large enough.
std::unique_ptr<PictureReader> OpenPreview(InputStream& input, const wchar_t* name = nullptr, int size = 0);

} // namespace lc
