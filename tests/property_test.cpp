// What Explorer shows about files: how long they take, how large their pictures are, and what their tags say.

#include "pch.h"

#include "common/guids.h"
#include "properties/file_properties.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlwapi.h>

#include <map>

namespace lctest
{
namespace
{

using Bytes = std::vector<uint8_t>;

wil::com_ptr<IStream> OpenStream(const std::string& name)
{
    wil::com_ptr<IStream> stream;
    THROW_IF_FAILED(
        SHCreateStreamOnFileEx(MediaPath(name).c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream));
    return stream;
}

wil::com_ptr<IStream> MakeStream(const Bytes& data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    return stream;
}

wil::unique_prop_variant ValueOf(IPropertyStore* properties, const PROPERTYKEY& key)
{
    wil::unique_prop_variant value;
    THROW_IF_FAILED(properties->GetValue(key, &value));
    return value;
}

std::wstring TextOf(IPropertyStore* properties, const PROPERTYKEY& key)
{
    const auto value = ValueOf(properties, key);
    wil::unique_cotaskmem_string text;
    THROW_IF_FAILED(PropVariantToStringAlloc(value, &text));
    return text.get();
}

// Zero when it is not there.
uint64_t NumberOf(IPropertyStore* properties, const PROPERTYKEY& key)
{
    const auto value = ValueOf(properties, key);
    return PropVariantToUInt64WithDefault(value, 0);
}

template <typename T>
void Append(Bytes& data, T value)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
    data.insert(data.end(), bytes, bytes + sizeof(value));
}

void AppendText(Bytes& data, std::string_view text)
{
    data.insert(data.end(), text.begin(), text.end());
}

// Adds the kind of tag that most formats without losses have.
void AppendApeTag(Bytes& file, const std::map<std::string, std::string>& items)
{
    constexpr uint32_t kVersion = 2000;
    Bytes tag;
    for (const auto& [name, text] : items)
    {
        Append(tag, static_cast<uint32_t>(text.size()));
        Append(tag, uint32_t{0}); // it is text
        AppendText(tag, name);
        tag.push_back(0);
        AppendText(tag, text);
    }
    constexpr uint32_t kFooter = 32;
    const auto size = static_cast<uint32_t>(tag.size()) + kFooter;
    AppendText(tag, "APETAGEX");
    Append(tag, kVersion);
    Append(tag, size);
    Append(tag, static_cast<uint32_t>(items.size()));
    Append(tag, uint32_t{0});
    Append(tag, uint64_t{0});
    file.insert(file.end(), tag.begin(), tag.end());
}

// A file with one bit per sample, as on a Super Audio CD.
Bytes MakeDsd(uint32_t sampleRate, uint32_t channels, uint32_t blocks)
{
    constexpr uint32_t kBlock = 4096; // bytes of one channel
    const uint64_t dataSize = uint64_t{kBlock} * channels * blocks;
    Bytes file;
    AppendText(file, "DSD ");
    Append(file, uint64_t{28});
    Append(file, 28 + 52 + 12 + dataSize);
    Append(file, uint64_t{0}); // no tags
    AppendText(file, "fmt ");
    Append(file, uint64_t{52});
    Append(file, uint32_t{1}); // the version
    Append(file, uint32_t{0}); // the samples are there as they are
    Append(file, channels);    // how they are arranged
    Append(file, channels);
    Append(file, sampleRate);
    Append(file, uint32_t{1}); // the first sample is the lowest bit
    Append(file, uint64_t{8} * kBlock * blocks);
    Append(file, kBlock);
    Append(file, uint32_t{0});
    AppendText(file, "data");
    Append(file, 12 + dataSize);
    file.insert(file.end(), static_cast<size_t>(dataSize), uint8_t{0x69}); // silence
    return file;
}

TEST(FileProperties, ReadTheTagsOfMusic)
{
    const std::pair<PROPERTYKEY, const wchar_t*> expected[] = {
        {PKEY_Title, L"Caf\u00e9 at Night"},
        {PKEY_Comment, L"A comment"},
        {PKEY_Copyright, L"Nobody"},
        {PKEY_Media_Year, L"2019"},
        {PKEY_Media_Publisher, L"The Label"},
        {PKEY_Media_EncodedBy, L"A program"},
        {PKEY_Music_Artist, L"First Artist; Second Artist"},
        {PKEY_Music_AlbumArtist, L"The Band"},
        {PKEY_Music_AlbumTitle, L"The Album"},
        {PKEY_Music_TrackNumber, L"3"},
        {PKEY_Music_PartOfSet, L"1/2"},
        {PKEY_Music_Genre, L"Jazz"},
        {PKEY_Music_Composer, L"The Composer"},
        {PKEY_DRM_IsProtected, L"0"},
    };
    // In an Ogg file, the tags belong to the stream.
    for (const char* name : {"tagged.aiff", "tagged.opus"})
    {
        const auto properties = lc::ReadFileProperties(OpenStream(name).get());
        for (const auto& [key, text] : expected)
        {
            wil::unique_cotaskmem_string label;
            ASSERT_HRESULT_SUCCEEDED(PSGetNameFromPropertyKey(key, &label));
            EXPECT_EQ(TextOf(properties.get(), key), text)
                << name << ", " << std::filesystem::path(label.get()).string();
        }
        EXPECT_NEAR(static_cast<double>(NumberOf(properties.get(), PKEY_Media_Duration)), 0.2e7, 0.02e7) << name;
        EXPECT_EQ(NumberOf(properties.get(), PKEY_Video_FrameWidth), 0u) << "the cover is not a film";
    }
}

TEST(FileProperties, UnderstandTheNamesOfApeTags)
{
    Bytes file = ReadFile(MediaPath("wavpack.wv"));
    const auto without = lc::ReadFileProperties(MakeStream(file).get());
    // Old programs did not write UTF-8.
    constexpr char kOldText[] = "Caf\xe9";
    wchar_t oldText[ARRAYSIZE(kOldText)] = {};
    ASSERT_NE(MultiByteToWideChar(CP_ACP, 0, kOldText, -1, oldText, ARRAYSIZE(oldText)), 0);
    AppendApeTag(file, {
                           {"Album Artist", "The Band"},
                           {"Artist", kOldText},
                           {"Title", "  A title with blanks\r\n"},
                           {"Track", "07/12"},
                           {"Year", "17.5.2019"},
                           {"Disc", "2"},
                           {"BPM", "120"},
                           {"Comment", " "},
                       });
    const auto properties = lc::ReadFileProperties(MakeStream(file).get());
    EXPECT_EQ(TextOf(properties.get(), PKEY_Music_AlbumArtist), L"The Band");
    EXPECT_EQ(TextOf(properties.get(), PKEY_Music_Artist), oldText);
    EXPECT_EQ(TextOf(properties.get(), PKEY_Title), L"A title with blanks");
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Music_TrackNumber), 7u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Media_Year), 2019u);
    EXPECT_EQ(TextOf(properties.get(), PKEY_Music_PartOfSet), L"2");
    EXPECT_EQ(TextOf(properties.get(), PKEY_Music_BeatsPerMinute), L"120");
    EXPECT_EQ(ValueOf(properties.get(), PKEY_Comment).vt, VT_EMPTY);
    for (const auto& each : {without, properties})
    {
        EXPECT_EQ(NumberOf(each.get(), PKEY_Media_Duration), 10'000'000u);
        EXPECT_EQ(NumberOf(each.get(), PKEY_Audio_SampleRate), 48000u);
        EXPECT_EQ(NumberOf(each.get(), PKEY_Audio_SampleSize), 16u);
        EXPECT_EQ(NumberOf(each.get(), PKEY_Audio_ChannelCount), 1u);
    }
}

