#include "pch.h"

#include "schedule.h"
#include "common/guids.h"
#include "product.h"

#include <taskschd.h>
#include <wtsapi32.h>

#include <wil/resource.h> // again, for what the above allocates

namespace lcctl
{
namespace
{

constexpr wchar_t kFolder[] = L"LibreCodecs";
constexpr wchar_t kUpdateTask[] = L"Update";
constexpr wchar_t kUserTask[] = L"User setup";

// Windows and administrators may do everything with them, and everybody else may look at them.
constexpr wchar_t kRights[] = L"D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;BU)";

// The computer may be off at noon, or on battery all day. Not everybody asks GitHub at the same time.
constexpr wchar_t kUpdateDefinition[] = LR"(<?xml version="1.0"?>
<Task version="1.3" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Author>The LibreCodecs contributors</Author>
    <Description>Installs new versions of %PRODUCT% from GitHub. To turn this off, run as administrator: lcctl update --automatic off</Description>
  </RegistrationInfo>
  <Principals>
    <Principal id="System">
      <UserId>S-1-5-18</UserId>
      <RunLevel>HighestAvailable</RunLevel>
    </Principal>
  </Principals>
  <Triggers>
    <CalendarTrigger>
      <StartBoundary>2026-01-01T12:00:00</StartBoundary>
      <RandomDelay>PT4H</RandomDelay>
      <ScheduleByDay>
        <DaysInterval>1</DaysInterval>
      </ScheduleByDay>
    </CalendarTrigger>
  </Triggers>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <StartWhenAvailable>true</StartWhenAvailable>
    <ExecutionTimeLimit>PT1H</ExecutionTimeLimit>
  </Settings>
  <Actions Context="System">
    <Exec>
      <Command>%TOOL%</Command>
      <Arguments>update --scheduled</Arguments>
    </Exec>
  </Actions>
</Task>
)";

// It is a class in our library, because a program with a console would show its window for a moment. Windows creates it
// in a process of its own.
constexpr wchar_t kUserDefinition[] = LR"(<?xml version="1.0"?>
<Task version="1.3" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Author>The LibreCodecs contributors</Author>
    <Description>Lets Store apps and other programs of this user open the formats of %PRODUCT%, once after every new version.</Description>
  </RegistrationInfo>
  <Principals>
    <Principal id="Users">
      <GroupId>S-1-5-32-545</GroupId>
      <RunLevel>LeastPrivilege</RunLevel>
    </Principal>
  </Principals>
  <Triggers>
    <LogonTrigger>
      <Delay>PT30S</Delay>
    </LogonTrigger>
  </Triggers>
  <Settings>
    <MultipleInstancesPolicy>Parallel</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <ExecutionTimeLimit>PT5M</ExecutionTimeLimit>
  </Settings>
  <Actions Context="Users">
    <ComHandler>
      <ClassId>%CLASS%</ClassId>
    </ComHandler>
  </Actions>
</Task>
)";

std::wstring EscapeXml(std::wstring_view text)
{
    std::wstring result;
    for (const wchar_t character : text)
    {
        result += character == L'&'   ? std::wstring(L"&amp;")
                  : character == L'<' ? std::wstring(L"&lt;")
                                      : std::wstring(1, character);
    }
    return result;
}

std::wstring FillIn(std::wstring text, std::wstring_view name, std::wstring_view value)
{
    const size_t position = text.find(name);
    THROW_HR_IF(E_UNEXPECTED, position == std::wstring::npos);
    return text.replace(position, name.size(), EscapeXml(value));
}

wil::com_ptr<ITaskFolder> OpenRoot()
{
    const auto service = wil::CoCreateInstance<TaskScheduler, ITaskService>();
    const wil::unique_variant none;
    THROW_IF_FAILED(service->Connect(none, none, none, none));
    wil::com_ptr<ITaskFolder> root;
    THROW_IF_FAILED(service->GetFolder(wil::make_bstr(L"\\").get(), &root));
    return root;
}

// Null when there is none, or it cannot be seen.
wil::com_ptr<ITaskFolder> OpenFolder()
{
    wil::com_ptr<ITaskFolder> folder;
    OpenRoot()->GetFolder(wil::make_bstr(kFolder).get(), &folder);
    return folder;
}

