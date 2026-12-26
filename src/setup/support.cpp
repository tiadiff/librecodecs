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

// Decoders in app packages are not registered as classes.
bool IsFromStore(IMFActivate* activate)
{
    return FAILED(activate->GetItem(MFT_TRANSFORM_CLSID_Attribute, nullptr));
}

std::vector<MFT_REGISTER_TYPE_INFO> ReadTypes(IMFActivate* activate, const GUID& key)
{
    wil::unique_cotaskmem_ptr<UINT8> blob;
    UINT32 size = 0;
    if (FAILED(activate->GetAllocatedBlob(key, wil::out_param(blob), &size)))
    {
        return {};
    }
    const auto* types = reinterpret_cast<const MFT_REGISTER_TYPE_INFO*>(blob.get());
    return {types, types + size / sizeof(MFT_REGISTER_TYPE_INFO)};
}

// False for transforms that only wrap compressed audio for S/PDIF.
bool ProducesUncompressedData(IMFActivate* activate)
{
    const auto types = ReadTypes(activate, MFT_OUTPUT_TYPES_Attributes);
    return types.empty() || std::ranges::any_of(types, [](const MFT_REGISTER_TYPE_INFO& type) {
               return type.guidMajorType == MFMediaType_Video || type.guidSubtype == MFAudioFormat_PCM ||
                      type.guidSubtype == MFAudioFormat_Float;
           });
}

bool Works(IMFActivate* activate)
{
    if (!ProducesUncompressedData(activate))
    {
        return false;
    }
    wil::com_ptr<IMFTransform> transform;
    const bool canBeCreated = SUCCEEDED(activate->ActivateObject(IID_PPV_ARGS(&transform)));
    transform.reset();
    activate->ShutdownObject();
    return canBeCreated;
}

// The decoders for a subtype, or all of them, in the order in which an application gets them.
std::vector<wil::com_ptr<IMFActivate>> FindDecoders(MediaKind kind, const GUID* subtype)
{
    const GUID& category = kind == MediaKind::Video ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER;
    constexpr UINT32 kFlags =
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
    const MFT_REGISTER_TYPE_INFO input{MajorType(kind), subtype ? *subtype : GUID_NULL};
    IMFActivate** found = nullptr;
    UINT32 count = 0;
    if (FAILED(MFTEnumEx(category, kFlags, subtype ? &input : nullptr, nullptr, &found, &count)))
    {
        return {};
    }
    std::vector<wil::com_ptr<IMFActivate>> result(count);
    for (UINT32 i = 0; i < count; ++i)
    {
        result[i].attach(found[i]);
    }
    CoTaskMemFree(found);
    return result;
}

// What others decode. Asking for each of our subtypes would take several seconds.
struct OtherDecoders
{
    std::vector<MFT_REGISTER_TYPE_INFO> registered;
    std::vector<MFT_REGISTER_TYPE_INFO> fromStore;

    OtherDecoders()
    {
        for (const MediaKind kind : {MediaKind::Video, MediaKind::Audio})
        {
            for (const auto& activate : FindDecoders(kind, nullptr))
            {
                if (!IsOurs(activate.get()) && Works(activate.get()))
                {
                    const auto types = ReadTypes(activate.get(), MFT_INPUT_TYPES_Attributes);
                    auto& all = IsFromStore(activate.get()) ? fromStore : registered;
                    all.insert(all.end(), types.begin(), types.end());
                }
            }
        }
    }

    static bool Contain(const std::vector<MFT_REGISTER_TYPE_INFO>& types, const Subtype& subtype) noexcept
    {
        return std::ranges::any_of(types, [&](const MFT_REGISTER_TYPE_INFO& type) {
            return type.guidMajorType == MajorType(subtype.codec->kind) && type.guidSubtype == subtype.guid;
        });
    }
};

std::vector<Subtype> SubtypesWithout(const OtherDecoders& others)
{
    std::vector<Subtype> result;
    for (const Codec& codec : Codecs())
    {
        std::ranges::copy_if(SubtypesOf(codec), std::back_inserter(result), [&](const Subtype& subtype) {
            return codec.rank != Rank::Substitute || !OtherDecoders::Contain(others.registered, subtype);
        });
    }
    return result;
}

struct GpuProfile
{
    const char* format;
    GUID profile;
    DXGI_FORMAT surface;
};

// Older versions of the Windows SDK do not have these.
constexpr GUID kHevcMain12{0x1a72925f, 0x0c2c, 0x4f15, {0x96, 0xfb, 0xb1, 0x7d, 0x14, 0x73, 0x60, 0x3f}};
constexpr GUID kHevcMain10In422{0x0bac4fe5, 0x1532, 0x4429, {0xa8, 0x54, 0xf8, 0x4d, 0xe0, 0x49, 0x53, 0xdb}};
constexpr GUID kHevcMainIn444{0x4008018f, 0xf537, 0x4b36, {0x98, 0xcf, 0x61, 0xaf, 0x8a, 0x2c, 0x1a, 0x33}};

const GpuProfile kGpuProfiles[] = {
    {"hevc", D3D11_DECODER_PROFILE_HEVC_VLD_MAIN, DXGI_FORMAT_NV12},
    {"hevc 10-bit", D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10, DXGI_FORMAT_P010},
    {"hevc 12-bit", kHevcMain12, DXGI_FORMAT_P016},
    {"hevc 4:2:2", kHevcMain10In422, DXGI_FORMAT_Y210},
    {"hevc 4:4:4", kHevcMainIn444, DXGI_FORMAT_AYUV},
    {"av1", D3D11_DECODER_PROFILE_AV1_VLD_PROFILE0, DXGI_FORMAT_NV12},
    {"av1 10-bit", D3D11_DECODER_PROFILE_AV1_VLD_PROFILE0, DXGI_FORMAT_P010},
    {"vp9", D3D11_DECODER_PROFILE_VP9_VLD_PROFILE0, DXGI_FORMAT_NV12},
    {"vp9 10-bit", D3D11_DECODER_PROFILE_VP9_VLD_10BIT_PROFILE2, DXGI_FORMAT_P010},
    {"mpeg2", D3D11_DECODER_PROFILE_MPEG2_VLD, DXGI_FORMAT_NV12},
    {"vc1", D3D11_DECODER_PROFILE_VC1_VLD, DXGI_FORMAT_NV12},
    {"h264", D3D11_DECODER_PROFILE_H264_VLD_NOFGT, DXGI_FORMAT_NV12},
};

} // namespace

std::optional<DecoderInfo> FindActiveDecoder(const Codec& codec)
{
    const GUID subtype = PreferredSubtype(codec);
    for (const auto& activate : FindDecoders(codec.kind, &subtype))
    {
        if (Works(activate.get()))
        {
            return DecoderInfo{NameOf(activate.get()), IsOurs(activate.get())};
        }
    }
    return std::nullopt;
}

std::vector<Subtype> SubtypesToAdd()
{
    return SubtypesWithout(OtherDecoders());
}

std::vector<Subtype> SubtypesToApprove()
{
    const OtherDecoders others;
    std::vector<Subtype> result = SubtypesWithout(others);
    std::erase_if(result, [&](const Subtype& subtype) { return OtherDecoders::Contain(others.fromStore, subtype); });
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
