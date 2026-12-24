#include "pch.h"

#include "setup/permissions.h"

#include <aclapi.h>
#include <sddl.h>

namespace lc
{
namespace
{

wil::unique_hlocal_ptr<ACL> AddReaders(PACL current, DWORD access)
{
    std::vector<wil::unique_any_psid> sids;
    std::vector<EXPLICIT_ACCESS_W> entries;
    for (const wchar_t* text : {L"S-1-15-2-1", L"S-1-15-2-2"}) // all application packages, and the restricted ones
    {
        THROW_IF_WIN32_BOOL_FALSE(ConvertStringSidToSidW(text, &sids.emplace_back()));
        EXPLICIT_ACCESS_W& entry = entries.emplace_back();
        entry.grfAccessPermissions = access;
        entry.grfAccessMode = GRANT_ACCESS;
        entry.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        entry.Trustee.ptstrName = static_cast<LPWSTR>(sids.back().get());
    }
    wil::unique_hlocal_ptr<ACL> updated;
    THROW_IF_WIN32_ERROR(
        SetEntriesInAclW(static_cast<ULONG>(entries.size()), entries.data(), current, wil::out_param(updated)));
    return updated;
}

} // namespace

void AllowSandboxedProcesses(const std::filesystem::path& folder)
{
    PACL current = nullptr;
    wil::unique_hlocal_security_descriptor descriptor;
    THROW_IF_WIN32_ERROR(GetNamedSecurityInfoW(folder.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                               nullptr, &current, nullptr, &descriptor));
    const auto updated = AddReaders(current, GENERIC_READ | GENERIC_EXECUTE);
    THROW_IF_WIN32_ERROR(SetNamedSecurityInfoW(const_cast<LPWSTR>(folder.c_str()), SE_FILE_OBJECT,
                                               DACL_SECURITY_INFORMATION, nullptr, nullptr, updated.get(), nullptr));
}

void AllowSandboxedProcesses(HKEY key)
{
    PACL current = nullptr;
    wil::unique_hlocal_security_descriptor descriptor;
    THROW_IF_WIN32_ERROR(GetSecurityInfo(key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, nullptr, nullptr, &current,
                                         nullptr, &descriptor));
    const auto updated = AddReaders(current, KEY_READ);
    THROW_IF_WIN32_ERROR(
        SetSecurityInfo(key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, nullptr, nullptr, updated.get(), nullptr));
}

} // namespace lc
