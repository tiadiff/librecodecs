#pragma once

// Store apps run in a sandbox. It only reaches what the rights of a file or key say about app packages.

#include <filesystem>

namespace lc
{

// Let sandboxed processes read a folder and everything in it, or a key of the registry. The key has to be open for
// reading and with WRITE_DAC.
void AllowSandboxedProcesses(const std::filesystem::path& folder);
void AllowSandboxedProcesses(HKEY key);

} // namespace lc