TEST(FileProperties, DescribeFilms)
{
    const auto properties = lc::ReadFileProperties(OpenStream("movie-flv.flv").get());
    EXPECT_NEAR(static_cast<double>(NumberOf(properties.get(), PKEY_Media_Duration)), 1e7, 0.05e7);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Video_FrameWidth), 320u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Video_FrameHeight), 180u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Video_FrameRate), 30000u) << "in thousandths";
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_SampleRate), 44100u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_ChannelCount), 2u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_EncodingBitrate), 128000u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_SampleSize), 0u) << "MP3 does not keep the samples";
    // The file says that the pictures take 200 kbit/s, which was only the wish of somebody.
    const uint64_t total = NumberOf(properties.get(), PKEY_Video_TotalBitrate);
    const auto size = static_cast<double>(std::filesystem::file_size(MediaPath("movie-flv.flv")));
    EXPECT_NEAR(static_cast<double>(total), 8 * size, 0.05 * 8 * size);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Video_EncodingBitrate) + 128000, total);

    // How long a bare stream takes is only known when somebody has counted its pictures.
    const auto bare = lc::ReadFileProperties(OpenStream("hevc-main.hevc").get());
    EXPECT_EQ(NumberOf(bare.get(), PKEY_Video_FrameWidth), 320u);
    EXPECT_NEAR(static_cast<double>(NumberOf(bare.get(), PKEY_Media_Duration)), 1e7, 0.05e7);
    EXPECT_EQ(ValueOf(bare.get(), PKEY_Audio_ChannelCount).vt, VT_EMPTY);
}

