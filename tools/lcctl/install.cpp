#include "pch.h"

#include "commands.h"
#include "setup/registration.h"
#include "setup/support.h"
#include "store_apps.h"

#include <shellapi.h>
#include <shlobj.h>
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
constexpr wchar_t kTool[] = L"lcctl.exe";

// Everything that belongs to LibreCodecs, relative to its folder.
constexpr const wchar_t* kProgramFiles[] = {
    kLibrary, kTool, L"x86\\librecodecs.dll", L"LICENSE.txt", L"THIRD-PARTY-NOTICES.txt",
};
// What InstallPackage() adds.
constexpr const wchar_t* kGeneratedFiles[] = {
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

fs::path ProgramFolder(Scope scope)
{
    wil::unique_cotaskmem_string folder;
    THROW_IF_FAILED(SHGetKnownFolderPath(scope == Scope::AllUsers ? FOLDERID_ProgramFiles : FOLDERID_UserProgramFiles,
                                         KF_FLAG_CREATE, nullptr, &folder));
    return fs::path(folder.get()) / L"LibreCodecs";
}

// Deletes a file. One that a program is using, such as this one, cannot be deleted but moved, so it goes to the
// folder for temporary files.
void DeleteOrMoveAway(const fs::path& file)
{
    std::error_code error;
    if (fs::remove(file, error) || !fs::exists(file))
    {
        return;
    }
    static int counter = 0;
    const std::wstring name =
        L"librecodecs-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(counter++) + L".old";
    const fs::path away = fs::temp_directory_path() / name;
    if (!MoveFileExW(file.c_str(), away.c_str(), 0))
    {
        // On another drive, for example. It stays until the next time.
        fwprintf(stderr, L"%ls is in use and could not be deleted.\n", file.c_str());
        return;
    }
    // Windows deletes it at the next start if an administrator asks for that. The files of a normal user can be
    // deleted by that user, and are when Windows cleans up.
    MoveFileExW(away.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

void DeleteFolderIfEmpty(const fs::path& folder)
{
    std::error_code error;
    fs::remove(folder, error); // refuses to delete anything else
}

void DeleteProgram(const fs::path& folder)
{
    for (const auto& files :
         {std::span<const wchar_t* const>(kProgramFiles), std::span<const wchar_t* const>(kGeneratedFiles)})
    {
        for (const wchar_t* file : files)
        {
            DeleteOrMoveAway(folder / file);
        }
    }
    DeleteFolderIfEmpty(folder / L"x86");
    DeleteFolderIfEmpty(folder / L"Assets");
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

void CopyProgram(const fs::path& source, const fs::path& target)
{
    for (const wchar_t* file : kProgramFiles)
    {
        if (fs::exists(source / file))
        {
            fs::create_directories((target / file).parent_path());
            DeleteOrMoveAway(target / file);
            CopyContent(source / file, target / file);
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
        {L"DisplayName", L"LibreCodecs"},
        {L"DisplayVersion", _CRT_WIDE(LIBRECODECS_VERSION)},
        {L"Publisher", L"The LibreCodecs contributors"},
        {L"DisplayIcon", tool},
        {L"InstallLocation", folder.wstring()},
        {L"UninstallString", L"\"" + tool + L"\" uninstall" + (scope == Scope::AllUsers ? L" --all-users" : L"")},
        {L"URLInfoAbout", L"https://github.com/tiadiff/librecodecs"},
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

bool IsElevated()
{
    return wil::test_token_membership(nullptr, SECURITY_NT_AUTHORITY, SECURITY_BUILTIN_DOMAIN_RID,
                                      DOMAIN_ALIAS_RID_ADMINS);
}

// Runs this command again as administrator, which Windows asks the user about.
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

void ReportStoreApps(HRESULT result)
{
    if (SUCCEEDED(result))
    {
        wprintf(L"Store apps, like the media player of Windows 11, can use the decoders too.\n");
    }
    else if (result == HRESULT_FROM_WIN32(ERROR_INSTALL_POLICY_FAILURE))
    {
        wprintf(L"\nStore apps, like the media player of Windows 11, cannot use the decoders yet: that needs the\n"
                L"developer mode of Windows. Turn it on in the settings under System > Advanced (on older\n"
                L"versions: For developers) and install LibreCodecs again.\n");
    }
    else
    {
        wprintf(L"\nStore apps, like the media player of Windows 11, cannot use the decoders: Windows has refused\n"
                L"the package with the error 0x%08lX.\n",
                result);
    }
}

// The part that needs the rights for the scope.
void InstallProgram(Scope scope, const fs::path& source, const fs::path& folder)
{
    if (folder != source)
    {
        CopyProgram(source, folder);
    }
    lc::Registration registration{.library = folder / kLibrary, .subtypes = lc::SubtypesToAdd()};
    if (fs::exists(folder / L"x86" / kLibrary))
    {
        registration.library32 = folder / L"x86" / kLibrary;
    }
    lc::Register(scope, registration);
    CreatePackage(folder, registration.subtypes);
    ListAsInstalledApp(scope, folder);
}

void UninstallProgram(Scope scope)
{
    const auto library = lc::RegisteredLibrary(scope);
    lc::Unregister(scope);
    RegDeleteKeyExW(RootOf(scope), kUninstallKey, KEY_WOW64_64KEY, 0);
    // Only the folder we have created ourselves; a build folder stays.
    if (library && library->parent_path() == ProgramFolder(scope))
    {
        DeleteProgram(library->parent_path());
    }
}

// What Windows keeps for every user separately, even if the decoders are there for all of them.
void SetUpForUser(const fs::path& folder)
{
    lc::ApproveDecoders(lc::SubtypesToApprove());
    ReportStoreApps(InstallPackage(folder));
    wprintf(L"\nPrograms that are already running notice it after a restart.\n");
}

void CleanUpForUser()
{
    lc::WithdrawDecoders();
    RemovePackage();
}

} // namespace

int Install(Arguments arguments)
{
    const Scope scope = TakeFlag(arguments, L"--all-users") ? Scope::AllUsers : Scope::CurrentUser;
    const bool inPlace = TakeFlag(arguments, L"--in-place");
    ExpectNoMore(arguments);
    if (inPlace && scope == Scope::AllUsers)
    {
        // Otherwise a program without rights could replace a library that others load.
        throw UsageError{L"--in-place only works for the current user"};
    }

    if (const auto library = lc::RegisteredLibrary(Scope::AllUsers); library && scope == Scope::CurrentUser)
    {
        wprintf(L"LibreCodecs is already installed for all users in %ls\n", library->parent_path().c_str());
        SetUpForUser(library->parent_path());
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
        if (RunElevated(L"install --all-users") != 0)
        {
            fwprintf(stderr, L"The installation for all users has failed.\n");
            return 1;
        }
    }
    else
    {
        InstallProgram(scope, source, folder);
    }
    if (scope == Scope::AllUsers)
    {
        UninstallProgram(Scope::CurrentUser); // one is enough
    }
    wprintf(L"LibreCodecs is installed for %ls in %ls\n", Describe(scope), folder.c_str());
    SetUpForUser(folder);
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
            fwprintf(stderr, L"LibreCodecs could not be removed.\n");
            return 1;
        }
    }
    else
    {
        UninstallProgram(scope);
    }
    wprintf(L"LibreCodecs has been removed for %ls.\n", Describe(scope));
    if (scope == Scope::CurrentUser && lc::RegisteredLibrary(Scope::AllUsers))
    {
        wprintf(L"It is still installed for all users. To remove that, run: lcctl uninstall --all-users\n");
    }
    return 0;
}

} // namespace lcctl
