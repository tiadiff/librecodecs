// The table of formats, and what the installation writes to the registry.

#include "pch.h"

#include "codecs/codec_table.h"
#include "common/guids.h"
#include "image/picture_formats.h"
#include "setup/containers.h"
#include "setup/registration.h"
#include "setup/support.h"

#include <aclapi.h>
#include <gtest/gtest.h>
#include <sddl.h>
#include <wil/registry.h>
#include <wil/win32_helpers.h>

#include <filesystem>
#include <map>
#include <set>

namespace lctest
{
namespace
{

struct GuidLess
{
    bool operator()(const GUID& a, const GUID& b) const { return memcmp(&a, &b, sizeof(GUID)) < 0; }
};

// --- The table ------------------------------------------------------------------------------------------------------

TEST(CodecTable, HasADecoderForEverything)
{
    for (const lc::Codec& codec : lc::Codecs())
    {
        const AVCodec* decoder = codec.avCodecId == AV_CODEC_ID_AV1 ? avcodec_find_decoder_by_name("libdav1d")
                                                                    : avcodec_find_decoder(codec.avCodecId);
        ASSERT_NE(decoder, nullptr) << codec.id;
        EXPECT_EQ(decoder->type, codec.kind == lc::MediaKind::Video ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO)
            << codec.id;
    }
}

TEST(CodecTable, IsUnambiguous)
{
    std::set<std::string_view> ids;
    std::map<lc::MediaKind, std::set<GUID, GuidLess>> guids;
    for (const lc::Codec& codec : lc::Codecs())
    {
        EXPECT_TRUE(ids.insert(codec.id).second) << codec.id << " is there twice";
        EXPECT_EQ(lc::FindCodec(codec.id), &codec);
        const auto subtypes = lc::SubtypesOf(codec);
        ASSERT_FALSE(subtypes.empty()) << codec.id;
        EXPECT_EQ(subtypes[0].guid, lc::PreferredSubtype(codec));
        EXPECT_EQ(std::ranges::count_if(subtypes, lc::IsPrivate), 1) << codec.id;
        EXPECT_TRUE(lc::IsPrivate(subtypes.back())) << codec.id;
        EXPECT_GT(subtypes.back().guid.Data1, 0xffffu) << codec.id << " looks like a format of Direct3D";
        for (const lc::Subtype& subtype : subtypes)
        {
            EXPECT_TRUE(guids[codec.kind].insert(subtype.guid).second)
                << codec.id << " shares a subtype with another format";
            const lc::Subtype* found = lc::FindSubtype(codec.kind, subtype.guid);
            ASSERT_NE(found, nullptr);
            EXPECT_EQ(found->codec, &codec);
        }
    }
}

TEST(CodecTable, KnowsTheNamesOfWindows)
{
    const std::pair<GUID, const char*> video[] = {
        {MFVideoFormat_HEVC, "hevc"},  {MFVideoFormat_HEVC_ES, "hevc"}, {MFVideoFormat_AV1, "av1"},
        {MFVideoFormat_VP90, "vp9"},   {MFVideoFormat_VP80, "vp8"},     {MFVideoFormat_MPEG2, "mpeg2"},
        {MFVideoFormat_MPG1, "mpeg1"}, {MFVideoFormat_H264, "h264"},    {MFVideoFormat_MP4V, "mpeg4"},
        {MFVideoFormat_MJPG, "mjpeg"}, {MFVideoFormat_DVSD, "dv"},
    };
    for (const auto& [guid, id] : video)
    {
        const lc::Subtype* subtype = lc::FindSubtype(lc::MediaKind::Video, guid);
        ASSERT_NE(subtype, nullptr) << id;
        EXPECT_STREQ(subtype->codec->id, id);
    }
    const std::pair<GUID, const char*> audio[] = {
        {MFAudioFormat_Dolby_AC3, "ac3"}, {MFAudioFormat_Dolby_DDPlus, "eac3"}, {MFAudioFormat_DTS, "dts"},
        {MFAudioFormat_Vorbis, "vorbis"}, {MFAudioFormat_Opus, "opus"},         {MFAudioFormat_FLAC, "flac"},
        {MFAudioFormat_ALAC, "alac"},     {MFAudioFormat_AAC, "aac"},           {MFAudioFormat_MP3, "mp3"},
    };
    for (const auto& [guid, id] : audio)
    {
        const lc::Subtype* subtype = lc::FindSubtype(lc::MediaKind::Audio, guid);
        ASSERT_NE(subtype, nullptr) << id;
        EXPECT_STREQ(subtype->codec->id, id);
    }
    // The same number means something else for the other kind.
    EXPECT_EQ(lc::FindSubtype(lc::MediaKind::Audio, MFVideoFormat_HEVC), nullptr);
    EXPECT_EQ(lc::FindSubtype(lc::MediaKind::Video, MFVideoFormat_NV12), nullptr);
}

// The four characters in the files of all kinds of programs and cameras. FFmpeg has collected them for decades.
TEST(CodecTable, AgreesWithFFmpegAboutNames)
{
    const AVCodecTag* const names[] = {avformat_get_riff_video_tags(), nullptr};
    int known = 0;
    for (const lc::Codec& codec : lc::Codecs())
    {
        for (const lc::Subtype& subtype : lc::SubtypesOf(codec))
        {
            GUID base = subtype.guid;
            base.Data1 = 0;
            const uint32_t name = subtype.guid.Data1;
            const bool isAvid = name == MAKEFOURCC('A', 'V', 'R', 'n'); // JPEG, or not compressed at all
            if (codec.kind != lc::MediaKind::Video || base != MFVideoFormat_Base || isAvid)
            {
                continue;
            }
            const AVCodecID theirs = av_codec_get_id(names, name);
            if (theirs != AV_CODEC_ID_NONE)
            {
                EXPECT_EQ(theirs, codec.avCodecId) << codec.id << ": " << avcodec_get_name(theirs);
                ++known;
            }
        }
    }
    EXPECT_GT(known, 200);
}

// Windows decodes MP3, but not all of AAC and H.263. It knows one name for DV, and QuickTime files use another.
TEST(Support, AsksForWhatNobodyElseDecodes)
{
    const auto subtypes = lc::SubtypesToAdd();
    const auto contains = [&](lc::MediaKind kind, const GUID& guid) {
        return std::ranges::any_of(
            subtypes, [&](const lc::Subtype& subtype) { return subtype.codec->kind == kind && subtype.guid == guid; });
    };
    GUID quickTimeDv = MFMPEG4Format_Base;
    quickTimeDv.Data1 = MAKEFOURCC('p', 'c', 'v', 'd');
    EXPECT_TRUE(contains(lc::MediaKind::Video, quickTimeDv));
    EXPECT_TRUE(contains(lc::MediaKind::Audio, MFAudioFormat_AAC));
    EXPECT_TRUE(contains(lc::MediaKind::Video, MFVideoFormat_H263));
    EXPECT_FALSE(contains(lc::MediaKind::Audio, MFAudioFormat_MP3));
    EXPECT_FALSE(contains(lc::MediaKind::Video, MFVideoFormat_H264));
    for (const lc::Codec& codec : lc::Codecs())
    {
        EXPECT_TRUE(contains(codec.kind, lc::SubtypesOf(codec).back().guid)) << codec.id << " from our own source";
    }
}

// It shares the tables of formats with the library. If one of these leads to a decoder, the linker puts all of them
// into the tool, which nobody notices, except for those who download it and for virus scanners.
TEST(ControlTool, HasNoDecoders)
{
    EXPECT_LT(std::filesystem::file_size(LC_TEST_TOOL), std::filesystem::file_size(LC_TEST_LIBRARY) / 10);
}

TEST(Containers, AreWellFormed)
{
    std::set<std::wstring_view> extensions;
    for (const lc::Container& container : lc::Containers())
    {
        const std::wstring_view extension = container.extension;
        EXPECT_TRUE(extension.starts_with(L'.') && extension.size() > 1);
        EXPECT_TRUE(extensions.insert(extension).second);
        EXPECT_NE(std::wstring_view(container.mimeType).find(L'/'), std::wstring_view::npos);
    }
}

// --- The registry ---------------------------------------------------------------------------------------------------

// Everything written to HKEY_CURRENT_USER goes to a key that is deleted afterwards.
class RegistrationTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        path = L"Software\\LibreCodecs-Test-" + std::to_wstring(GetCurrentProcessId());
        ASSERT_EQ(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS,
                                  nullptr, &root, nullptr),
                  ERROR_SUCCESS);
        ASSERT_EQ(RegOverridePredefKey(HKEY_CURRENT_USER, root.get()), ERROR_SUCCESS);
    }

    void TearDown() override
    {
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        root.reset();
        RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    }

    // Every value below a key, by its path.
    static std::map<std::wstring, std::wstring> Dump(HKEY key, const std::wstring& prefix = L"")
    {
        std::map<std::wstring, std::wstring> result;
        for (const auto& value : wil::make_range(wil::reg::value_iterator(key), wil::reg::value_iterator()))
        {
            result[prefix + L"\\" + value.name] =
                value.type == REG_SZ ? wil::reg::get_value_string(key, value.name.c_str()) : L"(other)";
        }
        for (const auto& child : wil::make_range(wil::reg::key_iterator(key), wil::reg::key_iterator()))
        {
            wil::unique_hkey opened;
            THROW_IF_WIN32_ERROR(RegOpenKeyExW(key, child.name.c_str(), 0, KEY_READ, &opened));
            result[prefix + L"\\" + child.name + L"\\"] = L"(key)";
            result.merge(Dump(opened.get(), prefix + L"\\" + child.name));
        }
        return result;
    }

    static std::wstring RightsOf(const wchar_t* path)
    {
        wil::unique_hkey key;
        THROW_IF_WIN32_ERROR(RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, READ_CONTROL, &key));
        wil::unique_hlocal_security_descriptor descriptor;
        THROW_IF_WIN32_ERROR(GetSecurityInfo(key.get(), SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                             nullptr, nullptr, &descriptor));
        wil::unique_hlocal_string text;
        THROW_IF_WIN32_BOOL_FALSE(ConvertSecurityDescriptorToStringSecurityDescriptorW(
            descriptor.get(), SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr));
        return text.get();
    }

    static lc::Registration Everything()
    {
        // Without the 32-bit library: this key is not divided into two halves like the real one.
        lc::Registration registration{.library = L"C:\\Test\\librecodecs.dll"};
        for (const lc::Codec& codec : lc::Codecs())
        {
            std::ranges::copy(lc::SubtypesOf(codec), std::back_inserter(registration.subtypes));
        }
        return registration;
    }

    std::wstring path;
    wil::unique_hkey root;
};