wil::com_ptr<ITaskFolder> CreateFolder()
{
    if (auto folder = OpenFolder())
    {
        return folder;
    }
    wil::com_ptr<ITaskFolder> folder;
    THROW_IF_FAILED(OpenRoot()->CreateFolder(wil::make_bstr(kFolder).get(), wil::unique_variant(), &folder));
    return folder;
}

wil::com_ptr<IRegisteredTask> FindTask(ITaskFolder* folder, const wchar_t* name)
{
    wil::com_ptr<IRegisteredTask> task;
    if (folder)
    {
        folder->GetTask(wil::make_bstr(name).get(), &task);
    }
    return task;
}

bool IsActive(IRegisteredTask* task)
{
    VARIANT_BOOL isEnabled = VARIANT_FALSE;
    return SUCCEEDED(task->get_Enabled(&isEnabled)) && isEnabled != VARIANT_FALSE;
}

void Register(ITaskFolder* folder, const wchar_t* name, const std::wstring& definition, TASK_LOGON_TYPE logon,
              bool isActive)
{
    wil::unique_variant rights;
    rights.vt = VT_BSTR;
    rights.bstrVal = wil::make_bstr(kRights).release();
    const wil::unique_variant none;
    wil::com_ptr<IRegisteredTask> task;
    THROW_IF_FAILED(folder->RegisterTask(wil::make_bstr(name).get(), wil::make_bstr(definition.c_str()).get(),
                                         TASK_CREATE_OR_UPDATE | (isActive ? 0 : TASK_DISABLE), none, none, logon,
                                         rights, &task));
}

} // namespace

void Schedule(const std::filesystem::path& tool, bool isActive)
{
    const auto folder = CreateFolder();
    std::wstring update = FillIn(kUpdateDefinition, L"%PRODUCT%", kProductName);
    update = FillIn(std::move(update), L"%TOOL%", tool.wstring());
    Register(folder.get(), kUpdateTask, update, TASK_LOGON_SERVICE_ACCOUNT, isActive);

    wil::unique_cotaskmem_string handler;
    THROW_IF_FAILED(StringFromCLSID(lc::CLSID_UserSetup, &handler));
    std::wstring setup = FillIn(kUserDefinition, L"%PRODUCT%", kProductName);
    setup = FillIn(std::move(setup), L"%CLASS%", handler.get());
    Register(folder.get(), kUserTask, setup, TASK_LOGON_GROUP, true);
}

void Unschedule()
{
    if (const auto folder = OpenFolder())
    {
        folder->DeleteTask(wil::make_bstr(kUpdateTask).get(), 0);
        folder->DeleteTask(wil::make_bstr(kUserTask).get(), 0);
        OpenRoot()->DeleteFolder(wil::make_bstr(kFolder).get(), 0); // refuses if somebody else has put something there
    }
}

void StartUserSetup()
{
    const auto task = FindTask(OpenFolder().get(), kUserTask);
    THROW_HR_IF_NULL(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), task);
    wil::unique_wtsmem_ptr<WTS_SESSION_INFOW> sessions;
    DWORD count = 0;
    THROW_IF_WIN32_BOOL_FALSE(WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, wil::out_param(sessions), &count));
    for (const WTS_SESSION_INFOW& session : std::span(sessions.get(), count))
    {
        // Somebody may be logged on although another person is using the computer now. The first one is for services.
        if (session.SessionId != 0 && (session.State == WTSActive || session.State == WTSDisconnected))
        {
            const wil::unique_variant none;
            wil::com_ptr<IRunningTask> running;
            LOG_IF_FAILED_MSG(
                task->RunEx(none, TASK_RUN_USE_SESSION_ID, static_cast<LONG>(session.SessionId), nullptr, &running),
                "session %lu", session.SessionId);
        }
    }
}

std::optional<UpdateSchedule> ReadUpdateSchedule()
{
    const auto task = FindTask(OpenFolder().get(), kUpdateTask);
    if (!task)
    {
        return std::nullopt;
    }
    UpdateSchedule schedule{.isActive = IsActive(task.get())};
    DATE time = 0;
    SYSTEMTIME converted{};
    LONG result = 0;
    if (SUCCEEDED(task->get_LastTaskResult(&result)) && result != SCHED_S_TASK_HAS_NOT_RUN &&
        result != SCHED_S_TASK_RUNNING && SUCCEEDED(task->get_LastRunTime(&time)) &&
        VariantTimeToSystemTime(time, &converted))
    {
        schedule.lastTime = converted;
        schedule.lastResult = result;
    }
    return schedule;
}

} // namespace lcctl
