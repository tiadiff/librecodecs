#include "pch.h"

#include "setup/registration.h"
#include "common/guids.h"
#include "image/picture_formats.h"
#include "setup/containers.h"
#include "setup/permissions.h"

#include <shlobj.h>
#include <wil/registry.h>
#include <wil/win32_helpers.h>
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
constexpr wchar_t kVersion[] = L"Version";
// For users, the version that is on their lists, or that they do not want any.
constexpr wchar_t kApproved[] = L"Approved";
constexpr wchar_t kRefused[] = L"no";

// IThumbnailProvider, the kind of shell extension that makes thumbnails.
constexpr wchar_t kThumbnailInterface[] = L"{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kOldThumbnailInterface[] = L"{BB2E617C-0920-11D1-9A0B-00C04FC2D6C1}";

// The one of Windows for photos. It takes all colours for sRGB, and always decodes the whole picture.
constexpr wchar_t kPhotoThumbnails[] = L"{C7657C4A-9F68-40FA-A4DF-96BC08EB3551}";
constexpr wchar_t kOldPhotoThumbnails[] = L"{3F30C968-480A-4C6C-862D-EFC0897BB84B}";
// These only show files into which somebody has put a picture. So do we, and all others as well.
constexpr const wchar_t* kEmbeddedThumbnails[] = {
    L"{E64164EB-1AE0-4C50-BAEF-A413C2B3A4BC}", // of Windows, for .3mf
    L"{355822FC-86F1-4BE8-B5F0-A33736789641}", // Word
    L"{72B66649-3DBF-429F-BD6F-7774A9784B78}", // Excel
    L"{35C5242B-7455-4F9C-962B-369EA43ED6F3}", // PowerPoint
    L"{AFE9E2F0-5BBA-4169-A33B-EE3727AC3482}", // Visio
    L"{506F4668-F13E-4AA1-BB04-B43203AB3CC0}", // and its viewer
};

// What tells Explorer how large a photo is, and when it was taken. It comes with Windows and asks our decoders.
constexpr wchar_t kPhotoProperties[] = L"{A38B883C-1682-497E-97B0-0A3A9E801682}";
constexpr wchar_t kPropertyHandlersKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers";

// Whether an extension stands for music, a film or something else. That is what people can search for.
constexpr wchar_t kKindsKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\KindMap";

// The properties that Explorer shows: all of them in the dialog, some beside the files, and even fewer when the mouse
// rests on one.
constexpr wchar_t kAssociations[] = L"SystemFileAssociations";
constexpr const wchar_t* kPropertyLists[] = {L"FullDetails", L"PreviewDetails", L"InfoTip", L"ExtendedTileInfo"};

// The programs that offer to open a file type. Windows does not look at the text beside them, so we mark ours with it.
constexpr wchar_t kProgramsKey[] = L"OpenWithProgids";
constexpr wchar_t kOurMark[] = L"LibreCodecs";

// What the current user has chosen instead.
constexpr wchar_t kChoicesKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts";

// The media player of Windows 11, and the one for films that Windows 10 has.
constexpr const wchar_t* kPlayers[] = {L"Microsoft.ZuneMusic_", L"Microsoft.ZuneVideo_"};

// An editor that comes with Windows, and offers to open some of these films. Most people want to watch them.
constexpr wchar_t kEditor[] = L"Clipchamp.Clipchamp_";

// The kind of file that is opened with the photo viewer every Windows has.
constexpr wchar_t kPictureClass[] = L"LibreCodecs.Picture";
constexpr wchar_t kViewer[] = L"%ProgramFiles%\\Windows Photo Viewer\\PhotoViewer.dll";

struct ComponentClass
{
    const GUID& clsid;
    const wchar_t* name;
};

const ComponentClass kVideoDecoder{CLSID_VideoDecoder, L"LibreCodecs Video Decoder"};
const ComponentClass kAudioDecoder{CLSID_AudioDecoder, L"LibreCodecs Audio Decoder"};
const ComponentClass kByteStreamHandler{CLSID_ByteStreamHandler, L"LibreCodecs Media Source"};
const ComponentClass kRescueHandler{CLSID_RescueHandler, L"LibreCodecs Media Source for files Windows cannot play"};
const ComponentClass kThumbnailProvider{CLSID_ThumbnailProvider, L"LibreCodecs Thumbnail Provider"};
const ComponentClass kPropertyHandler{CLSID_PropertyHandler, L"LibreCodecs Property Handler"};
const ComponentClass kPropertyReader{CLSID_PropertyReader, L"LibreCodecs Property Reader"};
const ComponentClass kUserSetup{CLSID_UserSetup, L"LibreCodecs User Setup"};

std::vector<ComponentClass> Classes()
{
    std::vector<ComponentClass> classes = {kVideoDecoder,      kAudioDecoder,    kByteStreamHandler, kRescueHandler,
                                           kThumbnailProvider, kPropertyHandler, kPropertyReader,    kUserSetup};
    for (const ImagingClass& type : ImagingClasses())
    {
        classes.push_back({type.clsid, type.name});
    }
    return classes;
}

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

// The extensions or content types of all pictures of a decoder.
std::wstring List(const ImagingClass& type, std::vector<const wchar_t*> PictureFormat::* names)
{
    std::wstring list;
    for (const PictureFormat& format : type.formats)
    {
        for (const wchar_t* name : format.*names)
        {
            list += (list.empty() ? L"" : L",") + std::wstring(name);
        }
    }
    return list;
}