TEST_F(RegistrationTest, LeavesNothingBehind)
{
    EXPECT_FALSE(lc::RegisteredLibrary(lc::Scope::CurrentUser));
    lc::Register(lc::Scope::CurrentUser, Everything());
    EXPECT_EQ(lc::RegisteredLibrary(lc::Scope::CurrentUser), std::filesystem::path(L"C:\\Test\\librecodecs.dll"));
    EXPECT_GT(Dump(root.get()).size(), 300u);

    // A second time replaces the first.
    lc::Register(lc::Scope::CurrentUser, Everything());
    lc::Unregister(lc::Scope::CurrentUser);
    EXPECT_FALSE(lc::RegisteredLibrary(lc::Scope::CurrentUser));
    for (const auto& [name, value] : Dump(root.get()))
    {
        if (name.starts_with(L"\\Software\\Microsoft\\Windows\\"))
        {
            continue; // Explorer counts how often file types change
        }
        EXPECT_EQ(value, L"(key)") << std::filesystem::path(name).string();
        EXPECT_EQ(name.find(L"LibreCodecs"), std::wstring::npos);
        EXPECT_EQ(name.find(L'.'), std::wstring::npos) << std::filesystem::path(name).string();
    }
}

TEST_F(RegistrationTest, RespectsOtherPrograms)
{
    // Another codec pack is there already.
    const std::pair<const wchar_t*, const wchar_t*> others[] = {
        {L"Software\\Classes\\.heic\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}",
         L"{11111111-1111-1111-1111-111111111111}"},
        {L"Software\\Classes\\.flv", L"OtherPlayer.flv"},
        {L"Software\\Classes\\.qoi", L"OtherViewer.qoi"},
        {L"Software\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers\\.flv", L"other"},
        {L"Software\\Classes\\MediaFoundation\\Transforms\\22222222-2222-2222-2222-222222222222", L"Other decoder"},
    };
    for (const auto& [key, value] : others)
    {
        wil::reg::set_value_string(HKEY_CURRENT_USER, key, nullptr, value);
    }
    // Windows knows what these are called, but not that they are pictures.
    const wchar_t drawing[] = L"Software\\Classes\\.ai";
    wil::reg::set_value_string(HKEY_CURRENT_USER, drawing, L"Content Type", L"application/postscript");
    const auto before = Dump(root.get());
    lc::Register(lc::Scope::CurrentUser, Everything());
    EXPECT_EQ(wil::reg::try_get_value_string(HKEY_CURRENT_USER, drawing, L"PerceivedType"), L"image");
    lc::Unregister(lc::Scope::CurrentUser);
    EXPECT_FALSE(wil::reg::try_get_value_string(HKEY_CURRENT_USER, drawing, L"PerceivedType"));
    const auto after = Dump(root.get());
    for (const auto& [name, value] : before)
    {
        ASSERT_TRUE(after.contains(name)) << std::filesystem::path(name).string();
        EXPECT_EQ(after.at(name), value) << std::filesystem::path(name).string();
    }
}

// Windows does it itself for .mpg files, but not for .ivf, although it knows that they are films. For music it shows
// the cover, but only in its own formats.
TEST_F(RegistrationTest, MakesThumbnailsWhenNobodyElseDoes)
{
    constexpr wchar_t kInterface[] = L"\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
    wchar_t ours[39] = {};
    ASSERT_NE(StringFromGUID2(lc::CLSID_ThumbnailProvider, ours, ARRAYSIZE(ours)), 0);
    lc::Register(lc::Scope::CurrentUser, Everything());
    for (const lc::Container& container : lc::Containers())
    {
        const auto providerIn = [&](HKEY computerOrUser, const std::wstring& classes) {
            const std::wstring key = classes + container.extension + kInterface;
            return wil::reg::try_get_value_string(computerOrUser, key.c_str(), nullptr).value_or(L"");
        };
        std::wstring other = providerIn(HKEY_LOCAL_MACHINE, L"Software\\Classes\\");
        if (other.empty())
        {
            other = providerIn(HKEY_LOCAL_MACHINE, L"Software\\Classes\\SystemFileAssociations\\");
        }
        const bool hasOther = !other.empty() && other != ours; // LibreCodecs may be installed on this computer
        // Not every .amf file is music. The others are for 3D printers, and these are shown.
        const bool isPreview = std::ranges::any_of(
            lc::PreviewExtensions(), [&](std::wstring_view extension) { return extension == container.extension; });
        const bool isLeftOut = hasOther || (container.isShared && !isPreview);
        EXPECT_EQ(providerIn(HKEY_CURRENT_USER, L"Software\\Classes\\"), isLeftOut ? L"" : ours)
            << std::filesystem::path(container.extension).string();
    }
    lc::Unregister(lc::Scope::CurrentUser);
}

