#include "pch.h"

#include "commands.h"
#include "download.h"
#include "installation.h"
#include "schedule.h"
#include "setup/archive.h"
#include "setup/registration.h"
#include "setup/release.h"

#include <netlistmgr.h>

#include <cstdio>
#include <filesystem>

namespace lcctl
{
namespace
{

using lc::Scope;
namespace fs = std::filesystem;

struct Installation
{
    Scope scope = Scope::AllUsers;
    std::wstring version;
};

std::optional<Installation> FindInstallation()
{
    for (const Scope scope : {Scope::AllUsers, Scope::CurrentUser})
    {
        if (const auto library = lc::RegisteredLibrary(scope))
        {
            if (library->parent_path() != ProgramFolder(scope))
            {
                wprintf(L"The copy in %ls was built there, so it is not updated.\n", library->parent_path().c_str());
                return std::nullopt;
            }
            return Installation{scope, lc::RegisteredVersion(scope)};
        }
    }
    wprintf(L"%ls is not installed.\n", kProductName);
    return std::nullopt;
}

lc::Release FindLatestRelease(const std::wstring& address)
{
    const std::wstring page = FollowAddress(address);
    const auto release = lc::ReadReleaseAddress(page);
    THROW_HR_IF_MSG(E_UNEXPECTED, !release, "%ls is no release", page.c_str());
    return *release;
}

// Right after the start of a computer, there may be no connection yet.
lc::Release WaitForLatestRelease(const std::wstring& address)
{
    constexpr int kAttempts = 3;
    constexpr DWORD kPause = 2 * 60 * 1000;
    for (int attempt = 1; attempt < kAttempts; ++attempt)
    {
        try
        {
            return FindLatestRelease(address);
        }
        CATCH_LOG();
        Sleep(kPause);
    }
    return FindLatestRelease(address);
}

// Whether the user pays for what is downloaded, or there is a limit, as with many phones.
bool IsConnectionMetered()
{
    const auto manager = wil::CoCreateInstanceNoThrow<NetworkListManager, INetworkCostManager>();
    DWORD cost = NLM_CONNECTION_COST_UNKNOWN;
    return manager && SUCCEEDED(manager->GetCost(&cost, nullptr)) && cost > NLM_CONNECTION_COST_UNRESTRICTED;
}

// Where the new version is until it is installed. If this program has the rights of an administrator, that is a place
// where only they can write: nobody else may replace the files before they are used.
class WorkFolder
{
public:
    explicit WorkFolder(bool isProtected)
        : m_path(isProtected ? ProgramFolder(Scope::AllUsers) / kUpdateFolder
                             : fs::temp_directory_path() / (L"librecodec-" + std::to_wstring(GetCurrentProcessId())))
    {
        fs::create_directories(m_path);
        const fs::path lock = m_path / L"lock"; // against a second update at the same time
        m_lock.reset(
            CreateFileW(lock.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr));
        THROW_LAST_ERROR_IF(!m_lock);
        for (const fs::directory_entry& left : fs::directory_iterator(m_path))
        {
            if (left.path() != lock)
            {
                fs::remove_all(left.path()); // from an update that was interrupted
            }
        }
    }

    ~WorkFolder()
    {
        m_lock.reset();
        std::error_code error;
        fs::remove_all(m_path, error);
    }

    WorkFolder(const WorkFolder&) = delete;
    WorkFolder& operator=(const WorkFolder&) = delete;

    const fs::path& Path() const noexcept { return m_path; }

private:
    const fs::path m_path;
    wil::unique_hfile m_lock;
};

// Returns the folder with the files of the release. They come over an encrypted connection from GitHub; the checksum
// shows that the archive is complete.
fs::path Download(const lc::Release& release, const fs::path& folder)
{
    const std::wstring name = lc::ArchiveName(release.version);
    const auto expected =
        lc::FindChecksum(DownloadText(release.files + lc::kChecksums), std::string(fs::path(name).string()));
    THROW_HR_IF_MSG(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), !expected, "no checksum for %ls", name.c_str());
    const fs::path archive = folder / name;
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_CRC), DownloadFile(release.files + name, archive) != *expected);
    const fs::path files = folder / L"files";
    lc::ExtractArchive(archive, files);
    return files;
}

