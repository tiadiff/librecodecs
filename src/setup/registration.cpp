#include "pch.h"

#include "setup/registration.h"
#include "common/guids.h"
#include "image/heif_reader.h"
#include "setup/containers.h"
#include "setup/permissions.h"

#include <shlobj.h>
#include <wil/registry.h>
#include <wincodec.h>

namespace lc
{
namespace
{

// Everything below is relative to HKEY_CURRENT_USER or HKEY_LOCAL_MACHINE.
constexpr wchar_t kClassesKey[] = L"Software\\Classes";
constexpr wchar_t kMediaFoundationKey[] = L"Software\\Classes\\MediaFoundation";
constexpr wchar_t kTransformsKey[] = L"Software\\Classes\\MediaFoundation\\Transforms";
constexpr wchar_t kSourcesKey[] = L"Software\\Classes\\MediaFoundation\\MediaSources";
// The decoder to prefer for a subtype, and the media source for an extension or content type. Being named here is also
// what makes a component an approved one.
constexpr wchar_t kPreferredDecodersKey[] = L"Software\\Classes\\MediaFoundation\\Transforms\\Preferred";
constexpr wchar_t kPreferredSourcesKey[] = L"Software\\Classes\\MediaFoundation\\MediaSources\\Preferred";
constexpr wchar_t kPlatformKey[] = L"Software\\Microsoft\\Windows Media Foundation";
constexpr wchar_t kHandlersKey[] = L"Software\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers";
constexpr wchar_t kProductKey[] = L"Software\\LibreCodecs";

// IThumbnailProvider, the kind of shell extension that makes thumbnails.
constexpr wchar_t kThumbnailInterface[] = L"{E357FCCD-A995-4576-B01F-234630154E96}";

// The pictures we open: HEIC and AVIF.
constexpr const wchar_t* kImageExtensions[] = {L".heic", L".heif", L".hif", L".avif"};

struct ComponentClass
{
    const GUID& clsid;
    const wchar_t* name;
};

const ComponentClass kVideoDecoder{CLSID_VideoDecoder, L"LibreCodecs Video Decoder"};
const ComponentClass kAudioDecoder{CLSID_AudioDecoder, L"LibreCodecs Audio Decoder"};
const ComponentClass kByteStreamHandler{CLSID_ByteStreamHandler, L"LibreCodecs Media Source"};
const ComponentClass kRescueHandler{CLSID_RescueHandler, L"LibreCodecs Media Source for files Windows cannot play"};
const ComponentClass kImageDecoder{CLSID_ImageDecoder, L"LibreCodecs HEIC and AVIF Decoder"};
const ComponentClass kThumbnailProvider{CLSID_ThumbnailProvider, L"LibreCodecs Thumbnail Provider"};
const ComponentClass* const kClasses[] = {&kVideoDecoder,  &kAudioDecoder, &kByteStreamHandler,
                                          &kRescueHandler, &kImageDecoder, &kThumbnailProvider};

const GUID& CategoryOf(MediaKind kind) noexcept
{
    return kind == MediaKind::Video ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER;
}

HKEY RootOf(Scope scope) noexcept
{
    return scope == Scope::CurrentUser ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
}

std::wstring ToText(const GUID& guid, bool braces)
{
    wchar_t text[39] = {};
    THROW_HR_IF(E_UNEXPECTED, StringFromGUID2(guid, text, ARRAYSIZE(text)) == 0);
    return braces ? std::wstring(text) : std::wstring(text + 1, 36);
}

std::wstring Join(std::initializer_list<std::wstring_view> parts)
{
    std::wstring path;
    for (const std::wstring_view part : parts)
    {
        if (!path.empty())
        {
            path += L'\\';
        }
        path += part;
    }
    return path;
}

std::wstring ImageExtensions()
{
    std::wstring list;
    for (const wchar_t* extension : kImageExtensions)
    {
        list += (list.empty() ? L"" : L",") + std::wstring(extension);
    }
    return list;
}

// One of the two registry views of 64-bit Windows, below the root of a scope.
class View
{
public:
    View(Scope scope, REGSAM wow64) : m_root(RootOf(scope)), m_wow64(wow64) {}

    wil::unique_hkey Create(const std::wstring& path) const
    {
        wil::unique_hkey key;
        THROW_IF_WIN32_ERROR(RegCreateKeyExW(m_root, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                             KEY_READ | KEY_WRITE | m_wow64, nullptr, &key, nullptr));
        return key;
    }