// Hardly any program opens the rarer pictures, but the photo viewer that is still in Windows does.
TEST_F(RegistrationTest, FindsAProgramForRarePictures)
{
    const auto readClass = [](HKEY everybodyOrUser, const std::wstring& type, const wchar_t* name = nullptr) {
        const std::wstring key = everybodyOrUser == HKEY_CLASSES_ROOT ? type : L"Software\\Classes\\" + type;
        return wil::reg::try_get_value_string(everybodyOrUser, key.c_str(), name).value_or(L"");
    };
    wil::unique_cotaskmem_string viewer;
    ASSERT_HRESULT_SUCCEEDED(
        wil::ExpandEnvironmentStringsW(L"%ProgramFiles%\\Windows Photo Viewer\\PhotoViewer.dll", viewer));
    const bool hasViewer = GetFileAttributesW(viewer.get()) != INVALID_FILE_ATTRIBUTES;

    lc::Register(lc::Scope::CurrentUser, Everything());
    for (const lc::ImagingClass& type : lc::ImagingClasses())
    {
        for (const lc::PictureFormat& format : type.formats)
        {
            for (const std::wstring extension : format.extensions)
            {
                const std::string name = std::filesystem::path(extension).string();
                const bool isKnown = !readClass(HKEY_CLASSES_ROOT, extension, L"PerceivedType").empty();
                EXPECT_EQ(readClass(HKEY_CURRENT_USER, extension, L"PerceivedType"), isKnown ? L"" : L"image") << name;
                EXPECT_EQ(readClass(HKEY_CURRENT_USER, extension), L"") << name << " is only offered later";
            }
        }
    }
    const auto command = wil::reg::try_get_value_expanded_string(
        HKEY_CURRENT_USER, L"Software\\Classes\\LibreCodecs.Picture\\shell\\open\\command", nullptr);
    EXPECT_EQ(command && command->find(viewer.get()) != command->npos, hasViewer);
    // Explorer does not look for this where a user can change it.
    EXPECT_FALSE(wil::reg::try_get_value_string(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers\\.qoi",
        nullptr));
    lc::Unregister(lc::Scope::CurrentUser);
}

// Windows opens these itself, so everything that is missing is of Windows, too.
TEST_F(RegistrationTest, TellsWindowsOtherNamesOfItsPictures)
{
    const auto read = [](const std::wstring& type, const wchar_t* name = nullptr) {
        return wil::reg::try_get_value_string(HKEY_CURRENT_USER, (L"Software\\Classes\\" + type).c_str(), name)
            .value_or(L"");
    };
    lc::Register(lc::Scope::CurrentUser, Everything());
    for (const std::wstring extension : {L".mpo", L".insp", L".jpg_large"})
    {
        const std::string name = std::filesystem::path(extension).string();
        EXPECT_EQ(read(extension, L"PerceivedType"), L"image") << name;
        EXPECT_EQ(read(extension + L"\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}"),
                  L"{C7657C4A-9F68-40FA-A4DF-96BC08EB3551}")
            << name;
    }
    lc::Unregister(lc::Scope::CurrentUser);
}

// What is written for all users goes to the same place here. In reality only an administrator can do that.
// Programs draw what is in their files, but only where they are installed.
TEST_F(RegistrationTest, ShowsWhatIsInTheFilesOfOtherPrograms)
{
    wchar_t ours[39] = {};
    ASSERT_NE(StringFromGUID2(lc::CLSID_ThumbnailProvider, ours, ARRAYSIZE(ours)), 0);
    lc::Register(lc::Scope::CurrentUser, Everything());
    int count = 0;
    for (const wchar_t* extension : lc::PreviewExtensions())
    {
        const std::wstring type = std::wstring(L"Software\\Classes\\") + extension;
        const std::wstring thumbnails = type + L"\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
        const auto provider = wil::reg::try_get_value_string(HKEY_CURRENT_USER, thumbnails.c_str(), nullptr);
        count += provider == ours ? 1 : 0;
        // It stays a drawing or a document, which no viewer for photos should open.
        EXPECT_FALSE(wil::reg::try_get_value_string(HKEY_CURRENT_USER, type.c_str(), nullptr));
        EXPECT_FALSE(wil::reg::try_get_value_string(HKEY_CURRENT_USER, type.c_str(), L"PerceivedType"));
    }
    EXPECT_GT(count, 30) << "or there are many programs on this computer";
}

// Before IThumbnailProvider there was IExtractImage. SageThumbs, for example, still uses that one for drawings.
TEST_F(RegistrationTest, KeepsOlderThumbnailProvidersForPictures)
{
    const std::wstring type = L"Software\\Classes\\";
    const std::wstring older = L"\\ShellEx\\{BB2E617C-0920-11D1-9A0B-00C04FC2D6C1}";
    const std::wstring newer = L"\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
    constexpr wchar_t kOther[] = L"{11111111-1111-1111-1111-111111111111}";
    constexpr wchar_t kPhoto[] = L"{3F30C968-480A-4C6C-862D-EFC0897BB84B}";
    wil::reg::set_value_string(HKEY_CURRENT_USER, (type + L".ai" + older).c_str(), nullptr, kOther);
    wil::reg::set_value_string(HKEY_CURRENT_USER, (type + L".psd").c_str(), nullptr, L"Painting");
    wil::reg::set_value_string(HKEY_CURRENT_USER, (type + L"Painting" + older).c_str(), nullptr, kOther);
    wil::reg::set_value_string(HKEY_CURRENT_USER, (type + L".heic" + older).c_str(), nullptr, kPhoto);
    wil::unique_hkey classes;
    ASSERT_EQ(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_ALL_ACCESS, &classes), ERROR_SUCCESS);
    ASSERT_EQ(RegOverridePredefKey(HKEY_CLASSES_ROOT, classes.get()), ERROR_SUCCESS);
    const auto restore = wil::scope_exit([] { RegOverridePredefKey(HKEY_CLASSES_ROOT, nullptr); });
    const auto read = [&](const std::wstring& place) {
        return wil::reg::try_get_value_string(HKEY_CURRENT_USER, (type + place).c_str(), nullptr).value_or(L"");
    };
    lc::Register(lc::Scope::CurrentUser, Everything());
    EXPECT_TRUE(read(L".ai" + newer).empty());
    EXPECT_TRUE(read(L".psd" + newer).empty());
    EXPECT_FALSE(read(L".heic" + newer).empty()) << "the older photo provider of Windows is not a program of its own";
    lc::Unregister(lc::Scope::CurrentUser);
    EXPECT_EQ(read(L".ai" + older), kOther);
    EXPECT_EQ(read(L"Painting" + older), kOther);
    EXPECT_EQ(read(L".heic" + older), kPhoto);
}

