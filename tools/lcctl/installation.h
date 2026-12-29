#pragma once

// What installing, removing and updating have in common.

#include "setup/registration.h"

#include <filesystem>
#include <string>

namespace lcctl
{

inline constexpr wchar_t kTool[] = L"lcctl.exe";

// Where the files of an installation go. One for all users can only be changed by administrators.
std::filesystem::path ProgramFolder(lc::Scope scope);

// The place in there for a new version, until it is installed.
inline constexpr wchar_t kUpdateFolder[] = L"Update";

bool IsElevated();

// Runs this program again as administrator, which Windows asks the user about. Returns its exit code.
int RunElevated(const std::wstring& arguments);

} // namespace lcctl