    wil::unique_hkey Open(const std::wstring& path, REGSAM access = KEY_READ) const
    {
        wil::unique_hkey key;
        RegOpenKeyExW(m_root, path.c_str(), 0, access | m_wow64, &key);
        return key;
    }

    void SetText(const std::wstring& path, const wchar_t* name, const std::wstring& value) const
    {
        wil::reg::set_value_string(Create(path).get(), name, value.c_str());
    }

    void DeleteTree(const std::wstring& path) const
    {
        // RegDeleteTree has no parameter for the view, so it works on an open parent.
        const size_t slash = path.find_last_of(L'\\');
        if (const wil::unique_hkey parent = Open(path.substr(0, slash), KEY_READ | KEY_WRITE | DELETE))
        {
            const LSTATUS status = RegDeleteTreeW(parent.get(), path.c_str() + slash + 1);
            THROW_WIN32_IF(status, status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND);
        }
    }

    // Removes a key when nothing is left in it.
    void DeleteIfEmpty(const std::wstring& path) const
    {
        DWORD subkeys = 0;
        DWORD values = 0;
        {
            const wil::unique_hkey key = Open(path);
            if (!key || RegQueryInfoKeyW(key.get(), nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values,
                                         nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            {
                return;
            }
        }
        if (subkeys == 0 && values == 0)
        {
            RegDeleteKeyExW(m_root, path.c_str(), m_wow64, 0);
        }
    }

private:
    HKEY m_root;
    REGSAM m_wow64;
};

std::vector<View> ViewsOf(Scope scope)
{
    return {View(scope, KEY_WOW64_64KEY), View(scope, KEY_WOW64_32KEY)};
}

// The names and texts of all values of a key.
std::vector<std::pair<std::wstring, std::wstring>> ValuesOf(const View& view, const std::wstring& path)
{
    std::vector<std::pair<std::wstring, std::wstring>> values;
    if (const wil::unique_hkey key = view.Open(path))
    {
        for (const auto& value : wil::make_range(wil::reg::value_iterator(key.get()), wil::reg::value_iterator()))
        {
            values.emplace_back(value.name,
                                wil::reg::try_get_value_string(key.get(), value.name.c_str()).value_or(L""));
        }
    }
    return values;
}

void RegisterClass(const View& view, const ComponentClass& component, const std::filesystem::path& library)
{
    const std::wstring key = Join({kClassesKey, L"CLSID", ToText(component.clsid, true)});
    view.SetText(key, nullptr, component.name);
    const std::wstring server = Join({key, L"InprocServer32"});
    view.SetText(server, nullptr, library.wstring());
    view.SetText(server, L"ThreadingModel", L"Both");
}

void RegisterTransform(const View& view, const ComponentClass& component, MediaKind kind,
                       const std::vector<Subtype>& subtypes)
{
    // MFTRegister() writes the same, but only for all users.
    const std::wstring id = ToText(component.clsid, false);
    const wil::unique_hkey key = view.Create(Join({kTransformsKey, id}));
    wil::reg::set_value_string(key.get(), nullptr, component.name);
    wil::reg::set_value_dword(key.get(), L"MFTFlags", MFT_ENUM_FLAG_SYNCMFT);
    const auto setTypes = [&](const wchar_t* name, std::span<const GUID> guids) {
        std::vector<MFT_REGISTER_TYPE_INFO> types;
        for (const GUID& guid : guids)
        {
            types.push_back({MajorType(kind), guid});
        }
        THROW_IF_WIN32_ERROR(RegSetValueExW(key.get(), name, 0, REG_BINARY, reinterpret_cast<const BYTE*>(types.data()),
                                            static_cast<DWORD>(types.size() * sizeof(types[0]))));
    };
    setTypes(L"InputTypes", InputSubtypes(kind, subtypes));
    setTypes(L"OutputTypes", OutputSubtypes(kind));
    view.Create(Join({kTransformsKey, L"Categories", ToText(CategoryOf(kind), false), id}));
}

void DeleteTransformsIfEmpty(const View& view)
{
    view.DeleteIfEmpty(kTransformsKey);
    view.DeleteIfEmpty(kMediaFoundationKey);
}

void RegisterContainer(const View& view, const Container& container)
{
    const std::wstring handler = ToText(kByteStreamHandler.clsid, true);
    for (const wchar_t* name : {container.extension, container.mimeType})
    {
        try
        {
            view.SetText(Join({kHandlersKey, name}), handler.c_str(), kByteStreamHandler.name);
        }
        catch (const wil::ResultException& error)
        {
            // Windows protects the machine-wide keys of the types it opens itself, even from
            // administrators. We only help out with those, so they are left alone.
            if (error.GetErrorCode() != E_ACCESSDENIED || !view.Open(Join({kHandlersKey, name})))
            {
                throw;
            }
        }
    }
}

void DeleteHandler(const View& view, const wchar_t* type, const GUID& handler)
{
    const std::wstring path = Join({kHandlersKey, type});
    if (const wil::unique_hkey key = view.Open(path, KEY_READ | KEY_WRITE))
    {
        RegDeleteValueW(key.get(), ToText(handler, true).c_str());
    }
    view.DeleteIfEmpty(path);
}

// The Windows Imaging Component finds its decoders by a description in the registry.
void RegisterImageDecoder(const View& view)
{
    const std::wstring id = ToText(kImageDecoder.clsid, true);
    const std::wstring path = Join({kClassesKey, L"CLSID", id});
    const wil::unique_hkey key = view.Create(path);
    const std::pair<const wchar_t*, std::wstring> texts[] = {
        {L"FriendlyName", kImageDecoder.name},
        {L"Author", L"The LibreCodecs contributors"},
        {L"Vendor", ToText(VENDOR_LibreCodecs, true)},
        {L"Version", _CRT_WIDE(LIBRECODECS_VERSION) L".0"},
        {L"SpecVersion", L"1.0.0.0"},
        {L"ContainerFormat", ToText(GUID_ContainerFormatHeif, true)},
        {L"FileExtensions", ImageExtensions()},
        {L"MimeTypes", L"image/heic,image/heif,image/avif"},
    };
    for (const auto& [name, value] : texts)
    {
        wil::reg::set_value_string(key.get(), name, value.c_str());
    }
    const std::pair<const wchar_t*, DWORD> numbers[] = {
        {L"SupportsAnimation", 0},
        {L"SupportsChromakey", 0},
        {L"SupportsLossless", 1},
        {L"SupportsMultiframe", 0},
    };
    for (const auto& [name, value] : numbers)
    {
        wil::reg::set_value_dword(key.get(), name, value);
    }
    for (const GUID& format : {GUID_WICPixelFormat32bppBGR, GUID_WICPixelFormat32bppBGRA})
    {
        view.Create(Join({path, L"Formats", ToText(format, true)}));
    }

    DWORD index = 0;
    for (const std::string_view brand : kHeifBrands)
    {
        const std::string pattern = "ftyp" + std::string(brand);
        const std::string mask(pattern.size(), '\xff');
        const wil::unique_hkey patternKey = view.Create(Join({path, L"Patterns", std::to_wstring(index++)}));
        wil::reg::set_value_dword(patternKey.get(), L"Position", 4);
        wil::reg::set_value_dword(patternKey.get(), L"Length", static_cast<DWORD>(pattern.size()));
        wil::reg::set_value_dword(patternKey.get(), L"EndOfStream", 0);
        for (const auto& [name, bytes] : {std::pair{L"Pattern", &pattern}, std::pair{L"Mask", &mask}})
        {
            THROW_IF_WIN32_ERROR(RegSetValueExW(patternKey.get(), name, 0, REG_BINARY,
                                                reinterpret_cast<const BYTE*>(bytes->data()),
                                                static_cast<DWORD>(bytes->size())));
        }
    }

    const std::wstring instance = Join({kClassesKey, L"CLSID", ToText(CATID_WICBitmapDecoders, true), L"Instance", id});
    view.SetText(instance, L"CLSID", id);
    view.SetText(instance, L"FriendlyName", kImageDecoder.name);
}

void UnregisterImageDecoder(const View& view)
{
    const std::wstring category = Join({kClassesKey, L"CLSID", ToText(CATID_WICBitmapDecoders, true)});
    view.DeleteTree(Join({category, L"Instance", ToText(kImageDecoder.clsid, true)}));
    view.DeleteIfEmpty(Join({category, L"Instance"}));
    view.DeleteIfEmpty(category);
}

// Makes thumbnails of a file type our job. What was there before is kept for the removal.
void RegisterThumbnails(const View& view, const wchar_t* extension)
{
    const std::wstring provider = Join({kClassesKey, extension, L"ShellEx", kThumbnailInterface});
    std::wstring previous;
    if (const wil::unique_hkey key = view.Open(provider))
    {
        previous = wil::reg::try_get_value_string(key.get(), nullptr).value_or(L"");
    }
    view.SetText(Join({kProductKey, L"Thumbnails"}), extension, previous);
    view.SetText(provider, nullptr, ToText(kThumbnailProvider.clsid, true));
}

void UnregisterThumbnails(const View& view)
{
    for (const auto& [extension, previous] : ValuesOf(view, Join({kProductKey, L"Thumbnails"})))
    {
        const std::wstring shellKey = Join({kClassesKey, extension, L"ShellEx"});
        const std::wstring provider = Join({shellKey, kThumbnailInterface});
        const wil::unique_hkey key = view.Open(provider);
        if (!key || wil::reg::try_get_value_string(key.get(), nullptr) != ToText(kThumbnailProvider.clsid, true))
        {
            continue; // another program has taken over
        }
        if (previous.empty())
        {
            view.DeleteTree(provider);
            view.DeleteIfEmpty(shellKey);
            view.DeleteIfEmpty(Join({kClassesKey, extension}));
        }
        else
        {
            view.SetText(provider, nullptr, previous);
        }
    }
}

// Whether Windows or another program makes the thumbnails of a file type.
bool HasOtherThumbnails(const wchar_t* extension)
{
    for (const wchar_t* place : {L"", L"SystemFileAssociations\\"})
    {
        wil::unique_hkey key;
        const std::wstring path = place + Join({extension, L"ShellEx", kThumbnailInterface});
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS)
        {
            const std::wstring provider = wil::reg::try_get_value_string(key.get(), nullptr).value_or(L"");
            if (!provider.empty() && provider != ToText(kThumbnailProvider.clsid, true))
            {
                return true;
            }
        }
    }
    return false;
}

// Lets Explorer treat a file type Windows does not know as video or audio.
void RegisterFileType(const View& view, const Container& container)
{
    wil::unique_hkey known;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, container.extension, 0, KEY_READ, &known) == ERROR_SUCCESS &&
        wil::reg::try_get_value_string(known.get(), L"PerceivedType"))
    {
        // Windows knows what .ivf files are, for example, but not what they look like.
        if (container.isVideo && !HasOtherThumbnails(container.extension))
        {
            RegisterThumbnails(view, container.extension);
        }
        return;
    }
    const std::wstring key = Join({kClassesKey, container.extension});
    view.SetText(key, L"PerceivedType", container.isVideo ? L"video" : L"audio");
    view.SetText(key, L"Content Type", container.mimeType);
    if (container.isVideo)
    {
        RegisterThumbnails(view, container.extension);
    }
    // Remembered for the removal: the type may be changed by another program later.
    view.SetText(Join({kProductKey, L"FileTypes"}), container.extension, container.mimeType);
}

void UnregisterFileTypes(const View& view)
{
    for (const auto& [extension, mimeType] : ValuesOf(view, Join({kProductKey, L"FileTypes"})))
    {
        const std::wstring path = Join({kClassesKey, extension});
        if (const wil::unique_hkey key = view.Open(path, KEY_READ | KEY_WRITE);
            key && wil::reg::try_get_value_string(key.get(), L"Content Type") == mimeType)
        {
            RegDeleteValueW(key.get(), L"Content Type");
            RegDeleteValueW(key.get(), L"PerceivedType");
        }
        view.DeleteIfEmpty(path);
    }
}

std::optional<std::wstring> FindText(HKEY key, const std::wstring& name)
{
    return key ? wil::reg::try_get_value_string(key, name.c_str()) : std::nullopt;
}

// Names a component in a list of the user. The choice of another program stays.
void Prefer(HKEY list, const std::wstring& name, const std::wstring& clsid)
{
    if (!FindText(list, name))
    {
        wil::reg::set_value_string(list, name.c_str(), clsid.c_str());
    }
}

// The lists do not tell video from sound: the name of RLE with 16 colours is also that of Microsoft ADPCM. Such names
// are left to Windows. Our decoders are approved by their other names.
bool HasTwoMeanings(const Subtype& subtype) noexcept
{
    const bool isVideo = subtype.codec->kind == MediaKind::Video;
    return FindSubtype(isVideo ? MediaKind::Audio : MediaKind::Video, subtype.guid) != nullptr;
}

// A second name for what Windows has for a format, which nobody asks for. The list of the user replaces the one of
// Windows name by name: where it names our decoder, the other one is not approved any more. But that can still be of
// use: some pass sound on to an amplifier as it is, and Store apps would have no decoder for Opus after another user
// has removed LibreCodecs.
std::wstring SpareName(const Codec& codec)
{
    return ToText(SubtypesOf(codec).back().guid, true);
}

void PreferDecoders(const View& view, const View& windows, Scope scope, const std::vector<Subtype>& subtypes)
{
    const wil::unique_hkey list = view.Create(kPreferredDecodersKey);
    const wil::unique_hkey listOfWindows = windows.Open(kPreferredDecodersKey);
    for (const Subtype& subtype : subtypes)
    {
        const Codec& codec = *subtype.codec;
        const bool comesFirst = codec.rank == Rank::First && scope == Scope::AllUsers;
        if (IsPrivate(subtype) || HasTwoMeanings(subtype) || (codec.rank != Rank::Substitute && !comesFirst))
        {
            continue; // nobody else asks for it, or the decoder of Windows stays the first choice
        }
        const std::wstring name = ToText(subtype.guid, true);
        Prefer(list.get(), name,
               ToText(codec.kind == MediaKind::Video ? CLSID_VideoDecoder : CLSID_AudioDecoder, true));
        if (const auto displaced = FindText(listOfWindows.get(), name))
        {
            Prefer(list.get(), SpareName(codec), *displaced);
        }
    }
}

void PreferSources(const View& view, const View& windows)
{
    const wil::unique_hkey list = view.Create(kPreferredSourcesKey);
    const wil::unique_hkey listOfWindows = windows.Open(kPreferredSourcesKey);
    for (const Container& container : Containers())
    {
        for (const wchar_t* name : {container.extension, container.mimeType})
        {
            if (!FindText(listOfWindows.get(), name)) // otherwise Windows opens it itself
            {
                Prefer(list.get(), name, ToText(CLSID_ByteStreamHandler, true));
            }
        }
    }
    // The sources of Windows for these stay approved by the names we leave to them, such as .mks and .3gp.
    const std::wstring handler = ToText(kRescueHandler.clsid, true);
    for (const wchar_t* name : RescuedTypes())
    {
        const std::wstring path = Join({kHandlersKey, name});
        view.SetText(path, handler.c_str(), kRescueHandler.name);
        AllowSandboxedProcesses(view.Open(path, KEY_READ | WRITE_DAC).get()); // unlike the lists, this is private
        Prefer(list.get(), name, handler);
    }
}

} // namespace