// Windows offers Paint.NET for .dds, whose own class (ddsfile) names no program. The offer has its own provider.
TEST_F(RegistrationTest, KeepsThumbnailsOfAnOfferedProgram)
{
    const std::wstring classes = L"Software\\Classes\\";
    const std::wstring newer = L"\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
    const std::wstring older = L"\\ShellEx\\{BB2E617C-0920-11D1-9A0B-00C04FC2D6C1}";
    constexpr wchar_t kOther[] = L"{11111111-1111-1111-1111-111111111111}";
    const auto write = [&](const std::wstring& place, const wchar_t* name, const wchar_t* value) {
        wil::reg::set_value_string(HKEY_CURRENT_USER, (classes + place).c_str(), name, value);
    };
    const auto get = [&](const std::wstring& place) {
        return wil::reg::try_get_value_string(HKEY_CURRENT_USER, (classes + place).c_str(), nullptr).value_or(L"");
    };
    write(L".dds", nullptr, L"ddsfile");
    write(L"ddsfile", nullptr, L"DDS Image");
    write(L".psd", nullptr, L"DefaultEditor");
    write(L"DefaultEditor\\shell\\open\\command", nullptr, L"editor.exe");
    wil::unique_hkey testClasses;
    ASSERT_EQ(RegOpenKeyExW(HKEY_CURRENT_USER, classes.c_str(), 0, KEY_ALL_ACCESS, &testClasses), ERROR_SUCCESS);
    ASSERT_EQ(RegOverridePredefKey(HKEY_CLASSES_ROOT, testClasses.get()), ERROR_SUCCESS);
    const auto restore = wil::scope_exit([] { RegOverridePredefKey(HKEY_CLASSES_ROOT, nullptr); });

    lc::Register(lc::Scope::CurrentUser, Everything());
    EXPECT_FALSE(get(L".dds" + newer).empty());
    lc::Unregister(lc::Scope::CurrentUser);
    write(L".dds\\OpenWithProgids", L"Paint.NET.1", L"");
    write(L".psd\\OpenWithProgids", L"Paint.NET.1", L"");
    write(L"Paint.NET.1\\shell\\open\\command", nullptr, L"paintdotnet.exe");
    write(L"Paint.NET.1" + newer, nullptr, kOther);
    write(L".qoi\\OpenWithProgids", L"OtherEditor", L"");
    write(L"OtherEditor\\shell\\open\\command", nullptr, L"other.exe");
    write(L"OtherEditor" + older, nullptr, kOther);
    lc::Register(lc::Scope::CurrentUser, Everything());
    EXPECT_TRUE(get(L".dds" + newer).empty());
    EXPECT_TRUE(get(L".qoi" + newer).empty());
    EXPECT_FALSE(get(L".psd" + newer).empty()) << "an alternative is not the current program";
    lc::Unregister(lc::Scope::CurrentUser);
    EXPECT_EQ(get(L".dds"), L"ddsfile");
    EXPECT_EQ(get(L"Paint.NET.1" + newer), kOther);
    EXPECT_EQ(get(L"OtherEditor" + older), kOther);
}

// Windows does so itself with models for 3D printers, but only if they have a picture. It gets them back in the end.
TEST_F(RegistrationTest, ShowsMoreModelsThanWindows)
{
    constexpr wchar_t kPlace[] = L"Software\\Classes\\.3mf\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
    constexpr wchar_t kWindows[] = L"{E64164EB-1AE0-4C50-BAEF-A413C2B3A4BC}";
    const auto here = wil::reg::try_get_value_string(HKEY_CLASSES_ROOT,
                                                     L".3mf\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}", nullptr);
    if (here.value_or(kWindows) != kWindows)
    {
        GTEST_SKIP() << "A program for models is installed, or LibreCodecs";
    }
    wchar_t ours[39] = {};
    ASSERT_NE(StringFromGUID2(lc::CLSID_ThumbnailProvider, ours, ARRAYSIZE(ours)), 0);
    wil::reg::set_value_string(HKEY_CURRENT_USER, kPlace, nullptr, kWindows);
    lc::Register(lc::Scope::CurrentUser, Everything());
    EXPECT_EQ(wil::reg::try_get_value_string(HKEY_CURRENT_USER, kPlace, nullptr), ours);
    lc::Unregister(lc::Scope::CurrentUser);
    EXPECT_EQ(wil::reg::try_get_value_string(HKEY_CURRENT_USER, kPlace, nullptr), kWindows);
}

// Neither does Office, which only stores a picture if somebody asks for that. Its own entry comes back as well.
TEST_F(RegistrationTest, ShowsMoreDocumentsThanOffice)
{
    wchar_t ours[39] = {};
    ASSERT_NE(StringFromGUID2(lc::CLSID_ThumbnailProvider, ours, ARRAYSIZE(ours)), 0);
    constexpr wchar_t kNobody[] = L"{11111111-1111-1111-1111-111111111111}";
    // The last one is of somebody else, who may know better.
    const std::vector<std::tuple<std::wstring, std::wstring, bool>> providers = {
        {L".docx", L"{355822FC-86F1-4BE8-B5F0-A33736789641}", true},
        {L".xlsm", L"{72B66649-3DBF-429F-BD6F-7774A9784B78}", true},
        {L".pptx", L"{35C5242B-7455-4F9C-962B-369EA43ED6F3}", true},
        {L".vsdx", L"{AFE9E2F0-5BBA-4169-A33B-EE3727AC3482}", true},
        {L".rtf", kNobody, false},
    };
    const auto place = [](const std::wstring& extension) {
        return L"Software\\Classes\\" + extension + L"\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}";
    };
    const auto read = [&](const std::wstring& extension) {
        return wil::reg::try_get_value_string(HKEY_CURRENT_USER, place(extension).c_str(), nullptr).value_or(L"");
    };
    for (const auto& [extension, provider, isReplaced] : providers)
    {
        wil::reg::set_value_string(HKEY_CURRENT_USER, place(extension).c_str(), nullptr, provider.c_str());
    }
    // What is there is seen together with what is on this computer, unless somebody else is asked for it.
    wil::unique_hkey classes;
    ASSERT_EQ(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_ALL_ACCESS, &classes), ERROR_SUCCESS);
    ASSERT_EQ(RegOverridePredefKey(HKEY_CLASSES_ROOT, classes.get()), ERROR_SUCCESS);
    const auto restore = wil::scope_exit([] { RegOverridePredefKey(HKEY_CLASSES_ROOT, nullptr); });
    lc::Register(lc::Scope::CurrentUser, Everything());
    for (const auto& [extension, provider, isReplaced] : providers)
    {
        const std::string name = std::filesystem::path(extension).string();
        EXPECT_EQ(read(extension), isReplaced ? ours : provider) << name;
    }
    lc::Unregister(lc::Scope::CurrentUser);
    for (const auto& [extension, provider, isReplaced] : providers)
    {
        EXPECT_EQ(read(extension), provider);
    }
}

class SharedRegistrationTest : public RegistrationTest
{
protected:
    void SetUp() override
    {
        RegistrationTest::SetUp();
        ASSERT_EQ(RegOverridePredefKey(HKEY_LOCAL_MACHINE, root.get()), ERROR_SUCCESS);
    }

    void TearDown() override
    {
        RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
        RegistrationTest::TearDown();
    }

    static std::wstring Read(const std::wstring& key, const wchar_t* name = nullptr)
    {
        return wil::reg::try_get_value_string(HKEY_LOCAL_MACHINE, key.c_str(), name).value_or(L"-");
    }

    static std::wstring NameOf(const GUID& guid)
    {
        wchar_t text[39] = {};
        EXPECT_NE(StringFromGUID2(guid, text, ARRAYSIZE(text)), 0);
        return text;
    }

    static inline const std::wstring kHandlers =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers\\";
    static constexpr wchar_t kKinds[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\KindMap";
    static inline const std::wstring kLists = L"Software\\Classes\\SystemFileAssociations\\";
};

// Other programs also use a capital letter. Remember what was ours, not just what looks like it.
TEST_F(SharedRegistrationTest, LeavesTheFileKindsOfOtherProgramsAlone)
{
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, kKinds, L".qoi", L"Picture");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, kKinds, L".svg", L"Picture");
    lc::Register(lc::Scope::AllUsers, Everything());
    EXPECT_EQ(Read(kKinds, L".flv"), L"Video");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, kKinds, L".flv", L"Music");
    lc::Register(lc::Scope::AllUsers, Everything());
    lc::Unregister(lc::Scope::AllUsers);
    EXPECT_EQ(Read(kKinds, L".qoi"), L"Picture");
    EXPECT_EQ(Read(kKinds, L".svg"), L"Picture");
    EXPECT_EQ(Read(kKinds, L".flv"), L"Music");
    EXPECT_EQ(Read(kKinds, L".wv"), L"-");
}

