#pragma once

// Read-only diagnostics for lcctl probe. The location of the picture does not say where it was decoded.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lcctl
{

struct VideoEngine
{
    std::wstring instance;
    std::wstring adapter;
    uint64_t ticks = 0;
};

using VideoEngines = std::optional<std::vector<VideoEngine>>;
VideoEngines ReadVideoEngines() noexcept;
void ShowVideoEngines(const VideoEngines& before, const VideoEngines& after);
std::optional<uint64_t> CpuTime() noexcept;

} // namespace lcctl