std::vector<GUID> InputSubtypes(MediaKind kind, const std::vector<Subtype>& subtypes)
{
    std::vector<GUID> result;
    for (const Codec& codec : Codecs())
    {
        if (codec.kind != kind)
        {
            continue;
        }
        for (const Subtype& subtype : SubtypesOf(codec))
        {
            const bool isWanted = std::ranges::any_of(
                subtypes, [&](const Subtype& wanted) { return wanted.codec == &codec && wanted.guid == subtype.guid; });
            if (isWanted || IsPrivate(subtype))
            {
                result.push_back(subtype.guid);
            }
        }
    }
    return result;
}

std::span<const GUID> OutputSubtypes(MediaKind kind) noexcept
{
    static const GUID kVideo[] = {MFVideoFormat_NV12, MFVideoFormat_P010,  MFVideoFormat_YV12,
                                  MFVideoFormat_IYUV, MFVideoFormat_I420,  MFVideoFormat_YUY2,
                                  MFVideoFormat_Y210, MFVideoFormat_RGB32, MFVideoFormat_ARGB32};
    static const GUID kAudio[] = {MFAudioFormat_Float, MFAudioFormat_PCM};
    return kind == MediaKind::Video ? std::span<const GUID>(kVideo) : std::span<const GUID>(kAudio);
}

