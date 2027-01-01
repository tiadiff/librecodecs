#include "pch.h"

#include "commands.h"
#include "installation.h"
#include "schedule.h"
#include "setup/permissions.h"
#include "setup/registration.h"
#include "setup/support.h"
#include "store_apps.h"

#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wil/registry.h>
#include <wil/token_helpers.h>

#include <cstdio>
#include <fstream>

namespace lcctl
{
namespace
{

using lc::Scope;
namespace fs = std::filesystem;

constexpr wchar_t kLibrary[] = L"librecodecs.dll";

// Everything that belongs to LibreCodecs, relative to its folder.
constexpr const wchar_t* kProgramFiles[] = {
    kLibrary, kTool, L"x86\\librecodecs.dll", L"LICENSE.txt", L"THIRD-PARTY-NOTICES.txt",
};
// What version 0.1.0 has added for Store apps.
constexpr const wchar_t* kOldFiles[] = {
    L"AppxManifest.xml",
    L"Assets\\Logo.png",
    L"microsoft.system.package.metadata",
};

// Makes LibreCodecs appear in the list of installed apps.
constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LibreCodecs";

HKEY RootOf(Scope scope)
{
    return scope == Scope::AllUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

const wchar_t* Describe(Scope scope)
{
    return scope == Scope::AllUsers ? L"all users" : L"this user";
}

fs::path ToolPath()
{
    return wil::GetModuleFileNameW<wil::unique_cotaskmem_string>(nullptr).get();
}

// Deletes a file. One that a program is using, such as this one, cannot be deleted but moved, so it goes to the
// folder for temporary files.
void DeleteOrMoveAway(const fs::path& file)
{
    static int counter = 0;
    DWORD reason = 0;
    // A reader can also have the file open without FILE_SHARE_DELETE for a moment. Then neither operation works.
    for (const DWORD delay : {0u, 25u, 50u, 100u, 200u, 400u, 800u})
    {
        if (delay != 0)
        {
            Sleep(delay);
        }
        std::error_code error;
        fs::remove(file, error);
        if (!error) // also if the file was not there
        {
            return;
        }
        const std::wstring name =
            L"librecodecs-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(counter++) + L".old";
        const fs::path away = fs::temp_directory_path() / name;
        if (MoveFileExW(file.c_str(), away.c_str(), 0))
        {
            // Windows deletes it at the next start if an administrator asks for that. The files of a normal user can be
            // deleted by that user, and are when Windows cleans up.
            MoveFileExW(away.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            return;
        }
        reason = GetLastError();
        if (reason != ERROR_SHARING_VIOLATION && reason != ERROR_ACCESS_DENIED && reason != ERROR_LOCK_VIOLATION &&
            reason != ERROR_ALREADY_EXISTS && reason != ERROR_FILE_EXISTS)
        {
            break; // on another drive, for example
        }
    }
    fwprintf(stderr, L"%ls could not be deleted or moved (Windows error %lu).\n", file.c_str(), reason);
}

void DeleteFolderIfEmpty(const fs::path& folder)
{
    std::error_code error;
    fs::remove(folder, error); // refuses to delete anything else
}

void DeleteOldFiles(const fs::path& folder)
{
    for (const wchar_t* file : kOldFiles)
    {
        DeleteOrMoveAway(folder / file);
    }
    DeleteFolderIfEmpty(folder / L"Assets");
}

void DeleteProgram(const fs::path& folder)
{
    for (const wchar_t* file : kProgramFiles)
    {
        DeleteOrMoveAway(folder / file);
    }
    std::error_code error;
    fs::remove_all(folder / kUpdateFolder, error); // there is one if an update was interrupted
    DeleteOldFiles(folder);
    DeleteFolderIfEmpty(folder / L"x86");
    DeleteFolderIfEmpty(folder);
}

// Unlike fs::copy_file(), this does not take along that a file comes from the internet. Windows would warn about
// LibreCodecs every time then, even when it is removed.
void CopyContent(const fs::path& source, const fs::path& target)
{
    std::ifstream input(source, std::ios::binary);
    std::ofstream output(target, std::ios::binary | std::ios::trunc);
    output << input.rdbuf();
    THROW_HR_IF_MSG(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), !input || !output.flush(), "cannot copy %ls",
                    source.c_str());
}

// Only replaces the files that are there when it has all of the new ones. An update that nobody is watching must not
// leave half of a version behind because the disk is full, for example.
void CopyProgram(const fs::path& source, const fs::path& target)
{
    std::vector<std::pair<fs::path, fs::path>> files; // the new ones, and their final names
    const auto cleanUp = wil::scope_exit([&] {
        for (const auto& [file, name] : files)
        {
            std::error_code error;
            fs::remove(file, error);
        }
    });
    for (const wchar_t* file : kProgramFiles)
    {
        if (fs::exists(source / file))
        {
            const fs::path name = target / file;
            fs::create_directories(name.parent_path());
            files.emplace_back(name.wstring() + L".new", name);
            CopyContent(source / file, files.back().first);
        }
    }
    for (const auto& [file, name] : files)
    {
        DeleteOrMoveAway(name);
        fs::rename(file, name);
    }
}

// Nothing is replaced by a library that this version of Windows cannot load.
void CheckLibrary(const fs::path& library)
{
    const wil::unique_hmodule module(
        LoadLibraryExW(library.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32));
    THROW_LAST_ERROR_IF_NULL_MSG(module, "cannot load %ls", library.c_str());
}

bool HasLoaded(HANDLE process, const fs::path& library)
{
    HMODULE modules[1024];
    DWORD size = 0;
    if (!EnumProcessModulesEx(process, modules, sizeof(modules), &size, LIST_MODULES_ALL))
    {
        return false;
    }
    const auto found = std::span(modules).first(std::min<size_t>(size / sizeof(HMODULE), ARRAYSIZE(modules)));
    return std::ranges::any_of(found, [&](HMODULE module) {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameExW(process, module, path, ARRAYSIZE(path));
        return CompareStringOrdinal(path, -1, library.c_str(), -1, TRUE) == CSTR_EQUAL;
    });
}

// Explorer leaves it to processes of their own to make thumbnails, and we do the same with everything else that is in
// the files. The one for thumbnails goes on with the library it has loaded while any folder is open, which can be for
// days. When it has ended, Explorer starts it again.
void EndHelpers(const fs::path& library)
{
    const wil::unique_tool_help_snapshot snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL more = Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry))
    {
        if (_wcsicmp(entry.szExeFile, L"dllhost.exe") != 0)
        {
            continue;
        }
        constexpr DWORD kRights = PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_TERMINATE | SYNCHRONIZE;
        const wil::unique_process_handle process(OpenProcess(kRights, FALSE, entry.th32ProcessID));
        if (process && HasLoaded(process.get(), library) && TerminateProcess(process.get(), 0))
        {
            // TerminateProcess only asks. Give Windows time to release the library before trying to remove it.
            WaitForSingleObject(process.get(), 2000);
        }
    }
}

void ListAsInstalledApp(Scope scope, const fs::path& folder)
{
    wil::unique_hkey key;
    THROW_IF_WIN32_ERROR(RegCreateKeyExW(RootOf(scope), kUninstallKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                                         KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key, nullptr));
    const std::wstring tool = (folder / kTool).wstring();
    const std::pair<const wchar_t*, std::wstring> texts[] = {
        {L"DisplayName", kProductName},
        {L"DisplayVersion", _CRT_WIDE(LIBRECODECS_VERSION)},
        {L"Publisher", L"The LibreCodecs contributors"},
        {L"DisplayIcon", tool},
        {L"InstallLocation", folder.wstring()},
        {L"UninstallString", L"\"" + tool + L"\" uninstall" + (scope == Scope::AllUsers ? L" --all-users" : L"")},
        {L"URLInfoAbout", L"https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS"},
    };
    for (const auto& [name, value] : texts)
    {
        wil::reg::set_value_string(key.get(), name, value.c_str());
    }
    uintmax_t size = 0;
    for (const wchar_t* file : kProgramFiles)
    {
        std::error_code error;
        const uintmax_t fileSize = fs::file_size(folder / file, error);
        size += error ? 0 : fileSize;
    }
    wil::reg::set_value_dword(key.get(), L"EstimatedSize", static_cast<DWORD>(size / 1024));
    wil::reg::set_value_dword(key.get(), L"NoModify", 1);
    wil::reg::set_value_dword(key.get(), L"NoRepair", 1);
}

// The Task Scheduler runs updates like this. Nobody is there who could use what belongs to a single user.
bool IsWindowsItself()
{
    return wil::test_token_membership(nullptr, SECURITY_NT_AUTHORITY, SECURITY_LOCAL_SYSTEM_RID);
}

// Whoever has turned automatic updates off keeps that with a new version.
void ScheduleUpdates(const fs::path& folder, bool isWanted)
{
    try
    {
        const auto previous = ReadUpdateSchedule();
        Schedule(folder / kTool, isWanted && (!previous || previous->isActive));
    }
    catch (...)
    {
        LOG_CAUGHT_EXCEPTION(); // LibreCodecs works without them
        fwprintf(stderr, L"The Task Scheduler of Windows does not work, so there are no automatic updates.\n");
    }
}

// The part that needs the rights for the scope.
void InstallProgram(Scope scope, const fs::path& source, const fs::path& folder, bool withUpdates)
{
    CheckLibrary(source / kLibrary);
    if (folder != source)
    {
        CopyProgram(source, folder);
        DeleteOldFiles(folder);
    }
    lc::AllowSandboxedProcesses(folder); // which are allowed to read the programs of all users, but not those of one
    lc::Registration registration{.library = folder / kLibrary, .subtypes = lc::SubtypesToAdd()};
    if (fs::exists(folder / L"x86" / kLibrary))
    {
        registration.library32 = folder / L"x86" / kLibrary;
    }
    lc::Register(scope, registration);
    ListAsInstalledApp(scope, folder);
    EndHelpers(registration.library);
    if (scope == Scope::AllUsers)
    {
        ScheduleUpdates(folder, withUpdates);
    }
}

void UninstallProgram(Scope scope)
{
    if (scope == Scope::AllUsers)
    {
        try
        {
            Unschedule();
        }
        CATCH_LOG();
    }
    const auto library = lc::RegisteredLibrary(scope);
    lc::Unregister(scope);
    RegDeleteKeyExW(RootOf(scope), kUninstallKey, KEY_WOW64_64KEY, 0);
    if (library)
    {
        EndHelpers(*library);
    }
    // Only the folder we have created ourselves; a build folder stays.
    if (library && library->parent_path() == ProgramFolder(scope))
    {
        DeleteProgram(library->parent_path());
    }
}

// What Windows keeps for every user separately, even if LibreCodecs is there for all of them.
void SetUpForUser(Scope scope)
{
    lc::Approve(scope, lc::SubtypesToApprove());
    if (scope == Scope::AllUsers)
    {
        const auto updates = ReadUpdateSchedule();
        wprintf(L"Store apps, like the media player of Windows 11, can use it too. Other users of this computer\n"
                L"have to log on again for that.\n"
                L"%ls\n",
                updates && updates->isActive
                    ? L"New versions are installed automatically. To turn that off: lcctl update --automatic off"
                    : L"New versions are not installed automatically. To turn that on: lcctl update --automatic on");
    }
    else
    {
        wprintf(L"Store apps, like the media player of Windows 11, cannot use it. They need an installation for\n"
                L"all users: lcctl install --all-users\n");
    }
    wprintf(L"\nPrograms that are already running notice it after a restart.\n");
}

void CleanUpForUser()
{
    lc::WithdrawApproval();
    RemoveOldPackage();
}

} // namespace