// The new version installs itself, because it knows best what it needs.
void RunInstallation(const fs::path& tool, Scope scope, bool isScheduled)
{
    std::wstring command = L"\"" + tool.wstring() + L"\" install";
    if (scope == Scope::AllUsers)
    {
        command += L" --all-users";
    }
    STARTUPINFOW startup{sizeof(startup)};
    wil::unique_process_information process;
    THROW_IF_WIN32_BOOL_FALSE(CreateProcessW(tool.c_str(), command.data(), nullptr, nullptr, FALSE,
                                             isScheduled ? CREATE_NO_WINDOW : 0, nullptr, nullptr, &startup, &process));
    THROW_LAST_ERROR_IF(WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0);
    DWORD exitCode = 1;
    THROW_IF_WIN32_BOOL_FALSE(GetExitCodeProcess(process.hProcess, &exitCode));
    THROW_HR_IF_MSG(HRESULT_FROM_WIN32(ERROR_INSTALL_FAILURE), exitCode != 0, "exit code %lu", exitCode);
}

int SetAutomaticUpdates(std::wstring_view choice)
{
    if (choice != L"on" && choice != L"off")
    {
        throw UsageError{L"--automatic needs on or off"};
    }
    if (!lc::RegisteredLibrary(Scope::AllUsers))
    {
        fwprintf(stderr, L"Automatic updates need an installation for all users: lcctl install --all-users\n");
        return 1;
    }
    if (IsElevated())
    {
        Schedule(ProgramFolder(Scope::AllUsers) / kTool, choice == L"on");
    }
    else if (RunElevated(L"update --automatic " + std::wstring(choice)) != 0)
    {
        fwprintf(stderr, L"The Task Scheduler of Windows has not accepted the change.\n");
        return 1;
    }
    wprintf(choice == L"on" ? L"New versions are installed automatically from now on.\n"
                            : L"New versions are only installed with \"lcctl update\" from now on.\n");
    return 0;
}

int InstallLatestRelease(const std::wstring& address, bool isScheduled, bool onlyCheck)
{
    const auto installation = FindInstallation();
    if (!installation)
    {
        return 1;
    }
    const lc::Release release = isScheduled ? WaitForLatestRelease(address) : FindLatestRelease(address);
    const auto latest = lc::ParseVersion(release.version);
    if (!latest || !latest->isStable || latest <= lc::ParseVersion(installation->version))
    {
        wprintf(L"%ls %ls is up to date. The latest release is %ls.\n", kProductName, installation->version.c_str(),
                release.version.c_str());
        return 0;
    }
    wprintf(L"%ls %ls is available. This computer has %ls.\n", kProductName, release.version.c_str(),
            installation->version.c_str());
    if (onlyCheck)
    {
        wprintf(L"To install it, run: lcctl update\n");
        return 0;
    }
    if (isScheduled && IsConnectionMetered())
    {
        return 0; // tomorrow is another day
    }

    const WorkFolder folder(installation->scope == Scope::AllUsers && IsElevated());
    wprintf(L"Downloading it ...\n");
    const fs::path files = Download(release, folder.Path());
    wprintf(L"Installing it ...\n");
    fflush(stdout); // the other program writes there as well
    RunInstallation(files / kTool, installation->scope, isScheduled);
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_INSTALL_FAILURE),
                lc::RegisteredVersion(installation->scope) != release.version);
    return 0;
}

} // namespace

int Update(Arguments arguments)
{
    if (TakeFlag(arguments, L"--automatic"))
    {
        const std::wstring_view choice = TakeValue(arguments, L"on or off");
        ExpectNoMore(arguments);
        return SetAutomaticUpdates(choice);
    }
    const bool isScheduled = TakeFlag(arguments, L"--scheduled"); // by the Task Scheduler
    const bool onlyCheck = TakeFlag(arguments, L"--check");
    std::wstring address = lc::kLatestRelease;
    if (TakeFlag(arguments, L"--from")) // for tests
    {
        address = TakeValue(arguments, L"address");
    }
    ExpectNoMore(arguments);
    try
    {
        return InstallLatestRelease(address, isScheduled, onlyCheck);
    }
    catch (...)
    {
        if (!isScheduled)
        {
            throw;
        }
        return wil::ResultFromCaughtException(); // the Task Scheduler keeps it, for "lcctl status"
    }
}

} // namespace lcctl