void Register(Scope scope, const Registration& registration)
{
    THROW_HR_IF(E_INVALIDARG, !registration.library.is_absolute());
    Unregister(scope);

    const auto views = ViewsOf(scope);
    for (size_t i = 0; i < views.size(); ++i)
    {
        const View& view = views[i];
        const std::filesystem::path& library = i == 0 ? registration.library : registration.library32;
        if (library.empty())
        {
            continue;
        }
        for (const ComponentClass* component : kClasses)
        {
            RegisterClass(view, *component, library);
        }
        RegisterImageDecoder(view);
        RegisterTransform(view, kVideoDecoder, MediaKind::Video, registration.subtypes);
        RegisterTransform(view, kAudioDecoder, MediaKind::Audio, registration.subtypes);
        for (const Container& container : Containers())
        {
            RegisterContainer(view, container);
        }
    }
    for (const Container& container : Containers())
    {
        RegisterFileType(views[0], container);
    }
    for (const wchar_t* extension : kImageExtensions)
    {
        RegisterThumbnails(views[0], extension);
    }
    views[0].SetText(kProductKey, L"Version", _CRT_WIDE(LIBRECODECS_VERSION));
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void Unregister(Scope scope)
{
    const auto views = ViewsOf(scope);
    UnregisterThumbnails(views[0]);
    UnregisterFileTypes(views[0]);
    for (const View& view : views)
    {
        for (const auto& [component, kind] :
             {std::pair{&kVideoDecoder, MediaKind::Video}, std::pair{&kAudioDecoder, MediaKind::Audio}})
        {
            const std::wstring id = ToText(component->clsid, false);
            const std::wstring categoryKey = Join({kTransformsKey, L"Categories", ToText(CategoryOf(kind), false)});
            view.DeleteTree(Join({kTransformsKey, id}));
            view.DeleteTree(Join({categoryKey, id}));
            view.DeleteIfEmpty(categoryKey);
        }
        view.DeleteIfEmpty(Join({kTransformsKey, L"Categories"}));
        DeleteTransformsIfEmpty(view);

        UnregisterImageDecoder(view);
        for (const ComponentClass* component : kClasses)
        {
            view.DeleteTree(Join({kClassesKey, L"CLSID", ToText(component->clsid, true)}));
        }
        for (const Container& container : Containers())
        {
            for (const wchar_t* name : {container.extension, container.mimeType})
            {
                DeleteHandler(view, name, CLSID_ByteStreamHandler);
            }
        }
        view.DeleteTree(kProductKey);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

std::optional<std::filesystem::path> RegisteredLibrary(Scope scope)
{
    const wil::unique_hkey key =
        ViewsOf(scope)[0].Open(Join({kClassesKey, L"CLSID", ToText(CLSID_VideoDecoder, true), L"InprocServer32"}));
    if (!key)
    {
        return std::nullopt;
    }
    const auto path = wil::reg::try_get_value_string(key.get(), nullptr);
    return path ? std::optional<std::filesystem::path>(*path) : std::nullopt;
}

void Approve(Scope scope, const std::vector<Subtype>& subtypes)
{
    WithdrawApproval();
    const View windows(Scope::AllUsers, KEY_WOW64_64KEY);
    for (const View& view : ViewsOf(Scope::CurrentUser))
    {
        PreferDecoders(view, windows, scope, subtypes);
        if (scope == Scope::AllUsers)
        {
            PreferSources(view, windows);
        }
    }
}

void WithdrawApproval()
{
    std::vector<std::wstring> ours; // what we have written: a value, or the name of one
    for (const GUID& clsid : {CLSID_VideoDecoder, CLSID_AudioDecoder, CLSID_ByteStreamHandler, CLSID_RescueHandler})
    {
        ours.push_back(ToText(clsid, true));
    }
    std::ranges::transform(Codecs(), std::back_inserter(ours), SpareName);
    const auto isOurs = [&](const std::wstring& text) { return std::ranges::find(ours, text) != ours.end(); };
    for (const View& view : ViewsOf(Scope::CurrentUser))
    {
        for (const wchar_t* list : {kPreferredDecodersKey, kPreferredSourcesKey})
        {
            for (const auto& [name, clsid] : ValuesOf(view, list))
            {
                if (isOurs(name) || isOurs(clsid))
                {
                    RegDeleteValueW(view.Open(list, KEY_READ | KEY_WRITE).get(), name.c_str());
                }
            }
            view.DeleteIfEmpty(list);
        }
        view.DeleteIfEmpty(kSourcesKey);
        DeleteTransformsIfEmpty(view);
        for (const wchar_t* name : RescuedTypes())
        {
            DeleteHandler(view, name, CLSID_RescueHandler);
        }
        view.DeleteIfEmpty(kHandlersKey);
        view.DeleteIfEmpty(kPlatformKey);
    }
}

} // namespace lc