fs::path ProgramFolder(Scope scope)
{
    wil::unique_cotaskmem_string folder;
    THROW_IF_FAILED(SHGetKnownFolderPath(scope == Scope::AllUsers ? FOLDERID_ProgramFiles : FOLDERID_UserProgramFiles,
                                         KF_FLAG_CREATE, nullptr, &folder));
    return fs::path(folder.get()) / L"LibreCodecs";
}

bool IsElevated()
{
    return wil::test_token_membership(nullptr, SECURITY_NT_AUTHORITY, SECURITY_BUILTIN_DOMAIN_RID,
                                      DOMAIN_ALIAS_RID_ADMINS);
}

int RunElevated(const std::wstring& arguments)
{
    const std::wstring tool = ToolPath().wstring();
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = tool.c_str();
    info.lpParameters = arguments.c_str();
    info.nShow = SW_HIDE;
    THROW_IF_WIN32_BOOL_FALSE(ShellExecuteExW(&info));
    const wil::unique_handle process(info.hProcess);
    THROW_LAST_ERROR_IF(WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0);
    DWORD exitCode = 1;
    THROW_IF_WIN32_BOOL_FALSE(GetExitCodeProcess(process.get(), &exitCode));
    return static_cast<int>(exitCode);
}

int Install(Arguments arguments)
{
    const Scope scope = TakeFlag(arguments, L"--all-users") ? Scope::AllUsers : Scope::CurrentUser;
    const bool inPlace = TakeFlag(arguments, L"--in-place");
    const bool withUpdates = !TakeFlag(arguments, L"--no-updates");
    ExpectNoMore(arguments);
    if (inPlace && scope == Scope::AllUsers)
    {
        // Otherwise a program without rights could replace a library that others load.
        throw UsageError{L"--in-place only works for the current user"};
    }

    const bool hasUser = !IsWindowsItself();
    if (hasUser)
    {
        RemoveOldPackage();
    }
    if (const auto library = lc::RegisteredLibrary(Scope::AllUsers); library && scope == Scope::CurrentUser)
    {
        wprintf(L"%ls is already installed for all users in %ls\n", kProductName, library->parent_path().c_str());
        SetUpForUser(Scope::AllUsers);
        return 0;
    }

    const fs::path source = ToolPath().parent_path();
    const fs::path folder = inPlace ? source : ProgramFolder(scope);
    if (!fs::exists(source / kLibrary))
    {
        fwprintf(stderr, L"There is no %ls\n", (source / kLibrary).c_str());
        return 1;
    }
    if (scope == Scope::AllUsers && !IsElevated())
    {
        if (RunElevated(withUpdates ? L"install --all-users" : L"install --all-users --no-updates") != 0)
        {
            fwprintf(stderr, L"The installation for all users has failed.\n");
            return 1;
        }
    }
    else
    {
        InstallProgram(scope, source, folder, withUpdates);
    }
    if (scope == Scope::AllUsers)
    {
        UninstallProgram(Scope::CurrentUser); // one is enough
    }
    wprintf(L"%ls is installed for %ls in %ls\n", kProductName, Describe(scope), folder.c_str());
    if (hasUser)
    {
        SetUpForUser(scope);
    }
    else
    {
        try
        {
            StartUserSetup();
        }
        CATCH_LOG(); // it also starts when they log on again
    }
    return 0;
}

int Uninstall(Arguments arguments)
{
    const Scope scope = TakeFlag(arguments, L"--all-users") ? Scope::AllUsers : Scope::CurrentUser;
    ExpectNoMore(arguments);

    CleanUpForUser();
    if (scope == Scope::AllUsers && !IsElevated())
    {
        if (RunElevated(L"uninstall --all-users") != 0)
        {
            fwprintf(stderr, L"%ls could not be removed.\n", kProductName);
            return 1;
        }
    }
    else
    {
        UninstallProgram(scope);
    }
    wprintf(L"%ls has been removed for %ls.\n", kProductName, Describe(scope));
    if (scope == Scope::CurrentUser && lc::RegisteredLibrary(Scope::AllUsers))
    {
        lc::RefuseApproval(); // otherwise it would be back after the next logon
        wprintf(L"It is still installed for all users. To remove that, run: lcctl uninstall --all-users\n");
    }
    return 0;
}

} // namespace lcctl
