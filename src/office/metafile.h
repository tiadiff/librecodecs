#pragma once

// Pictures that Windows has recorded as a list of what it has drawn (.wmf, .emf). Office likes them.

#include "image/picture_reader.h"

namespace lc
{

bool IsMetafile(std::span<const uint8_t> file) noexcept;

// The longer side gets this length. It is transparent where nothing is drawn.
Picture DrawMetafile(std::span<const uint8_t> file, int size);

// It can be packed. If it shows a page, there is white paper behind it.
std::unique_ptr<PictureReader> OpenMetafile(std::span<const uint8_t> file, bool isOnPaper = false);

// Windows takes a while to begin and to end drawing what newer programs have recorded. As long as somebody has one of
// these, it only does so once, however many pictures there are in a document, and not at all if there are none.
class MetafileSession
{
public:
    MetafileSession();
    ~MetafileSession();
    MetafileSession(const MetafileSession&) = delete;
    MetafileSession& operator=(const MetafileSession&) = delete;
};

} // namespace lc
