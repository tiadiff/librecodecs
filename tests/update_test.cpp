// Finding and unpacking new versions. tests/updates.ps1 tries the rest, because it changes the computer.

#include "pch.h"

#include "common/guids.h"
#include "setup/archive.h"
#include "setup/registration.h"
#include "setup/release.h"
#include "setup/user_setup.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <filesystem>
#include <fstream>

namespace lctest
{
namespace
{

TEST(Release, ComparesVersions)
{
    // From the oldest to the newest.
    constexpr const wchar_t* kVersions[] = {
        L"0.9.0", L"0.10.0", L"0.13.0", L"0.14.0-alpha.3", L"0.14.0", L"0.14.1", L"0.15.0-alpha.1", L"0.15.0", L"1.0.0",
    };
    for (size_t i = 0; i < std::size(kVersions); ++i)
    {
        const auto version = lc::ParseVersion(kVersions[i]);
        ASSERT_TRUE(version) << i;
        EXPECT_EQ(version->isStable, std::wstring_view(kVersions[i]).find(L'-') == std::wstring_view::npos) << i;
        EXPECT_FALSE(version > version);
        for (size_t later = i + 1; later < std::size(kVersions); ++later)
        {
            EXPECT_LT(version, lc::ParseVersion(kVersions[later])) << i << " and " << later;
        }
    }
    // An installation that does not know its version is older than everything.
    EXPECT_LT(lc::ParseVersion(L""), lc::ParseVersion(L"0.1.0"));
}

TEST(Release, KnowsWhatIsNoVersion)
{
    for (const wchar_t* text : {L"", L"1", L"1.2", L"1.2.", L"1..3", L"1.2.3.4", L"v1.2.3", L"1.2.x", L" 1.2.3",
                                L"1.2.-3", L"1.2.12345678901", L"-1.2.3", L"latest"})
    {
        EXPECT_FALSE(lc::ParseVersion(text)) << std::filesystem::path(text).string();
    }
}

TEST(Release, ReadsTheAddressOfItsPage)
{
    const auto release = lc::ReadReleaseAddress(L"https://github.com/somebody/something/releases/tag/v0.15.0");
    ASSERT_TRUE(release);
    EXPECT_EQ(release->version, L"0.15.0");
    EXPECT_EQ(release->files, L"https://github.com/somebody/something/releases/download/v0.15.0/");
    EXPECT_EQ(lc::ArchiveName(release->version), L"HEVC-HEIC-and-More-LibreCodec-0.15.0.zip");
    // Without a release, GitHub shows the empty list. The others would lead to other places.
    for (const wchar_t* address :
         {L"https://github.com/somebody/something/releases", L"https://github.com/a/b/releases/tag/v",
          L"https://github.com/a/b/releases/tag/v0.15.0/../../c", L"https://github.com/a/b/releases/tag/v0.15.0-%2e%2e",
          L"https://github.com/a/b/releases/tag/v0.15.0?x=y", L"https://github.com/login"})
    {
        EXPECT_FALSE(lc::ReadReleaseAddress(address)) << std::filesystem::path(address).string();
    }
}

TEST(Release, FindsTheChecksumOfAFile)
{
    const std::string first(64, 'a');
    const std::string second = "0123456789abcdefABCDEF0123456789abcdef0123456789abcdef0123456789";
    const std::string list = first + "  one.zip\n" + second + " *two.zip\r\n" + first + "  damaged";
    const auto checksum = lc::FindChecksum(list, "two.zip");
    ASSERT_TRUE(checksum);
    EXPECT_EQ((*checksum)[0], 0x01);
    EXPECT_EQ((*checksum)[8], 0xab);
    EXPECT_EQ((*checksum)[31], 0x89);
    EXPECT_EQ(lc::FindChecksum(list, "one.zip")->front(), 0xaa);
    EXPECT_FALSE(lc::FindChecksum(list, "three.zip"));
    EXPECT_FALSE(lc::FindChecksum(list, "wo.zip")) << "only a part of the name";
    EXPECT_FALSE(lc::FindChecksum(std::string(64, 'x') + "  one.zip", "one.zip"));
    EXPECT_FALSE(lc::FindChecksum("", "one.zip"));
    EXPECT_FALSE(lc::FindChecksum("abc", "one.zip"));
}

// --- The archive ----------------------------------------------------------------------------------------------------

// Writes ZIP archives like those of PowerShell.
class ArchiveWriter
{
public:
    void Add(const std::string& name, const std::string& content, bool isPacked)
    {
        std::string data = content;
        if (isPacked)
        {
            z_stream stream{};
            ASSERT_EQ(deflateInit2(&stream, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY), Z_OK);
            data.resize(deflateBound(&stream, static_cast<uLong>(content.size())));
            stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(content.data()));
            stream.avail_in = static_cast<uInt>(content.size());
            stream.next_out = reinterpret_cast<Bytef*>(data.data());
            stream.avail_out = static_cast<uInt>(data.size());
            ASSERT_EQ(deflate(&stream, Z_FINISH), Z_STREAM_END);
            data.resize(stream.total_out);
            deflateEnd(&stream);
        }
        const auto checksum =
            crc32(0, reinterpret_cast<const Bytef*>(content.data()), static_cast<uInt>(content.size()));
        const auto position = static_cast<uint32_t>(m_files.size());
        std::string description = Number(20, 2) + Number(0, 2) + Number(isPacked ? 8 : 0, 2) + Number(0, 4) +
                                  Number(checksum, 4) + Number(static_cast<uint32_t>(data.size()), 4) +
                                  Number(static_cast<uint32_t>(content.size()), 4) +
                                  Number(static_cast<uint32_t>(name.size()), 2) + Number(0, 2);
        m_files += Number(0x04034b50, 4) + description + name + data;
        m_list += Number(0x02014b50, 4) + Number(20, 2) + description + Number(0, 2) + Number(0, 2) + Number(0, 2) +
                  Number(0, 4) + Number(position, 4) + name;
        ++m_count;
    }

