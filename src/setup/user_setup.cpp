#include "pch.h"

#include "setup/user_setup.h"
#include "setup/registration.h"

#include <wil/win32_helpers.h>

namespace lc
{
namespace
{

// In a process of its own, because it loads the decoders of others to see what they can do.
void SetUpCurrentUser()
{
    const std::filesystem::path library =
        wil::GetModuleFileNameW<wil::unique_cotaskmem_string>(wil::GetModuleInstanceHandle()).get();
    const std::wstring tool = (library.parent_path() / L"lcctl.exe").wstring();
    std::wstring command = L"\"" + tool + L"\" install";
    STARTUPINFOW startup{sizeof(startup)};
    wil::unique_process_information process;
    THROW_IF_WIN32_BOOL_FALSE(CreateProcessW(tool.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                             nullptr, nullptr, &startup, &process));
    // The Task Scheduler might end it together with the task.
    constexpr DWORD kLongest = 2 * 60 * 1000;
    THROW_LAST_ERROR_IF(WaitForSingleObject(process.hProcess, kLongest) == WAIT_FAILED);
}

} // namespace

IFACEMETHODIMP UserSetup::Start(IUnknown* services, BSTR)
{
    const HRESULT result = [] {
        try
        {
            if (NeedsApproval())
            {
                SetUpCurrentUser();
            }
            return S_OK;
        }
        CATCH_RETURN();
    }();
    if (const auto status = services ? wil::try_com_query_nothrow<ITaskHandlerStatus>(services) : nullptr)
    {
        LOG_IF_FAILED(status->TaskCompleted(result));
    }
    return result;
}

IFACEMETHODIMP UserSetup::Stop(HRESULT* code)
{
    RETURN_HR_IF_NULL(E_POINTER, code);
    *code = S_OK;
    return S_OK;
}

} // namespace lc