// These values come from the two views of a desktop upgraded from the public 0.15.0. It recorded one name per
// extension and did not keep a list of its entries in KindMap. Setup can run before that user signs in.
TEST_F(SharedRegistrationTest, KeepsFileKindsAcrossAnUpgradeFrom015)
{
    const std::wstring handler = L"Software\\Classes\\CLSID\\" + NameOf(lc::CLSID_PropertyHandler);
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, handler.c_str(), nullptr, L"LibreCodecs");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, L"Software\\LibreCodecs", L"Version", L"0.15.0");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, L"Software\\LibreCodecs\\FileTypes", L".psd",
                               L"image/vnd.adobe.photoshop");
    for (const wchar_t* extension : {L".qoi", L".svg", L".psd"})
    {
        wil::reg::set_value_string(HKEY_LOCAL_MACHINE, kKinds, extension, L"Picture");
    }
    lc::Register(lc::Scope::AllUsers, Everything());
    lc::Unregister(lc::Scope::AllUsers);
    EXPECT_EQ(Read(kKinds, L".qoi"), L"Picture");
    EXPECT_EQ(Read(kKinds, L".svg"), L"Picture");
    EXPECT_EQ(Read(kKinds, L".psd"), L"-");
}

TEST_F(SharedRegistrationTest, RecoversIndependentNamesAcrossAnUpgradeFrom015)
{
    const wchar_t svg[] = L"Software\\Classes\\.svg";
    const wchar_t vst[] = L"Software\\Classes\\.vst";
    const wchar_t vsd[] = L"Software\\Classes\\.vsd";
    const wchar_t database[] = L"Software\\Classes\\MIME\\Database\\Content Type\\image/svg+xml";
    const wchar_t types[] = L"Software\\LibreCodecs\\FileTypes";
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, L"Software\\LibreCodecs", L"Version", L"0.15.0");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, database, L"Extension", L".svg");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, types, L".svg", L"image/svg+xml");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, svg, L"Content Type", L"image/svg+xml");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, svg, L"PerceivedType", L"image");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vsd, nullptr, L"Visio.Drawing.11");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vsd, L"Content Type", L"application/vnd.visio");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vst, nullptr, L"Visio.Template.11");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, types, L".vst", L"image/x-tga");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vst, L"Content Type", L"image/x-tga");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vst, L"PerceivedType", L"image");
    lc::Register(lc::Scope::AllUsers, Everything());
    EXPECT_EQ(Read(vst, L"Content Type"), L"application/vnd.visio");
    EXPECT_EQ(Read(vst, L"PerceivedType"), L"-");
    lc::Register(lc::Scope::AllUsers, Everything());
    lc::Unregister(lc::Scope::AllUsers);
    EXPECT_EQ(Read(svg, L"Content Type"), L"image/svg+xml");
    EXPECT_EQ(Read(svg, L"PerceivedType"), L"-");
    EXPECT_EQ(Read(vst, L"Content Type"), L"application/vnd.visio");
    EXPECT_EQ(Read(vst), L"Visio.Template.11");
}

TEST_F(SharedRegistrationTest, DoesNotGuessAReplacementForTarga)
{
    const wchar_t vst[] = L"Software\\Classes\\.vst";
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, L"Software\\LibreCodecs", L"Version", L"0.15.0");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, L"Software\\LibreCodecs\\FileTypes", L".vst", L"image/x-tga");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vst, nullptr, L"OtherEditor");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vst, L"Content Type", L"image/x-tga");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, vst, L"PerceivedType", L"document");
    lc::Unregister(lc::Scope::AllUsers);
    EXPECT_EQ(Read(vst), L"OtherEditor");
    EXPECT_EQ(Read(vst, L"Content Type"), L"-");
    EXPECT_EQ(Read(vst, L"PerceivedType"), L"document");
}

TEST_F(SharedRegistrationTest, GivesBackTheNameAndTheKindIndependently)
{
    const wchar_t qoi[] = L"Software\\Classes\\.qoi";
    const wchar_t tga[] = L"Software\\Classes\\.tga";
    wil::unique_hkey testClasses;
    ASSERT_EQ(RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Classes", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                              &testClasses, nullptr),
              ERROR_SUCCESS);
    ASSERT_EQ(RegOverridePredefKey(HKEY_CLASSES_ROOT, testClasses.get()), ERROR_SUCCESS);
    const auto restore = wil::scope_exit([] { RegOverridePredefKey(HKEY_CLASSES_ROOT, nullptr); });
    lc::Register(lc::Scope::AllUsers, Everything());
    ASSERT_EQ(Read(qoi, L"PerceivedType"), L"image");
    ASSERT_EQ(Read(tga, L"Content Type"), L"image/x-tga");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, qoi, L"PerceivedType", L"document");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, tga, L"Content Type", L"image/targa");
    lc::Unregister(lc::Scope::AllUsers);
    EXPECT_EQ(Read(qoi, L"PerceivedType"), L"document");
    EXPECT_EQ(Read(qoi, L"Content Type"), L"-");
    EXPECT_EQ(Read(tga, L"Content Type"), L"image/targa");
    EXPECT_EQ(Read(tga, L"PerceivedType"), L"-");
}

TEST_F(SharedRegistrationTest, ReadsPropertiesWhenNobodyElseDoes)
{
    constexpr wchar_t kOther[] = L"{11111111-1111-1111-1111-111111111111}";
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, (kHandlers + L".mkv").c_str(), nullptr, kOther);
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, (kHandlers + L".heic").c_str(), nullptr,
                               L"{A38B883C-1682-497E-97B0-0A3A9E801682}");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, kKinds, L".mpp", L"document");
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, kKinds, L".aiff", L"music");
    const auto before = Dump(root.get());

    lc::Register(lc::Scope::AllUsers, Everything());
    const std::wstring ours = NameOf(lc::CLSID_PropertyHandler);
    for (const wchar_t* extension : {L".flv", L".hevc", L".wv", L".dsf", L".aiff"})
    {
        EXPECT_EQ(Read(kHandlers + extension), ours) << std::filesystem::path(extension).string();
    }
    EXPECT_EQ(Read(kHandlers + L".mkv"), kOther);
    EXPECT_EQ(Read(kHandlers + L".mpp"), L"-") << "Windows reads the plans of Microsoft Project itself";
    EXPECT_NE(Read(kHandlers + L".qoi"), L"-");
    EXPECT_NE(Read(kHandlers + L".qoi"), ours) << "photos have a handler of Windows, which asks our decoders";
    EXPECT_EQ(Read(kHandlers + L".heic"), Read(kHandlers + L".qoi")) << "somebody else has written the same";

    const std::pair<const wchar_t*, const wchar_t*> kinds[] = {
        {L".flv", L"Video"}, {L".wv", L"Music"}, {L".aiff", L"music"}, {L".mpp", L"document"}, {L".qoi", L"Picture"}};
    for (const auto& [extension, kind] : kinds)
    {
        EXPECT_EQ(Read(kKinds, extension), kind) << std::filesystem::path(extension).string();
    }

    // Explorer reads the files in a process of its own, and lets others write to them in the meantime.
    const std::wstring reader = NameOf(lc::CLSID_PropertyReader);
    EXPECT_EQ(Read(L"Software\\Classes\\CLSID\\" + reader, L"AppID"), reader);
    EXPECT_EQ(Read(L"Software\\Classes\\AppID\\" + reader, L"DllSurrogate"), L"");
    EXPECT_EQ(wil::reg::try_get_value_dword(HKEY_LOCAL_MACHINE, (L"Software\\Classes\\CLSID\\" + ours).c_str(),
                                            L"EnableShareDenyNone"),
              1u);

    lc::Unregister(lc::Scope::AllUsers);
    const auto after = Dump(root.get());
    for (const auto& [name, value] : after)
    {
        const bool isEmptyKey = value == L"(key)" && name.find(L'.') == std::wstring::npos;
        const bool isCounter = name.ends_with(L"\\GlobalAssocChangedCounter"); // of Explorer
        EXPECT_TRUE(isEmptyKey || isCounter || before.contains(name)) << std::filesystem::path(name).string();
    }
    for (const auto& [name, value] : before)
    {
        ASSERT_TRUE(after.contains(name)) << std::filesystem::path(name).string();
        EXPECT_EQ(after.at(name), value) << std::filesystem::path(name).string();
    }
}