bool IsSame(const std::wstring& first, const std::wstring& second) noexcept
{
    return CompareStringOrdinal(first.c_str(), -1, second.c_str(), -1, TRUE) == CSTR_EQUAL;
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

    std::optional<std::wstring> FindText(const std::wstring& path, const wchar_t* name = nullptr) const
    {
        const wil::unique_hkey key = Open(path);
        return key ? wil::reg::try_get_value_string(key.get(), name) : std::nullopt;
    }

    // Empty when there is none.
    std::wstring Text(const std::wstring& path, const wchar_t* name = nullptr) const
    {
        return FindText(path, name).value_or(L"");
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

// The names and texts of all values of a key. Those that are no texts are empty.
using Values = std::vector<std::pair<std::wstring, std::wstring>>;
Values ValuesOf(HKEY key)
{
    Values values;
    if (key)
    {
        for (const auto& value : wil::make_range(wil::reg::value_iterator(key), wil::reg::value_iterator()))
        {
            const bool isText = value.type == REG_SZ;
            values.emplace_back(value.name, isText ? wil::reg::get_value_string(key, value.name.c_str()) : L"");
        }
    }
    return values;
}

Values ValuesOf(const View& view, const std::wstring& path)
{
    return ValuesOf(view.Open(path).get());
}

void RegisterClass(const View& view, const ComponentClass& component, const std::filesystem::path& library)
{
    const std::wstring key = Join({kClassesKey, L"CLSID", ToText(component.clsid, true)});
    view.SetText(key, nullptr, component.name);
    const std::wstring server = Join({key, L"InprocServer32"});
    view.SetText(server, nullptr, library.wstring());
    view.SetText(server, L"ThreadingModel", L"Both");
}

// Lets Windows start a process for the class, for programs that do not want to do its work themselves.
void RegisterProcess(const View& view, const ComponentClass& component)
{
    const std::wstring id = ToText(component.clsid, true);
    view.SetText(Join({kClassesKey, L"CLSID", id}), L"AppID", id);
    const std::wstring process = Join({kClassesKey, L"AppID", id});
    view.SetText(process, nullptr, component.name);
    view.SetText(process, L"DllSurrogate", L""); // the one of Windows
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
void RegisterImageDecoder(const View& view, const ImagingClass& type)
{
    const std::wstring id = ToText(type.clsid, true);
    const std::wstring path = Join({kClassesKey, L"CLSID", id});
    const wil::unique_hkey key = view.Create(path);
    const std::pair<const wchar_t*, std::wstring> texts[] = {
        {L"FriendlyName", type.name},
        {L"Author", L"The LibreCodecs contributors"},
        {L"Vendor", ToText(VENDOR_LibreCodecs, true)},
        {L"Version", _CRT_WIDE(LIBRECODECS_NUMERIC_VERSION) L".0"},
        {L"SpecVersion", L"1.0.0.0"},
        {L"ContainerFormat", ToText(type.container, true)},
        {L"FileExtensions", List(type, &PictureFormat::extensions)},
        {L"MimeTypes", List(type, &PictureFormat::mimeTypes)},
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
    for (const PictureFormat& format : type.formats)
    {
        for (const FilePattern& pattern : format.unknownToWindows.empty() ? format.patterns : format.unknownToWindows)
        {
            const wil::unique_hkey patternKey = view.Create(Join({path, L"Patterns", std::to_wstring(index++)}));
            wil::reg::set_value_dword(patternKey.get(), L"Position", pattern.position);
            wil::reg::set_value_dword(patternKey.get(), L"Length", static_cast<DWORD>(pattern.bytes.size()));
            wil::reg::set_value_dword(patternKey.get(), L"EndOfStream", 0);
            for (const auto& [name, bytes] : {std::pair{L"Pattern", &pattern.bytes}, std::pair{L"Mask", &pattern.mask}})
            {
                THROW_IF_WIN32_ERROR(RegSetValueExW(patternKey.get(), name, 0, REG_BINARY,
                                                    reinterpret_cast<const BYTE*>(bytes->data()),
                                                    static_cast<DWORD>(bytes->size())));
            }
        }
    }

    const std::wstring instance = Join({kClassesKey, L"CLSID", ToText(CATID_WICBitmapDecoders, true), L"Instance", id});
    view.SetText(instance, L"CLSID", id);
    view.SetText(instance, L"FriendlyName", type.name);
}

void UnregisterImageDecoders(const View& view)
{
    const std::wstring category = Join({kClassesKey, L"CLSID", ToText(CATID_WICBitmapDecoders, true)});
    for (const ImagingClass& type : ImagingClasses())
    {
        view.DeleteTree(Join({category, L"Instance", ToText(type.clsid, true)}));
    }
    view.DeleteIfEmpty(Join({category, L"Instance"}));
    view.DeleteIfEmpty(category);
}

// What Explorer asks us for because of an extension: thumbnails, for example. It is the text of a key, and the one that
// was there before is kept in a list for the removal.
struct Role
{
    const wchar_t* list;
    std::wstring (*place)(const std::wstring& extension);
    std::wstring ours;
};

const Role& Thumbnails()
{
    static const Role role{
        L"Thumbnails",
        [](const std::wstring& extension) { return Join({kClassesKey, extension, L"ShellEx", kThumbnailInterface}); },
        ToText(kThumbnailProvider.clsid, true),
    };
    return role;
}

const Role& PhotoThumbnails()
{
    static const Role role{L"PhotoThumbnails", Thumbnails().place, kPhotoThumbnails};
    return role;
}

const Role& Program()
{
    static const Role role{
        L"Programs",
        [](const std::wstring& extension) { return Join({kClassesKey, extension}); },
        kPictureClass,
    };
    return role;
}

const Role& PhotoProperties()
{
    static const Role role{
        L"Properties",
        [](const std::wstring& extension) { return Join({kPropertyHandlersKey, extension}); },
        kPhotoProperties,
    };
    return role;
}

const Role& MediaProperties()
{
    static const Role role{L"MediaProperties", PhotoProperties().place, ToText(kPropertyHandler.clsid, true)};
    return role;
}

void Take(const View& view, const Role& role, const wchar_t* extension)
{
    const std::wstring place = role.place(extension);
    view.SetText(Join({kProductKey, role.list}), extension, view.Text(place));
    view.SetText(place, nullptr, role.ours);
}

void GiveBack(const View& view, const Role& role, const View& lists)
{
    for (const auto& [extension, previous] : ValuesOf(lists, Join({kProductKey, role.list})))
    {
        const std::wstring place = role.place(extension);
        if (const wil::unique_hkey key = view.Open(place, KEY_READ | KEY_WRITE);
            key && wil::reg::try_get_value_string(key.get(), nullptr) == role.ours) // or another program has taken over
        {
            if (previous.empty())
            {
                RegDeleteValueW(key.get(), nullptr);
            }
            else
            {
                wil::reg::set_value_string(key.get(), nullptr, previous.c_str());
            }
        }
        view.DeleteIfEmpty(place);
        view.DeleteIfEmpty(Join({kClassesKey, extension, L"ShellEx"}));
        view.DeleteIfEmpty(Join({kClassesKey, extension}));
    }
}

// The extensions of all pictures that a viewer can show.
std::vector<const wchar_t*> PictureExtensions()
{
    std::vector<const wchar_t*> extensions;
    for (const ImagingClass& type : ImagingClasses())
    {
        for (const PictureFormat& format : type.formats)
        {
            extensions.insert(extensions.end(), format.extensions.begin(), format.extensions.end());
        }
    }
    std::ranges::transform(OtherNames(), std::back_inserter(extensions), &OtherName::extension);
    return extensions;
}

// The extensions of all files that we open.
std::vector<const wchar_t*> Extensions()
{
    std::vector<const wchar_t*> extensions = PictureExtensions();
    std::ranges::transform(Containers(), std::back_inserter(extensions), &Container::extension);
    std::ranges::copy(PreviewExtensions(), std::back_inserter(extensions));
    return extensions;
}

// The first versions kept no list, and an older version that replaces a newer one deletes a list that it does not know.
// So everything that names us goes, whether it is on the list or not.
void GiveBackEverywhere(const View& view, const Role& role)
{
    const std::wstring list = Join({kProductKey, role.list});
    for (const wchar_t* extension : Extensions())
    {
        if (view.Text(role.place(extension)) == role.ours && view.Text(list, extension).empty())
        {
            view.SetText(list, extension, L"");
        }
    }
    GiveBack(view, role, view);
}

// What Windows and all programs have registered together.
wil::unique_hkey OpenClass(const std::wstring& path)
{
    wil::unique_hkey key;
    RegOpenKeyExW(HKEY_CLASSES_ROOT, path.c_str(), 0, KEY_READ, &key);
    return key;
}

std::wstring TextOfClass(const std::wstring& path, const wchar_t* name = nullptr)
{
    const wil::unique_hkey key = OpenClass(path);
    return key ? wil::reg::try_get_value_string(key.get(), name).value_or(L"") : L"";
}

bool HasOtherThumbnailsAt(const std::wstring& place, const wchar_t* interfaceId)
{
    const std::wstring provider = TextOfClass(Join({place, L"ShellEx", interfaceId}));
    const auto isProvider = [&](const wchar_t* other) { return IsSame(provider, other); };
    return !provider.empty() && !IsSame(provider, ToText(kThumbnailProvider.clsid, true)) &&
           !isProvider(kPhotoThumbnails) && !isProvider(kOldPhotoThumbnails) &&
           std::ranges::none_of(kEmbeddedThumbnails, isProvider);
}

// Whether Windows or another program makes the thumbnails of a file type, and does it better than we could.
bool HasOtherThumbnails(const wchar_t* extension)
{
    return HasOtherThumbnailsAt(extension, kThumbnailInterface) ||
           HasOtherThumbnailsAt(Join({L"SystemFileAssociations", extension}), kThumbnailInterface);
}

// Programs that know their files best often use an older way, or name the program instead of the extension.
bool HasThumbnailsOfItsProgram(const wchar_t* extension)
{
    const auto hasProvider = [](const std::wstring& type) {
        return !type.empty() &&
               (HasOtherThumbnailsAt(type, kThumbnailInterface) || HasOtherThumbnailsAt(type, kOldThumbnailInterface));
    };
    const std::wstring program = TextOfClass(extension);
    if (HasOtherThumbnails(extension) || HasOtherThumbnailsAt(extension, kOldThumbnailInterface) ||
        hasProvider(program))
    {
        return true;
    }
    // A name can lead nowhere (ddsfile, for example). Windows then finds Paint.NET in OpenWithProgids. Conversely,
    // an alternative must not prevent us from helping the actual program when it has no provider of its own.
    if (!program.empty() && program != kPictureClass && OpenClass(Join({program, L"shell"})))
    {
        return false;
    }
    const Values offers = ValuesOf(OpenClass(Join({extension, kProgramsKey})).get());
    return std::ranges::any_of(offers, [&](const auto& offer) {
        return offer.second != kOurMark && hasProvider(offer.first) && OpenClass(Join({offer.first, L"shell"}));
    });
}

// The app from the Store that opens a kind of file, if it is one.
std::wstring AppOf(const std::wstring& type)
{
    return TextOfClass(Join({type, L"Application"}), L"AppUserModelID");
}

// Whether a program opens files of a type, or has offered to. Apps from the Store are entered for every user
// separately, so this only holds for the user of this process. An update is installed by Windows itself, which has no
// apps.
bool HasProgram(const wchar_t* extension)
{
    const auto isUsable = [](const std::wstring& type) {
        // Ours may still be there from an installation for one user, which is removed afterwards.
        return !type.empty() && type != kPictureClass && OpenClass(Join({type, L"shell"})) &&
               !AppOf(type).starts_with(kEditor);
    };
    const Values offers = ValuesOf(OpenClass(Join({extension, kProgramsKey})).get());
    return isUsable(TextOfClass(extension)) || std::ranges::any_of(offers, [&](const auto& offer) {
               return offer.second != kOurMark && isUsable(offer.first);
           });
}

// The old extension of Visio templates is also one of Targa. Do not decide from the extension alone, or from the
// registering user's choice of a program when updating the whole machine.
constexpr wchar_t kVisioType[] = L"application/vnd.visio";

bool IsVisioTemplate(const View& view, const std::wstring& extension)
{
    return IsSame(extension, L".vst") && IsSame(view.Text(Join({kClassesKey, extension})), L"Visio.Template.11") &&
           IsSame(view.Text(Join({kClassesKey, L".vsd"})), L"Visio.Drawing.11") &&
           IsSame(view.Text(Join({kClassesKey, L".vsd"}), L"Content Type"), kVisioType);
}

// Lets Explorer treat a file type Windows does not know as "video", "audio" or "image".
void RegisterFileType(const View& view, const wchar_t* extension, const wchar_t* mimeType, const wchar_t* kind)
{
    const std::wstring key = Join({kClassesKey, extension});
    if (!TextOfClass(extension, L"PerceivedType").empty() || view.FindText(key, L"PerceivedType") ||
        IsVisioTemplate(view, extension))
    {
        return;
    }
    // A program can replace either value independently of the other. Record only what we enter.
    view.SetText(Join({kProductKey, L"FileTypes"}), extension, kind);
    view.SetText(key, L"PerceivedType", kind);
    if (TextOfClass(extension, L"Content Type").empty() && !view.FindText(key, L"Content Type"))
    {
        view.SetText(Join({kProductKey, L"ContentTypes"}), extension, mimeType);
        view.SetText(key, L"Content Type", mimeType);
    }
}

// Before the two values were recorded separately, the list only had the MIME type when we entered both.
const wchar_t* OldFileKind(const std::wstring& extension)
{
    for (const Container& container : Containers())
    {
        if (!container.isShared && IsSame(extension, container.extension))
        {
            return container.isVideo ? L"video" : L"audio";
        }
    }
    return L"image";
}

void UnregisterFileTypes(const View& view)
{
    const bool from015 = view.Text(kProductKey, kVersion) == L"0.15.0";
    const std::wstring names = Join({kProductKey, L"ContentTypes"});
    for (const auto& [extension, ours] : ValuesOf(view, Join({kProductKey, L"FileTypes"})))
    {
        const std::wstring path = Join({kClassesKey, extension});
        const auto key = view.Open(path, KEY_READ | KEY_WRITE);
        if (!key)
        {
            continue;
        }
        const bool old = ours.find(L'/') != std::wstring::npos;
        const std::wstring name = old ? ours : view.Text(names, extension.c_str());
        const std::wstring kind = old ? OldFileKind(extension) : ours;
        const bool hasName = !name.empty() && view.Text(path, L"Content Type") == name;
        if ((!old || hasName) && !kind.empty() && view.Text(path, L"PerceivedType") == kind)
        {
            RegDeleteValueW(key.get(), L"PerceivedType");
        }
        if (hasName)
        {
            // 0.15.0 also wrote over existing names. Windows knows SVG in both directions; Visio still identifies
            // its templates and supplies their MIME type through its drawings. Do not infer a name in other cases.
            if (from015 && name == L"image/x-tga" && IsVisioTemplate(view, extension))
            {
                wil::reg::set_value_string(key.get(), L"Content Type", kVisioType);
            }
            else if (!from015 ||
                     !IsSame(view.Text(Join({kClassesKey, L"MIME\\Database\\Content Type", name}), L"Extension"),
                             extension))
            {
                RegDeleteValueW(key.get(), L"Content Type");
            }
        }
        view.DeleteIfEmpty(path);
    }
}

// Nearly no program opens the rarer pictures. The photo viewer of older versions of Windows does, now that there is a
// decoder: it is still there, but only registered for TIFF. This is how.
void RegisterViewer(const View& view)
{
    const auto setExpandable = [&](const std::wstring& path, const wchar_t* name, const std::wstring& value) {
        wil::reg::set_value_expanded_string(view.Create(path).get(), name, value.c_str());
    };
    const std::wstring key = Join({kClassesKey, kPictureClass});
    const std::wstring open = Join({key, L"shell\\open"});
    setExpandable(Join({key, L"DefaultIcon"}), nullptr, L"%SystemRoot%\\System32\\imageres.dll,-72");
    setExpandable(open, L"MuiVerb", std::wstring(L"@") + kViewer + L",-3043");
    setExpandable(Join({open, L"command"}), nullptr,
                  std::wstring(L"%SystemRoot%\\System32\\rundll32.exe \"") + kViewer + L"\", ImageView_Fullscreen %1");
    view.SetText(Join({open, L"DropTarget"}), L"Clsid", L"{FFE2A43C-56B9-4BF5-9A79-CC6D4285608A}");
}

void RegisterPictures(const View& view)
{
    wil::unique_cotaskmem_string viewer;
    const bool hasViewer = SUCCEEDED(wil::ExpandEnvironmentStringsW(kViewer, viewer)) &&
                           GetFileAttributesW(viewer.get()) != INVALID_FILE_ATTRIBUTES;
    if (hasViewer)
    {
        RegisterViewer(view);
    }
    const auto registerPicture = [&](const wchar_t* extension, const wchar_t* mimeType, const Role& thumbnails) {
        RegisterFileType(view, extension, mimeType, L"image");
        if (!HasThumbnailsOfItsProgram(extension))
        {
            Take(view, thumbnails, extension);
        }
    };
    for (const ImagingClass& type : ImagingClasses())
    {
        for (const PictureFormat& format : type.formats)
        {
            for (const wchar_t* extension : format.extensions)
            {
                registerPicture(extension, format.mimeTypes.front(), Thumbnails());
            }
        }
    }
    for (const OtherName& name : OtherNames())
    {
        registerPicture(name.extension, name.mimeType, PhotoThumbnails());
    }
    for (const wchar_t* extension : PreviewExtensions())
    {
        if (!HasThumbnailsOfItsProgram(extension))
        {
            Take(view, Thumbnails(), extension);
        }
    }
}

void UnregisterPictures(const View& view)
{
    for (const wchar_t* extension : Extensions())
    {
        const std::wstring programs = Join({kClassesKey, extension, kProgramsKey});
        if (const wil::unique_hkey key = view.Open(programs, KEY_READ | KEY_WRITE);
            key && RegDeleteValueW(key.get(), kPictureClass) == ERROR_SUCCESS)
        {
            view.DeleteIfEmpty(programs);
        }
    }
    GiveBackEverywhere(view, Program());
    GiveBack(view, PhotoThumbnails(), view); // of Windows, like the properties below
    view.DeleteTree(Join({kClassesKey, kPictureClass}));
}

std::optional<std::wstring> FindText(HKEY key, const std::wstring& name)
{
    return key ? wil::reg::try_get_value_string(key, name.c_str()) : std::nullopt;
}

constexpr wchar_t kFilm[] = L"Video";
constexpr wchar_t kMusic[] = L"Music";
constexpr wchar_t kPicture[] = L"Picture";

void RegisterKind(const View& view, const wchar_t* extension, const wchar_t* kind)
{
    if (!view.FindText(kKindsKey, extension))
    {
        view.SetText(Join({kProductKey, L"Kinds"}), extension, kind);
        view.SetText(kKindsKey, extension, kind);
    }
}

void UnregisterKinds(const View& view, const View& lists)
{
    const wil::unique_hkey kinds = view.Open(kKindsKey, KEY_READ | KEY_WRITE);
    if (!kinds)
    {
        return;
    }
    if (const wil::unique_hkey list = view.Open(Join({kProductKey, L"Kinds"})))
    {
        for (const auto& [extension, ours] : ValuesOf(list.get()))
        {
            if (FindText(kinds.get(), extension) == ours)
            {
                RegDeleteValueW(kinds.get(), extension.c_str());
            }
        }
    }
    else if (view.Open(Join({kClassesKey, L"CLSID", ToText(kPropertyHandler.clsid, true)})))
    {
        // 0.15.0 did not record the kinds. If it left a picture type to another program, do not claim that
        // program's "Picture" entry either. The file type list is shared by the two views, even before sign-in.
        const bool from015 = lists.Text(kProductKey, kVersion) == L"0.15.0";
        const std::wstring types = Join({kProductKey, L"FileTypes"});
        for (const wchar_t* extension : PictureExtensions())
        {
            if (view.Text(kKindsKey, extension) == kPicture && (!from015 || lists.FindText(types, extension)))
            {
                RegDeleteValueW(kinds.get(), extension);
            }
        }
        for (const Container& container : Containers())
        {
            if (!container.isShared &&
                view.Text(kKindsKey, container.extension) == (container.isVideo ? kFilm : kMusic))
            {
                RegDeleteValueW(kinds.get(), container.extension);
            }
        }
    }
}

// Shows the same about a file as Windows does about the formats it knows itself.
void RegisterPropertyLists(const View& view, const Container& container)
{
    const std::wstring place = Join({kAssociations, container.extension});
    const wchar_t* example = container.isVideo ? L".mkv" : L".flac";
    Values lists;
    for (const wchar_t* list : kPropertyLists)
    {
        std::wstring properties = TextOfClass(Join({kAssociations, example}), list);
        // Who has music in such formats wants to know this, but Windows leaves it out.
        const std::wstring_view rate = L"System.Audio.EncodingBitrate;";
        if (const size_t position = properties.find(rate);
            position != properties.npos && properties.find(L"System.Audio.ChannelCount") == properties.npos)
        {
            properties.insert(position + rate.size(),
                              L"System.Audio.ChannelCount;System.Audio.SampleRate;System.Audio.SampleSize;");
        }
        if (const std::wstring present = TextOfClass(place, list); !present.empty() && present != properties)
        {
            return; // somebody else wants something else
        }
        lists.emplace_back(list, properties);
    }
    for (const auto& [list, properties] : lists)
    {
        if (!properties.empty())
        {
            view.SetText(Join({kClassesKey, place}), list.c_str(), properties);
            // For the removal
            view.SetText(Join({kProductKey, L"PropertyLists", example}), list.c_str(), properties);
            view.SetText(Join({kProductKey, L"PropertyLists"}), container.extension, example);
        }
    }
}

// Explorer only looks for these where they are for all users. It would be good to say more about Matroska files than
// Windows, which only knows how long they take and what they are called. But for its own formats it has another list,
// which is protected even from administrators.
void RegisterProperties(const View& view)
{
    view.Create(Join({kProductKey, L"Kinds"})); // even an empty list tells this version from an older one
    const auto takeIfFree = [&](const Role& role, const wchar_t* extension) {
        const bool isFree = !view.Open(role.place(extension));
        if (isFree)
        {
            Take(view, role, extension);
        }
        return isFree;
    };
    const auto registerPicture = [&](const wchar_t* extension) {
        takeIfFree(PhotoProperties(), extension);
        RegisterKind(view, extension, kPicture);
    };
    for (const ImagingClass& type : ImagingClasses())
    {
        for (const PictureFormat& format : type.formats)
        {
            std::ranges::for_each(format.extensions, registerPicture);
        }
    }
    std::ranges::for_each(OtherNames(), registerPicture, &OtherName::extension);
    for (const Container& container : Containers())
    {
        if (container.isShared)
        {
            continue; // Windows reads the properties of documents as long as nobody else says that he can
        }
        if (takeIfFree(MediaProperties(), container.extension))
        {
            RegisterPropertyLists(view, container);
        }
        RegisterKind(view, container.extension, container.isVideo ? kFilm : kMusic);
    }
}

void UnregisterProperties(const View& view)
{
    GiveBack(view, PhotoProperties(), view); // these name a handler of Windows, which others may want as well
    GiveBackEverywhere(view, MediaProperties());
    for (const auto& [extension, example] : ValuesOf(view, Join({kProductKey, L"PropertyLists"})))
    {
        const std::wstring place = Join({kClassesKey, kAssociations, extension});
        for (const auto& [list, properties] : ValuesOf(view, Join({kProductKey, L"PropertyLists", example})))
        {
            const wil::unique_hkey key = view.Open(place, KEY_READ | KEY_WRITE);
            if (FindText(key.get(), list) == properties)
            {
                RegDeleteValueW(key.get(), list.c_str());
            }
        }
        view.DeleteIfEmpty(place);
    }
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

// The formats for which somebody else has registered a decoder, whether it works or not.
std::vector<GUID> SubtypesOfOthers(const View& windows)
{
    std::vector<GUID> subtypes;
    for (const MediaKind kind : {MediaKind::Video, MediaKind::Audio})
    {
        const std::wstring category = Join({kTransformsKey, L"Categories", ToText(CategoryOf(kind), false)});
        const wil::unique_hkey decoders = windows.Open(category);
        if (!decoders)
        {
            continue;
        }
        for (const auto& decoder : wil::make_range(wil::reg::key_iterator(decoders.get()), wil::reg::key_iterator()))
        {
            const wil::unique_hkey key = windows.Open(Join({kTransformsKey, decoder.name}));
            DWORD size = 0;
            if (IsSame(decoder.name, ToText(CLSID_VideoDecoder, false)) ||
                IsSame(decoder.name, ToText(CLSID_AudioDecoder, false)) || !key ||
                RegGetValueW(key.get(), nullptr, L"InputTypes", RRF_RT_REG_BINARY, nullptr, nullptr, &size) !=
                    ERROR_SUCCESS)
            {
                continue;
            }
            std::vector<MFT_REGISTER_TYPE_INFO> types(size / sizeof(MFT_REGISTER_TYPE_INFO));
            size = static_cast<DWORD>(types.size() * sizeof(MFT_REGISTER_TYPE_INFO));
            if (RegGetValueW(key.get(), nullptr, L"InputTypes", RRF_RT_REG_BINARY, nullptr, types.data(), &size) ==
                ERROR_SUCCESS)
            {
                std::ranges::transform(types, std::back_inserter(subtypes), &MFT_REGISTER_TYPE_INFO::guidSubtype);
            }
        }
    }
    return subtypes;
}

// Store apps read the whole list whenever they open a file, and that takes four times as long for twice as many names.
// With one for each of our formats, every song began five seconds late. A single name approves a decoder for all that
// it is registered for. The others are only needed where somebody else would be asked before it.
void PreferDecoders(const View& view, const View& windows, Scope scope, const std::vector<Subtype>& subtypes)
{
    const wil::unique_hkey list = view.Create(kPreferredDecodersKey);
    const wil::unique_hkey listOfWindows = windows.Open(kPreferredDecodersKey);
    const std::vector<GUID> others = SubtypesOfOthers(windows);
    for (const Subtype& subtype : subtypes)
    {
        const Codec& codec = *subtype.codec;
        const bool comesFirst = codec.rank == Rank::First && scope == Scope::AllUsers;
        if (IsPrivate(subtype) || HasTwoMeanings(subtype) || (codec.rank != Rank::Substitute && !comesFirst))
        {
            continue; // nobody else asks for it, or the decoder of Windows stays the first choice
        }
        const std::wstring name = ToText(subtype.guid, true);
        const auto displaced = FindText(listOfWindows.get(), name);
        if (!displaced && std::ranges::find(others, subtype.guid) == others.end())
        {
            continue;
        }
        Prefer(list.get(), name,
               ToText(codec.kind == MediaKind::Video ? CLSID_VideoDecoder : CLSID_AudioDecoder, true));
        if (displaced)
        {
            Prefer(list.get(), SpareName(codec), *displaced);
        }
    }
    for (const GUID& decoder : {CLSID_VideoDecoder, CLSID_AudioDecoder})
    {
        const std::wstring id = ToText(decoder, true);
        Prefer(list.get(), id, id); // no format has this name
    }
}

// The same for a source of Windows.
std::wstring SpareName(const wchar_t* type)
{
    return std::wstring(L"LibreCodecs ") + type;
}

bool IsRescued(const std::wstring& type)
{
    return std::ranges::any_of(RescuedTypes(), [&](const wchar_t* name) { return _wcsicmp(name, type.c_str()) == 0; });
}

// Whether somebody else is registered for a type of files too.
bool HasOtherHandler(const View& windows, const wchar_t* type)
{
    return std::ranges::any_of(ValuesOf(windows, Join({kHandlersKey, type})), [](const auto& handler) {
        return !IsSame(handler.first, ToText(CLSID_ByteStreamHandler, true));
    });
}

// This list has to be short as well.
void PreferSources(const View& view, const View& windows)
{
    const wil::unique_hkey list = view.Create(kPreferredSourcesKey);
    const wil::unique_hkey listOfWindows = windows.Open(kPreferredSourcesKey);
    for (const Container& container : Containers())
    {
        for (const wchar_t* name : {container.extension, container.mimeType})
        {
            // What is on the list of Windows, it opens itself. The others only need a name where somebody else would be
            // asked before.
            if (!FindText(listOfWindows.get(), name) && (IsRescued(name) || HasOtherHandler(windows, name)))
            {
                Prefer(list.get(), name, ToText(CLSID_ByteStreamHandler, true));
            }
        }
    }
    Prefer(list.get(), kOurMark, ToText(CLSID_ByteStreamHandler, true)); // approves it for all other types
    const std::wstring handler = ToText(kRescueHandler.clsid, true);
    const Values sourcesOfWindows = ValuesOf(listOfWindows.get());
    for (const wchar_t* name : RescuedTypes())
    {
        const std::wstring path = Join({kHandlersKey, name});
        view.SetText(path, handler.c_str(), kRescueHandler.name);
        AllowSandboxedProcesses(view.Open(path, KEY_READ | WRITE_DAC).get()); // unlike the lists, this is private
        Prefer(list.get(), name, handler);
        // Most sources of Windows stay approved by the names we leave to them, such as .mks and .3gpp.
        const auto displaced = FindText(listOfWindows.get(), name);
        const auto isNameLeft = [&](const auto& source) {
            return _wcsicmp(source.second.c_str(), displaced->c_str()) == 0 && !IsRescued(source.first);
        };
        if (displaced && std::ranges::none_of(sourcesOfWindows, isNameLeft))
        {
            Prefer(list.get(), SpareName(name), *displaced);
        }
    }
}

// The kind of file that the media player of Windows opens. Its name is different for every app, and only the current
// user has it.
std::wstring FindPlayer(const wchar_t* knownExtension)
{
    const Values offers = ValuesOf(OpenClass(Join({knownExtension, kProgramsKey})).get());
    for (const wchar_t* player : kPlayers)
    {
        const auto found =
            std::ranges::find_if(offers, [&](const auto& offer) { return AppOf(offer.first).starts_with(player); });
        if (found != offers.end())
        {
            return found->first;
        }
    }
    return {};
}

// Whether no program opens a type, and the user has not chosen one either.
bool IsFree(const View& view, const wchar_t* extension)
{
    return !view.Open(Join({kChoicesKey, extension, L"UserChoice"})) && !HasProgram(extension);
}

// No program is responsible for most of the files that only we can open. The media player plays them now, but does not
// say so, because it only knows the formats of Windows. Somebody who has made a choice keeps it.
void OfferPlayer(const View& view)
{
    const std::wstring films = FindPlayer(L".mkv");
    const std::wstring music = FindPlayer(L".flac");
    for (const Container& container : Containers())
    {
        const std::wstring& player = container.isVideo ? films : music;
        if (!player.empty() && !container.isShared && IsFree(view, container.extension))
        {
            view.SetText(Join({kClassesKey, container.extension, kProgramsKey}), player.c_str(), kOurMark);
        }
    }
}

// The same for pictures. Photos opens many of them, which nobody but the user knows.
void OfferViewer(const View& view)
{
    if (!OpenClass(Join({kPictureClass, L"shell"})))
    {
        return; // a server does not have the viewer
    }
    for (const wchar_t* extension : PictureExtensions())
    {
        if (!IsFree(view, extension))
        {
            continue;
        }
        view.SetText(Join({kClassesKey, extension, kProgramsKey}), kPictureClass, kOurMark);
        // An offer is not enough if the type has a name already that leads to no program: then Windows says that there
        // is none. In all other cases, a program that is installed later for everybody can still enter itself.
        const std::wstring name = TextOfClass(extension);
        if (!name.empty() && OpenClass(name))
        {
            Take(view, Program(), extension);
        }
    }
}

void WithdrawOffers(const View& view)
{
    GiveBack(view, Program(), view);
    view.DeleteTree(Join({kProductKey, Program().list}));
    for (const wchar_t* extension : Extensions())
    {
        const std::wstring type = Join({kClassesKey, extension});
        const std::wstring programs = Join({type, kProgramsKey});
        bool isOurs = false;
        for (const auto& [program, mark] : ValuesOf(view, programs))
        {
            if (mark == kOurMark)
            {
                RegDeleteValueW(view.Open(programs, KEY_READ | KEY_WRITE).get(), program.c_str());
                isOurs = true;
            }
        }
        if (isOurs) // an empty key of somebody else stays
        {
            view.DeleteIfEmpty(programs);
            view.DeleteIfEmpty(type);
        }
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
        for (const ComponentClass& component : Classes())
        {
            RegisterClass(view, component, library);
        }
        RegisterProcess(view, kPropertyReader);
        RegisterProcess(view, kUserSetup); // the Task Scheduler does not load libraries of others
        // Files that are still being written may be looked at too.
        const std::wstring handler = Join({kClassesKey, L"CLSID", ToText(kPropertyHandler.clsid, true)});
        wil::reg::set_value_dword(view.Create(handler).get(), L"EnableShareDenyNone", 1);
        for (const ImagingClass& type : ImagingClasses())
        {
            RegisterImageDecoder(view, type);
        }
        RegisterTransform(view, kVideoDecoder, MediaKind::Video, registration.subtypes);
        RegisterTransform(view, kAudioDecoder, MediaKind::Audio, registration.subtypes);
        for (const Container& container : Containers())
        {
            RegisterContainer(view, container);
        }
        if (scope == Scope::AllUsers)
        {
            RegisterProperties(view);
        }
    }
    for (const Container& container : Containers())
    {
        if (container.isShared)
        {
            continue;
        }
        RegisterFileType(views[0], container.extension, container.mimeType, container.isVideo ? L"video" : L"audio");
        // Windows knows what .ivf files are, for example, but not what they look like.
        if (!HasOtherThumbnails(container.extension))
        {
            Take(views[0], Thumbnails(), container.extension);
        }
    }
    RegisterPictures(views[0]);
    views[0].SetText(kProductKey, kVersion, _CRT_WIDE(LIBRECODECS_VERSION));
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void Unregister(Scope scope)
{
    const auto views = ViewsOf(scope);
    UnregisterPictures(views[0]);
    GiveBackEverywhere(views[0], Thumbnails());
    for (const View& view : views)
    {
        UnregisterKinds(view, views[0]);
    }
    UnregisterFileTypes(views[0]);
    // Version 0.10.0 only wrote these for 64-bit programs, and deletes the list of the others when it replaces this
    // one.
    GiveBack(views[1], PhotoProperties(), views[0]);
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

        UnregisterImageDecoders(view);
        UnregisterProperties(view);
        for (const ComponentClass& component : Classes())
        {
            view.DeleteTree(Join({kClassesKey, L"CLSID", ToText(component.clsid, true)}));
        }
        for (const ComponentClass& component : {kPropertyReader, kUserSetup})
        {
            view.DeleteTree(Join({kClassesKey, L"AppID", ToText(component.clsid, true)}));
        }
        view.DeleteIfEmpty(Join({kClassesKey, L"AppID"}));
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

std::wstring RegisteredVersion(Scope scope)
{
    return ViewsOf(scope)[0].Text(kProductKey, kVersion);
}

void Approve(Scope scope, const std::vector<Subtype>& subtypes)
{
    WithdrawApproval();
    const auto views = ViewsOf(Scope::CurrentUser);
    const View windows(Scope::AllUsers, KEY_WOW64_64KEY);
    for (const View& view : views)
    {
        PreferDecoders(view, windows, scope, subtypes);
        if (scope == Scope::AllUsers)
        {
            PreferSources(view, windows);
        }
    }
    OfferViewer(views[0]); // file types are the same for both
    if (scope == Scope::AllUsers)
    {
        OfferPlayer(views[0]);
    }
    if (scope == Scope::AllUsers)
    {
        views[0].SetText(kProductKey, kApproved, _CRT_WIDE(LIBRECODECS_VERSION));
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

bool NeedsApproval()
{
    const std::wstring approved = ViewsOf(Scope::CurrentUser)[0].Text(kProductKey, kApproved);
    return approved != kRefused && approved != RegisteredVersion(Scope::AllUsers) && RegisteredLibrary(Scope::AllUsers);
}

void RefuseApproval()
{
    ViewsOf(Scope::CurrentUser)[0].SetText(kProductKey, kApproved, kRefused);
}

void WithdrawApproval()
{
    std::vector<std::wstring> ours; // what we have written: a value, or the name of one
    for (const GUID& clsid : {CLSID_VideoDecoder, CLSID_AudioDecoder, CLSID_ByteStreamHandler, CLSID_RescueHandler})
    {
        ours.push_back(ToText(clsid, true));
    }
    for (const Codec& codec : Codecs())
    {
        ours.push_back(SpareName(codec));
    }
    for (const wchar_t* type : RescuedTypes())
    {
        ours.push_back(SpareName(type));
    }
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
        WithdrawOffers(view);
        for (const wchar_t* name : RescuedTypes())
        {
            DeleteHandler(view, name, CLSID_RescueHandler);
        }
        view.DeleteIfEmpty(kHandlersKey);
        view.DeleteIfEmpty(kPlatformKey);
        if (const wil::unique_hkey product = view.Open(kProductKey, KEY_READ | KEY_WRITE))
        {
            RegDeleteValueW(product.get(), kApproved);
        }
        view.DeleteIfEmpty(kProductKey);
    }
}

} // namespace lc
