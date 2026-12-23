#include "pch.h"

#include "store_apps.h"
#include "resource.h"
#include "setup/registration.h"

#include <aclapi.h>
#include <sddl.h>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>

#include <fstream>

namespace lcctl
{
namespace
{

using winrt::Windows::ApplicationModel::Package;
using winrt::Windows::Foundation::Uri;
using winrt::Windows::Management::Deployment::DeploymentOptions;
using winrt::Windows::Management::Deployment::DeploymentResult;
using winrt::Windows::Management::Deployment::PackageManager;

// The hash at the end stands for the publisher in the manifest.
constexpr wchar_t kPackageFamily[] = L"LibreCodecs.StoreAppSupport_p35hrjcm4nph8";
constexpr wchar_t kHeifExtensionFamily[] = L"Microsoft.HEIFImageExtension_8wekyb3d8bbwe";

constexpr wchar_t kManifest[] = L"AppxManifest.xml";

std::string_view LoadResourceData(int id)
{
    const HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    THROW_LAST_ERROR_IF_NULL(resource);
    const HGLOBAL data = LoadResource(nullptr, resource);
    THROW_LAST_ERROR_IF_NULL(data);
    return {static_cast<const char*>(LockResource(data)), SizeofResource(nullptr, resource)};
}

void WriteFile(const std::filesystem::path& path, std::string_view content)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    THROW_HR_IF_MSG(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), !file.flush(), "cannot write %ls", path.c_str());
}

void Fill(std::string& text, std::string_view name, std::string_view value)
{
    const std::string placeholder = "{" + std::string(name) + "}";
    const size_t position = text.find(placeholder);
    THROW_HR_IF(E_UNEXPECTED, position == text.npos);
    text.replace(position, placeholder.size(), value);
}

std::string DescribeSubtypes(const char* element, std::span<const GUID> subtypes)
{
    std::string lines;
    for (const GUID& subtype : subtypes)
    {
        const winrt::hstring guid = winrt::to_hstring(winrt::guid(subtype)); // with braces
        lines += lines.empty() ? "" : "\n";
        lines += "                <uap4:" + std::string(element) + " SubType=\"" +
                 winrt::to_string(std::wstring_view(guid).substr(1, 36)) + "\" />";
    }
    return lines;
}

std::string CreateManifest(const std::vector<lc::Subtype>& subtypes)
{
    std::string manifest(LoadResourceData(IDR_PACKAGE_MANIFEST));
    Fill(manifest, "version", LIBRECODECS_VERSION ".0");
    Fill(manifest, "architecture", sizeof(void*) == 8 ? "x64" : "x86");
    Fill(manifest, "videoInputs", DescribeSubtypes("InputType", lc::InputSubtypes(lc::MediaKind::Video, subtypes)));
    Fill(manifest, "videoOutputs", DescribeSubtypes("OutputType", lc::OutputSubtypes(lc::MediaKind::Video)));
    Fill(manifest, "audioInputs", DescribeSubtypes("InputType", lc::InputSubtypes(lc::MediaKind::Audio, subtypes)));
    Fill(manifest, "audioOutputs", DescribeSubtypes("OutputType", lc::OutputSubtypes(lc::MediaKind::Audio)));
    return manifest;
}

// Sandboxed processes may read the program folder of Windows, but not the ones of a user.
void AllowSandboxedProcesses(const std::filesystem::path& folder)
{
    PACL current = nullptr;
    wil::unique_hlocal_security_descriptor descriptor;
    THROW_IF_WIN32_ERROR(GetNamedSecurityInfoW(folder.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                               nullptr, &current, nullptr, &descriptor));
    std::vector<wil::unique_any_psid> sids;
    std::vector<EXPLICIT_ACCESS_W> entries;
    for (const wchar_t* text : {L"S-1-15-2-1", L"S-1-15-2-2"}) // all application packages, and the restricted ones
    {
        THROW_IF_WIN32_BOOL_FALSE(ConvertStringSidToSidW(text, &sids.emplace_back()));
        EXPLICIT_ACCESS_W& entry = entries.emplace_back();
        entry.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        entry.grfAccessMode = GRANT_ACCESS;
        entry.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        entry.Trustee.ptstrName = static_cast<LPWSTR>(sids.back().get());
    }
    wil::unique_hlocal_ptr<ACL> updated;
    THROW_IF_WIN32_ERROR(
        SetEntriesInAclW(static_cast<ULONG>(entries.size()), entries.data(), current, wil::out_param(updated)));
    THROW_IF_WIN32_ERROR(SetNamedSecurityInfoW(const_cast<LPWSTR>(folder.c_str()), SE_FILE_OBJECT,
                                               DACL_SECURITY_INFORMATION, nullptr, nullptr, updated.get(), nullptr));
}

void ThrowIfFailed(const DeploymentResult& result)
{
    THROW_IF_FAILED_MSG(static_cast<HRESULT>(result.ExtendedErrorCode()), "%ls", result.ErrorText().c_str());
}

// The packages of a family that the current user has.
std::vector<Package> FindPackages(const PackageManager& manager, const wchar_t* family)
{
    std::vector<Package> packages;
    for (const Package& package : manager.FindPackagesForUser(L"", family))
    {
        packages.push_back(package);
    }
    return packages;
}

// Asks the way the extension does.
bool HasApprovedDecoder(const GUID& subtype)
{
    const MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, subtype};
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER_APPROVED_ONLY,
                         &input, nullptr, &activates, &count)))
    {
        return false;
    }
    for (UINT32 i = 0; i < count; ++i)
    {
        activates[i]->Release();
    }
    CoTaskMemFree(activates);
    return count > 0;
}

} // namespace

void CreatePackage(const std::filesystem::path& folder, const std::vector<lc::Subtype>& subtypes)
{
    WriteFile(folder / kManifest, CreateManifest(subtypes));
    WriteFile(folder / L"Assets" / L"Logo.png", LoadResourceData(IDR_PACKAGE_LOGO));
    AllowSandboxedProcesses(folder);
}

HRESULT InstallPackage(const std::filesystem::path& folder)
try
{
    RemovePackage();
    const Uri manifest((folder / kManifest).c_str());
    ThrowIfFailed(PackageManager().RegisterPackageAsync(manifest, nullptr, DeploymentOptions::DevelopmentMode).get());
    return S_OK;
}
CATCH_RETURN();

void RemovePackage()
{
    const PackageManager manager;
    for (const Package& package : FindPackages(manager, kPackageFamily))
    {
        ThrowIfFailed(manager.RemovePackageAsync(package.Id().FullName()).get());
    }
}

bool IsPackageInstalled()
{
    return !FindPackages(PackageManager(), kPackageFamily).empty();
}

bool HeifExtensionBlocksPictures()
{
    return !FindPackages(PackageManager(), kHeifExtensionFamily).empty() &&
           (!HasApprovedDecoder(MFVideoFormat_HEVC) || !HasApprovedDecoder(MFVideoFormat_AV1));
}

} // namespace lcctl