// What opens a picture is different for every user. Updates are installed by Windows itself, which does not see the
// apps that somebody has from the Store. In a trial, one took HEIC and raw photos away from Photos.
TEST_F(SharedRegistrationTest, OffersTheViewerForWhatNobodyOpens)
{
    constexpr wchar_t kViewer[] = L"LibreCodecs.Picture";
    const std::wstring classes = L"Software\\Classes\\";
    const auto write = [&](const std::wstring& type, const wchar_t* name, const wchar_t* value) {
        wil::reg::set_value_string(HKEY_CURRENT_USER, (classes + type).c_str(), name, value);
    };
    const auto kindOf = [&](const std::wstring& extension) { return Read(classes + extension); };
    const auto offerFor = [&](const std::wstring& extension) {
        return Read(classes + extension + L"\\OpenWithProgids", kViewer);
    };
    write(L"AppXphotos\\shell\\open\\command", nullptr, L"photos");
    write(L".heic\\OpenWithProgids", L"AppXphotos", L"");
    write(L".heic", nullptr, kViewer); // entered for everybody, as version 0.15.0 does
    write(L".heic\\OpenWithProgids", kViewer, L"");
    write(L".dds", nullptr, L"ddsfile"); // a name that says nothing about programs
    write(L"ddsfile\\DefaultIcon", nullptr, L"icon");
    write(L".psd", nullptr, L"Gone.psd"); // of a program that has been removed
    wil::reg::set_value_string(HKEY_CURRENT_USER,
                               L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.tga\\UserChoice",
                               L"ProgId", L"Other.tga");
    wil::unique_hkey key;
    ASSERT_EQ(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_ALL_ACCESS, &key), ERROR_SUCCESS);
    ASSERT_EQ(RegOverridePredefKey(HKEY_CLASSES_ROOT, key.get()), ERROR_SUCCESS);
    const auto restore = wil::scope_exit([] { RegOverridePredefKey(HKEY_CLASSES_ROOT, nullptr); });

    lc::Register(lc::Scope::AllUsers, Everything());
    for (const wchar_t* extension : {L".heic", L".qoi"})
    {
        EXPECT_EQ(kindOf(extension), L"-") << std::filesystem::path(extension).string();
        EXPECT_EQ(offerFor(extension), L"-") << std::filesystem::path(extension).string();
    }
    EXPECT_EQ(kindOf(L".dds"), L"ddsfile");

    write(std::wstring(kViewer) + L"\\shell\\open\\command", nullptr, L"viewer"); // which a server does not have
    for (int round = 0; round < 2; ++round)
    {
        lc::Approve(lc::Scope::AllUsers, {});
        EXPECT_EQ(offerFor(L".qoi"), L"LibreCodecs");
        EXPECT_EQ(kindOf(L".qoi"), L"-") << "a program that is installed later can still enter itself";
        EXPECT_EQ(offerFor(L".psd"), L"LibreCodecs");
        EXPECT_EQ(kindOf(L".psd"), L"Gone.psd");
        EXPECT_EQ(offerFor(L".dds"), L"LibreCodecs");
        EXPECT_EQ(kindOf(L".dds"), kViewer) << "otherwise Windows does not look at the offers";
        EXPECT_EQ(offerFor(L".heic"), L"-") << "an app opens it";
        EXPECT_EQ(kindOf(L".heic"), L"-");
        EXPECT_EQ(offerFor(L".tga"), L"-") << "the user has chosen something else";
    }
    lc::WithdrawApproval();
    EXPECT_EQ(kindOf(L".dds"), L"ddsfile");
    EXPECT_EQ(kindOf(L".psd"), L"Gone.psd");
    for (const wchar_t* extension : {L".qoi", L".psd", L".dds"})
    {
        EXPECT_EQ(offerFor(extension), L"-") << std::filesystem::path(extension).string();
    }
    lc::Unregister(lc::Scope::AllUsers);
    const auto after = Dump(root.get());
    EXPECT_FALSE(after.contains(L"\\Software\\Classes\\.qoi\\"));
    EXPECT_FALSE(after.contains(L"\\Software\\LibreCodecs\\"));
}

// An older version that replaces a newer one deletes the lists of what has to be removed.
TEST_F(SharedRegistrationTest, RemovesWhatIsOnNoList)
{
    const std::wstring places[] = {
        kHandlers + L".flv",
        L"Software\\Classes\\.gxf\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}",
        L"Software\\Classes\\.wv\\ShellEx\\{E357FCCD-A995-4576-B01F-234630154E96}",
        L"Software\\Classes\\.qoi",
    };
    for (const bool registersAgain : {false, true})
    {
        lc::Register(lc::Scope::AllUsers, Everything());
        for (const std::wstring& place : places)
        {
            const bool isViewer = place.ends_with(L"Classes\\.qoi"); // which a server does not have
            EXPECT_TRUE(isViewer || Read(place) != L"-") << std::filesystem::path(place).string();
        }
        ASSERT_EQ(RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"Software\\LibreCodecs"), ERROR_SUCCESS);
        if (registersAgain)
        {
            lc::Register(lc::Scope::AllUsers, Everything());
            EXPECT_EQ(Read(kHandlers + L".flv"), NameOf(lc::CLSID_PropertyHandler));
        }
        lc::Unregister(lc::Scope::AllUsers);
        for (const std::wstring& place : places)
        {
            EXPECT_EQ(Read(place), L"-") << std::filesystem::path(place).string();
        }
        EXPECT_EQ(Read(L"Software\\Classes\\.qoi\\OpenWithProgids", L"LibreCodecs.Picture"), L"-");
        EXPECT_EQ(Read(kKinds, L".flv"), L"-");
    }
}

