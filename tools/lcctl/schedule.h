#pragma once

// What Windows does for an installation for all users without being asked. Both are tasks in the folder LibreCodecs of
// the Task Scheduler:
//   Update      looks for a new version once a day, with the rights of Windows itself
//   User setup  puts new formats on the lists of everybody who logs on, with the rights of that user; see
//               setup/user_setup.h

#include <filesystem>
#include <optional>
#include <string>

namespace lcctl
{

// Creates the tasks, or replaces those of another version. The one for updates only does something if it is active.
void Schedule(const std::filesystem::path& tool, bool isActive);

void Unschedule();

// Starts the setup for everybody who is logged on.
void StartUserSetup();

struct UpdateSchedule
{
    bool isActive = false;
    std::optional<SYSTEMTIME> lastTime; // in the time of this place
    HRESULT lastResult = S_OK;
};

// Nothing when there is no task.
std::optional<UpdateSchedule> ReadUpdateSchedule();

} // namespace lcctl
