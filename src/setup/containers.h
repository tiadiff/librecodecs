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
};

std::span<const Container> Containers() noexcept;

} // namespace lc