// Store apps read both lists whenever they open a file, and twice as many names take four times as long. With a name
// for each of our formats, every song began five seconds late.
TEST_F(SharedRegistrationTest, KeepsTheListsForStoreAppsShort)
{
    constexpr wchar_t kDecoders[] = L"Software\\Classes\\MediaFoundation\\Transforms\\Preferred";
    constexpr wchar_t kSources[] = L"Software\\Classes\\MediaFoundation\\MediaSources\\Preferred";
    // Somebody else has registered a decoder for AV1, and a source for Flash films.
    const std::wstring transforms = L"Software\\Classes\\MediaFoundation\\Transforms\\";
    const std::wstring other = L"22222222-2222-2222-2222-222222222222";
    const std::wstring category = NameOf(MFT_CATEGORY_VIDEO_DECODER).substr(1, 36);
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, (transforms + L"Categories\\" + category + L"\\" + other).c_str(),
                               nullptr, L"");
    wil::unique_hkey key;
    ASSERT_EQ(RegCreateKeyExW(HKEY_LOCAL_MACHINE, (transforms + other).c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                              nullptr),
              ERROR_SUCCESS);
    const MFT_REGISTER_TYPE_INFO type{MFMediaType_Video, MFVideoFormat_AV1};
    ASSERT_EQ(
        RegSetValueExW(key.get(), L"InputTypes", 0, REG_BINARY, reinterpret_cast<const BYTE*>(&type), sizeof(type)),
        ERROR_SUCCESS);
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE,
                               L"Software\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers\\.flv",
                               L"{22222222-2222-2222-2222-222222222222}", L"other");
    // Here it matters what belongs to the user and what to the computer.
    wil::unique_hkey user;
    ASSERT_EQ(RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"User", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &user, nullptr),
              ERROR_SUCCESS);
    ASSERT_EQ(RegOverridePredefKey(HKEY_CURRENT_USER, user.get()), ERROR_SUCCESS);
    const auto before = Dump(root.get());

    lc::Register(lc::Scope::AllUsers, Everything());
    lc::Approve(lc::Scope::AllUsers, Everything().subtypes);
    const auto componentFor = [](const wchar_t* list, const std::wstring& name) {
        return wil::reg::try_get_value_string(HKEY_CURRENT_USER, list, name.c_str()).value_or(L"-");
    };
    EXPECT_EQ(componentFor(kDecoders, NameOf(MFVideoFormat_AV1)), NameOf(lc::CLSID_VideoDecoder));
    EXPECT_EQ(componentFor(kDecoders, NameOf(MFVideoFormat_HEVC)), L"-") << "nobody else is there";
    EXPECT_EQ(componentFor(kSources, L".flv"), NameOf(lc::CLSID_ByteStreamHandler));
    EXPECT_EQ(componentFor(kSources, L".rmvb"), L"-");
    for (const auto& [list, most] : {std::pair{kDecoders, 5u}, std::pair{kSources, 60u}})
    {
        wil::unique_hkey names;
        DWORD count = 0;
        ASSERT_EQ(RegOpenKeyExW(HKEY_CURRENT_USER, list, 0, KEY_READ, &names), ERROR_SUCCESS);
        ASSERT_EQ(RegQueryInfoKeyW(names.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &count, nullptr,
                                   nullptr, nullptr, nullptr),
                  ERROR_SUCCESS);
        EXPECT_LE(count, most) << std::filesystem::path(list).string();
    }

    lc::WithdrawApproval();
    lc::Unregister(lc::Scope::AllUsers);
    for (const auto& [name, value] : Dump(root.get()))
    {
        const bool isEmptyKey = value == L"(key)" && name.find(L'.') == std::wstring::npos;
        const bool isCounter = name.ends_with(L"\\GlobalAssocChangedCounter"); // of Explorer
        EXPECT_TRUE(isEmptyKey || isCounter || before.contains(name)) << std::filesystem::path(name).string();
    }
}

TEST_F(SharedRegistrationTest, ShowsTheSamePropertiesAsWindows)
{
    const auto listOf = [](const wchar_t* extension) {
        const std::wstring key = std::wstring(L"SystemFileAssociations\\") + extension;
        return wil::reg::try_get_value_string(HKEY_CLASSES_ROOT, key.c_str(), L"FullDetails").value_or(L"");
    };
    if (listOf(L".mkv").empty() || listOf(L".flac").empty() || !listOf(L".wv").empty())
    {
        GTEST_SKIP() << "Windows has no lists, or LibreCodecs is installed";
    }
    lc::Register(lc::Scope::AllUsers, Everything());
    EXPECT_EQ(Read(kLists + L".flv", L"FullDetails"), listOf(L".mkv"));
    EXPECT_NE(Read(kLists + L".wv", L"PreviewDetails"), L"-");
    const std::wstring music = Read(kLists + L".wv", L"FullDetails");
    EXPECT_NE(music.find(L"System.Music.AlbumTitle"), std::wstring::npos);
    EXPECT_NE(music.find(L"System.Audio.SampleSize"), std::wstring::npos);

    // Another program that comes later wants to show something else.
    wil::reg::set_value_string(HKEY_LOCAL_MACHINE, (kLists + L".flv").c_str(), L"FullDetails", L"prop:System.Size");
    lc::Unregister(lc::Scope::AllUsers);
    EXPECT_EQ(Read(kLists + L".flv", L"FullDetails"), L"prop:System.Size");
    EXPECT_EQ(Read(kLists + L".flv", L"PreviewDetails"), L"-");
    EXPECT_EQ(Read(kLists + L".wv", L"FullDetails"), L"-");
}

TEST_F(RegistrationTest, SetsUpStoreAppsForTheUser)
{
    constexpr wchar_t kDecoders[] = L"Software\\Classes\\MediaFoundation\\Transforms\\Preferred";
    constexpr wchar_t kSources[] = L"Software\\Classes\\MediaFoundation\\MediaSources\\Preferred";
    constexpr wchar_t kOther[] = L"{11111111-1111-1111-1111-111111111111}";
    const auto nameOf = [](const GUID& guid) {
        wchar_t text[39] = {};
        EXPECT_NE(StringFromGUID2(guid, text, ARRAYSIZE(text)), 0);
        return std::wstring(text);
    };
    const auto preferred = [](const wchar_t* list, const std::wstring& name) {
        return wil::reg::try_get_value_string(HKEY_CURRENT_USER, list, name.c_str()).value_or(L"");
    };
    const auto decoderFor = [&](const GUID& subtype) { return preferred(kDecoders, nameOf(subtype)); };
    std::vector<lc::Subtype> subtypes;
    for (const char* codec : {"hevc", "av1", "mpeg4", "dts", "aac", "opus"})
    {
        std::ranges::copy(lc::SubtypesOf(*lc::FindCodec(codec)), std::back_inserter(subtypes));
    }
    lc::Approve(lc::Scope::AllUsers, subtypes);
    // One name is enough for everything that they are registered for,
    EXPECT_EQ(decoderFor(lc::CLSID_VideoDecoder), nameOf(lc::CLSID_VideoDecoder));
    EXPECT_EQ(decoderFor(lc::CLSID_AudioDecoder), nameOf(lc::CLSID_AudioDecoder));
    EXPECT_EQ(preferred(kSources, L"LibreCodecs"), nameOf(lc::CLSID_ByteStreamHandler));
    // unless Windows would ask somebody else before.
    EXPECT_EQ(decoderFor(MFVideoFormat_MP4V), nameOf(lc::CLSID_VideoDecoder)) << "Windows spoils many of these";
    EXPECT_EQ(decoderFor(MFAudioFormat_AAC), L"") << "Windows can do this itself";
    EXPECT_EQ(decoderFor(MFAudioFormat_Opus), nameOf(lc::CLSID_AudioDecoder)) << "Windows only knows stereo";
    EXPECT_EQ(preferred(kSources, L".mp3"), L"") << "Windows opens this itself";
    // These too, but it cannot play all of them. For that we have to be named in a second place, where sandboxed
    // processes do not reach what is not meant for them.
    constexpr wchar_t kMatroska[] =
        L"Software\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers\\video/x-matroska";
    EXPECT_EQ(preferred(kSources, L"video/x-matroska"), nameOf(lc::CLSID_RescueHandler));
    EXPECT_NE(preferred(kMatroska, nameOf(lc::CLSID_RescueHandler)), L"");
    EXPECT_NE(RightsOf(kMatroska).find(L";;;AC)"), std::wstring::npos) << "all application packages";
    // The decoder of Windows is still approved, in case LibreCodecs is removed by another user.
    EXPECT_EQ(decoderFor(lc::SubtypesOf(*lc::FindCodec("opus")).back().guid),
              wil::reg::try_get_value_string(HKEY_LOCAL_MACHINE, kDecoders, nameOf(MFAudioFormat_Opus).c_str())
                  .value_or(L""));
    lc::WithdrawApproval();
    const auto isLeft = [](const auto& entry) {
        return !entry.first.starts_with(L"\\Software\\Microsoft\\Windows\\"); // where Explorer counts the changes
    };
    EXPECT_LE(std::ranges::count_if(Dump(root.get()), isLeft), 3) << "Software, and Classes and Microsoft in it";

    // Store apps cannot load what is registered for one user, so they must keep what Windows has.
    lc::Approve(lc::Scope::CurrentUser, subtypes);
    EXPECT_EQ(decoderFor(lc::CLSID_VideoDecoder), nameOf(lc::CLSID_VideoDecoder));
    EXPECT_EQ(decoderFor(MFAudioFormat_Opus), L"");
    EXPECT_EQ(preferred(kSources, L".flv"), L"");
    EXPECT_EQ(preferred(kSources, L".mkv"), L"");
    lc::WithdrawApproval();

    // Another program has decided about AV1 and Flash before.
    wil::reg::set_value_string(HKEY_CURRENT_USER, kDecoders, nameOf(MFVideoFormat_AV1).c_str(), kOther);
    wil::reg::set_value_string(HKEY_CURRENT_USER, kSources, L".flv", kOther);
    lc::Approve(lc::Scope::AllUsers, subtypes);
    EXPECT_EQ(decoderFor(lc::CLSID_VideoDecoder), nameOf(lc::CLSID_VideoDecoder));
    EXPECT_EQ(decoderFor(MFVideoFormat_AV1), kOther);
    EXPECT_EQ(preferred(kSources, L".flv"), kOther);
    lc::WithdrawApproval();
    EXPECT_EQ(decoderFor(lc::CLSID_VideoDecoder), L"");
    EXPECT_EQ(decoderFor(MFVideoFormat_AV1), kOther);
    EXPECT_EQ(preferred(kSources, L".flv"), kOther);
}

