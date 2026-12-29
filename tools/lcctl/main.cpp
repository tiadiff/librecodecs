// lcctl: installs LibreCodecs, removes it, and shows what this computer can play.

#include "pch.h"

#include "commands.h"
#include "common/ffmpeg.h"

#include <conio.h>
#include <winhttp.h>

#include <cstdio>
#include <filesystem>

namespace lcctl
{
namespace
{

constexpr const wchar_t* kUsage = LR"(Usage:
  lcctl status [--all]           Show which formats this computer can decode, and who does it
  lcctl install [options]        Add the codecs to Windows
      --all-users                For every user of the computer; needs an administrator
      --no-updates               Do not install new versions automatically
      --in-place                 Use the files where they are instead of copying them
  lcctl uninstall [--all-users]  Remove the codecs from Windows
  lcctl update [--check]         Install the latest version, or only show whether there is a newer one
  lcctl update --automatic on    Install new versions automatically, or not any more with "off"
  lcctl probe <file> [--cpu]     Decode a file the way an application would, and time it
      --p010                     Request 10-bit video output instead of trying 8-bit first
      --details                  Show CPU work and observed video decode activity for each video stream
  lcctl version                  Show the version
)";

// Somebody has started the tool with a double click. The window would vanish at once, and most likely they want to
// install LibreCodecs.
void ShowWayToInstall()
{
    DWORD mode = 0;
    DWORD processes[2];
    if (!GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) ||
        GetConsoleProcessList(processes, ARRAYSIZE(processes)) != 1)
    {
        return; // another program reads this, or the window belongs to a command prompt
    }
    const std::filesystem::path tool = wil::GetModuleFileNameW<wil::unique_cotaskmem_string>(nullptr).get();
    if (exists(tool.parent_path() / L"install.cmd"))
    {
        fputws(L"\nTo install the codecs, start install.cmd in the same folder.\n", stdout);
    }
    fputws(L"\nPress any key to close this window.\n", stdout);
    _getwch();
}

int ShowVersion(Arguments arguments)
{
    ExpectNoMore(arguments);
    wprintf(L"%ls %hs with FFmpeg %hs\n", kProductName, LIBRECODECS_VERSION, av_version_info());
    return 0;
}

int Run(Arguments arguments)
{
    if (arguments.empty() || arguments.front() == L"help" || arguments.front() == L"--help" ||
        arguments.front() == L"/?")
    {
        wprintf(L"%ls control tool\n\n%ls", kProductName, kUsage);
        if (arguments.empty())
        {
            ShowWayToInstall();
        }
        return 0;
    }
    const std::pair<std::wstring_view, int (*)(Arguments)> commands[] = {
        {L"status", ShowStatus}, {L"install", Install}, {L"uninstall", Uninstall},
        {L"update", Update},     {L"probe", Probe},     {L"version", ShowVersion},
    };
    for (const auto& [name, function] : commands)
    {
        if (arguments.front() == name)
        {
            arguments.erase(arguments.begin());
            return function(std::move(arguments));
        }
    }
    throw UsageError{L"unknown command: " + std::wstring(arguments.front())};
}

} // namespace

bool TakeFlag(Arguments& arguments, std::wstring_view flag)
{
    return std::erase(arguments, flag) != 0;
}

std::wstring_view TakeValue(Arguments& arguments, std::wstring_view description)
{
    if (arguments.empty())
    {
        throw UsageError{L"missing " + std::wstring(description)};
    }
    const std::wstring_view value = arguments.front();
    arguments.erase(arguments.begin());
    return value;
}

void ExpectNoMore(const Arguments& arguments)
{
    if (!arguments.empty())
    {
        throw UsageError{L"unexpected argument: " + std::wstring(arguments.front())};
    }
}

std::wstring DescribeError(HRESULT code)
{
    wchar_t number[16] = {};
    swprintf_s(number, L"0x%08lX", code);
    // The library for the web has texts of its own, by a number without the rest of the code.
    const DWORD error = HRESULT_CODE(code);
    const bool isFromWeb =
        HRESULT_FACILITY(code) == FACILITY_WIN32 && error > WINHTTP_ERROR_BASE && error <= WINHTTP_ERROR_LAST;
    wil::unique_hlocal_string message;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS |
                       (isFromWeb ? FORMAT_MESSAGE_FROM_HMODULE : FORMAT_MESSAGE_FROM_SYSTEM),
                   isFromWeb ? GetModuleHandleW(L"winhttp.dll") : nullptr, isFromWeb ? error : static_cast<DWORD>(code),
                   0, reinterpret_cast<LPWSTR>(message.put()), 0, nullptr);
    std::wstring text = message ? std::wstring(L" ") + message.get() : std::wstring();
    while (!text.empty() && iswspace(text.back()))
    {
        text.pop_back(); // a line break
    }
    return number + text;
}

} // namespace lcctl

int wmain(int argc, wchar_t** argv)
{
    try
    {
        const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
        THROW_IF_FAILED(MFStartup(MF_VERSION));
        const auto shutdown = wil::scope_exit([] { MFShutdown(); });
        return lcctl::Run({argv + 1, argv + argc});
    }
    catch (const lcctl::UsageError& error)
    {
        fwprintf(stderr, L"lcctl: %ls\n\n%ls", error.message.c_str(), lcctl::kUsage);
        return 2;
    }
    catch (...)
    {
        const std::wstring error = lcctl::DescribeError(wil::ResultFromCaughtException());
        fwprintf(stderr, L"lcctl: error %ls\n", error.c_str());
        return 1;
    }
}
