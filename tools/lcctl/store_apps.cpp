#include "pch.h"

#include "store_apps.h"
#include "codecs/codec_table.h"

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>

namespace lcctl
{
namespace
{

using winrt::Windows::ApplicationModel::Package;
using winrt::Windows::Management::Deployment::PackageManager;

// The end of these names stands for the publisher.
constexpr wchar_t kOldPackageFamily[] = L"LibreCodecs.StoreAppSupport_p35hrjcm4nph8";
constexpr wchar_t kHeifExtensionFamily[] = L"Microsoft.HEIFImageExtension_8wekyb3d8bbwe";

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

// Asks the way Store apps and the HEIF Image Extensions do.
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

bool AreStoreAppsSupported()
{
    // Nobody else has a decoder for our private subtypes.
    return HasApprovedDecoder(lc::SubtypesOf(lc::Codecs().front()).back().guid);
}

bool HeifExtensionBlocksPictures()
{
    return !FindPackages(PackageManager(), kHeifExtensionFamily).empty() &&
           (!HasApprovedDecoder(MFVideoFormat_HEVC) || !HasApprovedDecoder(MFVideoFormat_AV1));
}

void RemoveOldPackage()
{
    const PackageManager manager;
    for (const Package& package : FindPackages(manager, kOldPackageFamily))
    {
        const auto result = manager.RemovePackageAsync(package.Id().FullName()).get();
        LOG_IF_FAILED_MSG(static_cast<HRESULT>(result.ExtendedErrorCode()), "%ls", result.ErrorText().c_str());
    }
}

} // namespace lcctl