// No program is responsible for most of the files that only we can open. The media player of Windows plays them, but it
// only says so about the formats that Windows knows.
TEST_F(RegistrationTest, LetsTheMediaPlayerOpenFilesWithoutProgram)
{
    const auto offersFor = [](HKEY everybodyOrUser, const std::wstring& type) {
        std::map<std::wstring, std::wstring> offers;
        wil::unique_hkey key;
        if (RegOpenKeyExW(everybodyOrUser, (type + L"\\OpenWithProgids").c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS)
        {
            for (const auto& value : wil::make_range(wil::reg::value_iterator(key.get()), wil::reg::value_iterator()))
            {
                const bool isText = value.type == REG_SZ;
                offers[value.name] = isText ? wil::reg::get_value_string(key.get(), value.name.c_str()) : L"";
            }
        }
        return offers;
    };
    const auto isPlayer = [](const auto& offer) {
        const std::wstring key = offer.first + L"\\Application";
        const auto app = wil::reg::try_get_value_string(HKEY_CLASSES_ROOT, key.c_str(), L"AppUserModelID");
        return app && app->starts_with(L"Microsoft.Zune");
    };
    if (std::ranges::none_of(offersFor(HKEY_CLASSES_ROOT, L".flac"), isPlayer) ||
        std::ranges::none_of(offersFor(HKEY_CLASSES_ROOT, L".mkv"), isPlayer))
    {
        GTEST_SKIP() << "this version of Windows has no media player";
    }
    const std::wstring classes = L"Software\\Classes\\";
    const std::wstring choice = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.ape\\UserChoice";
    wil::reg::set_value_string(HKEY_CURRENT_USER, choice.c_str(), L"ProgId", L"OtherPlayer.ape");
    wil::reg::set_value_string(HKEY_CURRENT_USER, (classes + L".wv\\OpenWithProgids").c_str(), L"OtherPlayer.wv", L"");
    lc::Approve(lc::Scope::AllUsers, {});
    for (const wchar_t* extension : {L".hevc", L".ivf", L".gxf", L".wv", L".dsf", L".dts"})
    {
        EXPECT_TRUE(std::ranges::any_of(offersFor(HKEY_CURRENT_USER, classes + extension), isPlayer))
            << std::filesystem::path(extension).string();
    }
    EXPECT_TRUE(offersFor(HKEY_CURRENT_USER, classes + L".mkv").empty()) << "Windows opens these itself";
    EXPECT_TRUE(offersFor(HKEY_CURRENT_USER, classes + L".mpp").empty()) << "a plan of Microsoft Project";
    EXPECT_TRUE(offersFor(HKEY_CURRENT_USER, classes + L".ape").empty()) << "the user has chosen something else";

    lc::WithdrawApproval();
    EXPECT_EQ(offersFor(HKEY_CURRENT_USER, classes + L".wv"),
              (std::map<std::wstring, std::wstring>{{L"OtherPlayer.wv", L""}}));
    EXPECT_FALSE(Dump(root.get()).contains(L"\\Software\\Classes\\.hevc\\"));

    // Store apps cannot use what is only registered for one user.
    lc::Approve(lc::Scope::CurrentUser, {});
    EXPECT_TRUE(offersFor(HKEY_CURRENT_USER, classes + L".hevc").empty());
    lc::WithdrawApproval();
}

// A name we take away from Windows must not be the only one that approves something that works.
TEST_F(RegistrationTest, KeepsTheComponentsOfWindowsApproved)
{
    const auto valuesOf = [](HKEY hive, const wchar_t* list) {
        std::map<std::wstring, std::wstring> values;
        wil::unique_hkey key;
        if (RegOpenKeyExW(hive, list, 0, KEY_READ, &key) == ERROR_SUCCESS)
        {
            for (const auto& value : wil::make_range(wil::reg::value_iterator(key.get()), wil::reg::value_iterator()))
            {
                std::wstring name = value.name;
                std::ranges::transform(name, name.begin(), towupper);
                values[name] = wil::reg::get_value_string(key.get(), value.name.c_str());
            }
        }
        return values;
    };
    lc::Approve(lc::Scope::AllUsers, lc::SubtypesToApprove());

    for (const wchar_t* list : {L"Software\\Classes\\MediaFoundation\\Transforms\\Preferred",
                                L"Software\\Classes\\MediaFoundation\\MediaSources\\Preferred"})
    {
        const auto listOfWindows = valuesOf(HKEY_LOCAL_MACHINE, list);
        std::map<std::wstring, std::wstring> now = valuesOf(HKEY_CURRENT_USER, list);
        EXPECT_FALSE(now.empty());
        now.insert(listOfWindows.begin(), listOfWindows.end()); // the choices of the user stay
        for (const auto& [name, text] : listOfWindows)
        {
            GUID clsid{};
            ASSERT_HRESULT_SUCCEEDED(CLSIDFromString(text.c_str(), &clsid));
            const bool isApproved = std::ranges::any_of(now, [&](const auto& entry) {
                GUID other{};
                return SUCCEEDED(CLSIDFromString(entry.second.c_str(), &other)) && other == clsid;
            });
            wil::com_ptr<IUnknown> component;
            EXPECT_TRUE(isApproved ||
                        FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&component))))
                << std::filesystem::path(name + L" " + text).string();
        }
    }
}

TEST_F(RegistrationTest, TakesOnlyWhatIsAskedFor)
{
    const lc::Subtype* hevc = lc::FindSubtype(lc::MediaKind::Video, MFVideoFormat_HEVC);
    ASSERT_TRUE(hevc);
    const auto subtypes = lc::InputSubtypes(lc::MediaKind::Video, {*hevc});
    const auto contains = [&](const GUID& guid) { return std::ranges::find(subtypes, guid) != subtypes.end(); };
    EXPECT_TRUE(contains(MFVideoFormat_HEVC));
    EXPECT_FALSE(contains(MFVideoFormat_HEVC_ES)) << "another name for the same format";
    EXPECT_FALSE(contains(MFVideoFormat_H264));
    // What our own media source delivers can always be decoded.
    EXPECT_TRUE(contains(lc::SubtypesOf(*lc::FindCodec("h264")).back().guid));
    EXPECT_THROW(lc::Register(lc::Scope::CurrentUser, {.library = L"librecodecs.dll"}), wil::ResultException);
}

} // namespace
} // namespace lctest