    std::string Finish(const std::string& comment = {}) const
    {
        return m_files + m_list + Number(0x06054b50, 4) + Number(0, 4) + Number(m_count, 2) + Number(m_count, 2) +
               Number(static_cast<uint32_t>(m_list.size()), 4) + Number(static_cast<uint32_t>(m_files.size()), 4) +
               Number(static_cast<uint32_t>(comment.size()), 2) + comment;
    }

private:
    static std::string Number(uint32_t number, size_t size)
    {
        return std::string(reinterpret_cast<const char*>(&number), size);
    }

    std::string m_files;
    std::string m_list;
    uint32_t m_count = 0;
};

class ArchiveTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        folder =
            std::filesystem::temp_directory_path() / (L"librecodec-test-" + std::to_wstring(GetCurrentProcessId()));
        std::filesystem::create_directories(folder);
    }

    void TearDown() override { std::filesystem::remove_all(folder); }

    HRESULT Extract(const std::string& archive) const
    try
    {
        const std::filesystem::path path = folder / "archive.zip";
        std::ofstream(path, std::ios::binary) << archive;
        lc::ExtractArchive(path, folder / "files");
        return S_OK;
    }
    CATCH_RETURN();

    std::string Read(const char* name) const
    {
        std::ifstream file(folder / "files" / name, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    std::filesystem::path folder;
};

TEST_F(ArchiveTest, PutsTheFilesIntoTheirFolders)
{
    std::string large;
    for (int i = 0; i < 50000; ++i)
    {
        large += std::to_string(i * 7919 % 100003);
    }
    ArchiveWriter writer;
    writer.Add("small.txt", "Hello", false);
    writer.Add("x86\\large.dll", large, true);
    writer.Add("folder/", "", false);
    writer.Add("folder/in/another.txt", "", false);
    ASSERT_EQ(Extract(writer.Finish("Made by a test")), S_OK);
    EXPECT_EQ(Read("small.txt"), "Hello");
    EXPECT_EQ(Read("x86/large.dll"), large);
    EXPECT_TRUE(std::filesystem::exists(folder / "files/folder/in/another.txt"));
}

TEST_F(ArchiveTest, StaysInItsFolder)
{
    for (const char* name : {"../outside.txt", "x86\\..\\..\\outside.txt", "C:\\outside.txt", "/outside.txt",
                             "\\\\server\\outside.txt", "file.txt:stream", ""})
    {
        ArchiveWriter writer;
        writer.Add(name, "Hello", false);
        EXPECT_EQ(Extract(writer.Finish()), HRESULT_FROM_WIN32(ERROR_INVALID_NAME)) << name;
        EXPECT_FALSE(std::filesystem::exists(folder / "outside.txt"));
    }
}

TEST_F(ArchiveTest, NoticesEveryDamage)
{
    ArchiveWriter writer;
    writer.Add("small.txt", "Hello", false);
    writer.Add("packed.txt", std::string(1000, 'x') + "the end", true);
    const std::string archive = writer.Finish();
    ASSERT_EQ(Extract(archive), S_OK);
    // Not every byte: writing so many files takes long when a virus scanner looks at them.
    for (size_t size = 0; size < archive.size(); size += 7)
    {
        EXPECT_NE(Extract(archive.substr(0, size)), S_OK) << size;
    }
    // A wrong byte either does not matter, as in the time of a file, or it is noticed.
    for (size_t i = 0; i < archive.size(); i += 5)
    {
        std::string damaged = archive;
        damaged[i] = static_cast<char>(damaged[i] ^ 0x5a);
        std::filesystem::remove_all(folder / "files");
        if (Extract(damaged) == S_OK && std::filesystem::exists(folder / "files/small.txt"))
        {
            EXPECT_EQ(Read("small.txt"), "Hello") << i;
        }
    }
}

// --- The users ------------------------------------------------------------------------------------------------------

// Remembers what the Task Scheduler would be told.
class Status final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                                         ITaskHandlerStatus>
{
public:
    IFACEMETHODIMP UpdateStatus(short, BSTR) override { return S_OK; }
    IFACEMETHODIMP TaskCompleted(HRESULT code) override
    {
        result = code;
        return S_OK;
    }

    std::optional<HRESULT> result;
};

class UserSetupTest : public ::testing::Test
{
protected:
    // What a user has is in a key that is deleted afterwards.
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

    std::wstring path;
    wil::unique_hkey root;
};

TEST_F(UserSetupTest, IsNeededOncePerVersion)
{
    const bool isInstalled = lc::RegisteredLibrary(lc::Scope::AllUsers).has_value();
    const bool isThisVersion = lc::RegisteredVersion(lc::Scope::AllUsers) == _CRT_WIDE(LIBRECODECS_VERSION);
    EXPECT_EQ(lc::NeedsApproval(), isInstalled);
    lc::Approve(lc::Scope::AllUsers, {});
    EXPECT_EQ(lc::NeedsApproval(), isInstalled && !isThisVersion);
    lc::WithdrawApproval();
    EXPECT_EQ(lc::NeedsApproval(), isInstalled);
    lc::RefuseApproval();
    EXPECT_FALSE(lc::NeedsApproval()) << "The user does not want it.";
    lc::WithdrawApproval();
    EXPECT_NE(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\LibreCodecs", 0, KEY_READ, wil::unique_hkey().put()),
              ERROR_SUCCESS)
        << "Something is left.";
}

TEST_F(UserSetupTest, TellsTheTaskSchedulerWhenItIsDone)
{
    lc::RefuseApproval(); // so that there is nothing to do
    const auto handler = Microsoft::WRL::Make<lc::UserSetup>();
    const auto status = Microsoft::WRL::Make<Status>();
    EXPECT_EQ(handler->Start(status.Get(), nullptr), S_OK);
    EXPECT_EQ(status->result, S_OK);
    EXPECT_EQ(handler->Start(nullptr, nullptr), S_OK);
}

} // namespace
} // namespace lctest