TEST(FileProperties, CountTheBitsOfDsd)
{
    constexpr uint32_t kSampleRate = 2'822'400;
    const auto properties = lc::ReadFileProperties(MakeStream(MakeDsd(kSampleRate, 2, 50)).get());
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_SampleRate), kSampleRate);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_SampleSize), 1u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_ChannelCount), 2u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Audio_EncodingBitrate), 2 * kSampleRate);
    EXPECT_NEAR(static_cast<double>(NumberOf(properties.get(), PKEY_Media_Duration)), 50 * 4096 * 8 * 1e7 / kSampleRate,
                2);
}

// Windows sorts and shows them wrongly otherwise.
TEST(FileProperties, HaveTheirRightTypes)
{
    int count = 0;
    for (const char* name : {"tagged.aiff", "movie-flv.flv", "hevc-rotated.mp4"})
    {
        const auto properties = lc::ReadFileProperties(OpenStream(name).get());
        DWORD found = 0;
        ASSERT_HRESULT_SUCCEEDED(properties->GetCount(&found));
        for (DWORD i = 0; i < found; ++i)
        {
            PROPERTYKEY key{};
            ASSERT_HRESULT_SUCCEEDED(properties->GetAt(i, &key));
            wil::com_ptr<IPropertyDescription> description;
            ASSERT_HRESULT_SUCCEEDED(PSGetPropertyDescription(key, IID_PPV_ARGS(&description)));
            VARTYPE type = VT_EMPTY;
            ASSERT_HRESULT_SUCCEEDED(description->GetPropertyType(&type));
            wil::unique_cotaskmem_string label;
            ASSERT_HRESULT_SUCCEEDED(description->GetCanonicalName(&label));
            EXPECT_EQ(ValueOf(properties.get(), key).vt, type) << std::filesystem::path(label.get()).string();
            ++count;
        }
    }
    EXPECT_GT(count, 30);
}

TEST(FileProperties, FailForOtherFiles)
{
    Bytes text;
    for (int i = 0; i < 1000; ++i)
    {
        AppendText(text, "This is not a film. ");
    }
    EXPECT_THROW(lc::ReadFileProperties(MakeStream(text).get()), wil::ResultException);
    EXPECT_THROW(lc::ReadFileProperties(MakeStream(Bytes(1)).get()), wil::ResultException);
    EXPECT_THROW(lc::ReadFileProperties(OpenStream("picture.png").get()), wil::ResultException);
}

TEST(PropertyHandler, CanOnlyRead)
{
    const auto handler = CreateComponent<IInitializeWithStream>(lc::CLSID_PropertyHandler);
    const auto properties = handler.query<IPropertyStore>();
    const auto stream = OpenStream("movie-flv.flv");
    DWORD count = 0;
    EXPECT_EQ(properties->GetCount(&count), E_UNEXPECTED);
    EXPECT_EQ(handler->Initialize(nullptr, STGM_READ), E_POINTER);
    EXPECT_EQ(handler->Initialize(stream.get(), STGM_READWRITE), STG_E_ACCESSDENIED)
        << "or Explorer offers to change it";
    ASSERT_HRESULT_SUCCEEDED(handler->Initialize(stream.get(), STGM_READ));
    EXPECT_EQ(handler->Initialize(stream.get(), STGM_READ), HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED));

    ASSERT_HRESULT_SUCCEEDED(properties->GetCount(&count));
    EXPECT_GT(count, 5u);
    EXPECT_EQ(NumberOf(properties.get(), PKEY_Video_FrameWidth), 320u);
    EXPECT_EQ(properties.query<IPropertyStoreCapabilities>()->IsPropertyWritable(PKEY_Title), S_FALSE);
    wil::unique_prop_variant title;
    ASSERT_HRESULT_SUCCEEDED(InitPropVariantFromString(L"Another title", &title));
    EXPECT_HRESULT_FAILED(properties->SetValue(PKEY_Title, title));
    EXPECT_HRESULT_FAILED(properties->Commit());
}

// As long as somebody has the file open, it cannot be deleted. Explorer keeps the handler for a while.
TEST(PropertyHandler, LetsGoOfTheFile)
{
    for (const GUID& clsid : {lc::CLSID_PropertyHandler, lc::CLSID_PropertyReader})
    {
        const auto handler = CreateComponent<IInitializeWithStream>(clsid);
        const auto stream = OpenStream("tagged.aiff");
        const auto countReferences = [&] {
            stream->AddRef();
            return stream->Release();
        };
        const ULONG before = countReferences();
        ASSERT_HRESULT_SUCCEEDED(handler->Initialize(stream.get(), STGM_READ));
        EXPECT_EQ(countReferences(), before);
        EXPECT_EQ(TextOf(handler.query<IPropertyStore>().get(), PKEY_Music_AlbumTitle), L"The Album");
    }
}

} // namespace
} // namespace lctest
