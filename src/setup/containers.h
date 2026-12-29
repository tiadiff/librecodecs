#pragma once

// The file types LibreCodecs opens itself, because Windows has no media source for them.

namespace lc
{

struct Container
{
    const wchar_t* extension; // with the dot
    const wchar_t* mimeType;
    const wchar_t* displayName;
    bool isVideo;
    // Other kinds of files have the same extension, too. Players can open ours, but Explorer does not take all of them
    // for films or music.
    bool isShared = false;
};

std::span<const Container> Containers() noexcept;

// The extensions and MIME types of the files Windows opens itself, but where we are asked whether it can play what is
// inside, see source/rescue.h.
std::span<const wchar_t* const> RescuedTypes() noexcept;

} // namespace lc
