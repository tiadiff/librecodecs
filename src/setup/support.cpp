#include "pch.h"

#include "setup/support.h"
#include "common/guids.h"

#include <dxgi1_2.h>

namespace lc
{
namespace
{

std::wstring NameOf(IMFActivate* activate)
{
    wil::unique_cotaskmem_string name;
    UINT32 length = 0;
    if (FAILED(activate->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &length)) || !name)
    {
        return L"unnamed decoder";
    }
    return name.get();
}

bool IsOurs(IMFActivate* activate)
{
    GUID clsid{};
    return SUCCEEDED(activate->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &clsid)) &&
           (clsid == CLSID_VideoDecoder || clsid == CLSID_AudioDecoder);
}

// False for transforms that only wrap compressed audio for S/PDIF.
bool ProducesUncompressedData(IMFActivate* activate)
{
    wil::unique_cotaskmem_ptr<UINT8> blob;
    UINT32 size = 0;
    if (FAILED(activate->GetAllocatedBlob(MFT_OUTPUT_TYPES_Attributes, wil::out_param(blob), &size)))
    {
        return true; // it does not say
    }
    const std::span types(reinterpret_cast<const MFT_REGISTER_TYPE_INFO*>(blob.get()),
                          size / sizeof(MFT_REGISTER_TYPE_INFO));
    return std::ranges::any_of(types, [](const MFT_REGISTER_TYPE_INFO& type) {
        return type.guidMajorType == MFMediaType_Video || type.guidSubtype == MFAudioFormat_PCM ||
               type.guidSubtype == MFAudioFormat_Float;
    });
}

bool CanBeCreated(IMFActivate* activate)
{
    wil::com_ptr<IMFTransform> transform;
    const bool created = SUCCEEDED(activate->ActivateObject(IID_PPV_ARGS(&transform)));
    transform.reset();
    activate->ShutdownObject();
    return created;
}

struct GpuProfile
{
    const char* format;
    GUID profile;
    DXGI_FORMAT surface;
};

const GpuProfile kGpuProfiles[] = {
    {"hevc", D3D11_DECODER_PROFILE_HEVC_VLD_MAIN, DXGI_FORMAT_NV12},
    {"hevc 10-bit", D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10, DXGI_FORMAT_P010},
    {"av1", D3D11_DECODER_PROFILE_AV1_VLD_PROFILE0, DXGI_FORMAT_NV12},
    {"av1 10-bit", D3D11_DECODER_PROFILE_AV1_VLD_PROFILE0, DXGI_FORMAT_P010},
    {"vp9", D3D11_DECODER_PROFILE_VP9_VLD_PROFILE0, DXGI_FORMAT_NV12},
    {"vp9 10-bit", D3D11_DECODER_PROFILE_VP9_VLD_10BIT_PROFILE2, DXGI_FORMAT_P010},
    {"mpeg2", D3D11_DECODER_PROFILE_MPEG2_VLD, DXGI_FORMAT_NV12},
    {"h264", D3D11_DECODER_PROFILE_H264_VLD_NOFGT, DXGI_FORMAT_NV12},
};

} // namespace

FormatSupport QuerySupport(const Codec& codec)
{
    FormatSupport support;
    const GUID subtype = PreferredSubtype(codec);
    const MFT_REGISTER_TYPE_INFO input{MajorType(codec.kind), subtype};
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    const GUID& category = codec.kind == MediaKind::Video ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER;
    if (FAILED(MFTEnumEx(category,
                         MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE |
                             MFT_ENUM_FLAG_SORTANDFILTER,
                         &input, nullptr, &activates, &count)))
    {
        return support;
    }
    const auto cleanup = wil::scope_exit([&] {
        for (UINT32 i = 0; i < count; ++i)
        {
            activates[i]->Release();
        }
        CoTaskMemFree(activates);
    });
    for (UINT32 i = 0; i < count; ++i)
    {
        if (!ProducesUncompressedData(activates[i]) || !CanBeCreated(activates[i]))
        {
            continue;
        }
        const bool isOurs = IsOurs(activates[i]);
        if (!support.active)
        {
            support.active = DecoderInfo{NameOf(activates[i]), isOurs};
        }
        support.otherWorks = support.otherWorks || !isOurs;
    }
    return support;
}

std::vector<const Codec*> CodecsToAdd()
{
    std::vector<const Codec*> result;
    for (const Codec& codec : Codecs())
    {
        if (codec.isLimitedInWindows || !QuerySupport(codec).otherWorks)
        {
            result.push_back(&codec);
        }
    }
    return result;
}

std::vector<GpuSupport> QueryGpuSupport()
{
    std::vector<GpuSupport> result;
    wil::com_ptr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    {
        return result;
    }
    wil::com_ptr<IDXGIAdapter1> adapter;
    for (UINT index = 0; factory->EnumAdapters1(index, adapter.put()) == S_OK; ++index)
    {
        DXGI_ADAPTER_DESC1 description{};
        if (FAILED(adapter->GetDesc1(&description)) || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
        {
            continue;
        }
        GpuSupport support{.adapter = description.Description};
        wil::com_ptr<ID3D11Device> device;
        if (SUCCEEDED(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                        D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, device.put(),
                                        nullptr, nullptr)))
        {
            if (const auto video = device.try_query<ID3D11VideoDevice>())
            {
                for (const GpuProfile& profile : kGpuProfiles)
                {
                    BOOL supported = FALSE;
                    if (SUCCEEDED(video->CheckVideoDecoderFormat(&profile.profile, profile.surface, &supported)) &&
                        supported)
                    {
                        support.formats.emplace_back(profile.format);
                    }
                }
            }
        }
        result.push_back(std::move(support));
    }
    return result;
}

} // namespace lc
