#include "pch.h"

#include "image/comic_file.h"

#include <algorithm>
#include <cwctype>

#include <archive.h>
#include <archive_entry.h>
#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

bool IsPicture(std::wstring_view name)
{
    constexpr std::wstring_view kExtensions[] = {L"jpg",  L"jpeg", L"png", L"gif", L"bmp",
                                                 L"webp", L"avif", L"jxl", L"tif", L"tiff"};
    const size_t dot = name.rfind(L'.');
    std::wstring extension(dot != name.npos ? name.substr(dot + 1) : std::wstring_view());
    std::ranges::transform(extension, extension.begin(), [](wchar_t letter) { return std::towlower(letter); });
    return std::ranges::find(kExtensions, extension) != std::end(kExtensions);
}

// A Mac adds a second file to every one that has something to say about it.
bool IsIgnored(std::wstring_view name)
{
    return name.empty() || name.ends_with(L'/') || name.starts_with(L"__MACOSX/") || name.find(L"/._") != name.npos;
}

// Goes through an archive from its beginning.
class PackedFile
{
public:
    explicit PackedFile(AVIOContext* file)
        : m_file(file), m_reader(archive_read_new(), archive_read_free), m_buffer(64 * 1024)
    {
        THROW_IF_NULL_ALLOC(m_reader);
        avio_seek(file, 0, SEEK_SET);
        archive* const reader = m_reader.get();
        archive_read_support_format_rar(reader);
        archive_read_support_format_rar5(reader);
        archive_read_support_format_7zip(reader);
        archive_read_support_format_tar(reader);
        archive_read_set_read_callback(reader, Read);
        archive_read_set_skip_callback(reader, Skip);
        archive_read_set_seek_callback(reader, Seek);
        archive_read_set_callback_data(reader, this);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, archive_read_open1(reader) != ARCHIVE_OK);
    }

    // The name of the next file. Nothing at the end, or where the archive is damaged.
    std::optional<std::wstring> Next()
    {
        const int result = archive_read_next_header(m_reader.get(), &m_entry);
        if (result != ARCHIVE_OK && result != ARCHIVE_WARN)
        {
            return std::nullopt;
        }
        const wchar_t* const name = archive_entry_pathname_w(m_entry);
        std::wstring text = name && archive_entry_filetype(m_entry) != AE_IFDIR ? name : L"";
        std::ranges::replace(text, L'\\', L'/');
        return text;
    }

    // Everything in this file
    std::vector<uint8_t> Extract()
    {
        constexpr size_t kLargest = 256 * 1024 * 1024;
        std::vector<uint8_t> data;
        for (;;)
        {
            const size_t before = data.size();
            data.resize(before + 1024 * 1024);
            const la_ssize_t length = archive_read_data(m_reader.get(), &data[before], data.size() - before);
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length < 0 || before > kLargest);
            data.resize(before + static_cast<size_t>(length));
            if (length == 0)
            {
                return data;
            }
        }
    }

private:
    static la_ssize_t Read(archive*, void* data, const void** buffer) noexcept
    {
        auto& self = *static_cast<PackedFile*>(data);
        *buffer = self.m_buffer.data();
        return std::max(avio_read_partial(self.m_file, self.m_buffer.data(), static_cast<int>(self.m_buffer.size())),
                        0);
    }

    static la_int64_t Skip(archive*, void* data, la_int64_t length) noexcept
    {
        AVIOContext* const file = static_cast<PackedFile*>(data)->m_file;
        const int64_t before = avio_tell(file);
        const int64_t possible = std::clamp<int64_t>(length, 0, std::max<int64_t>(avio_size(file) - before, 0));
        return avio_seek(file, before + possible, SEEK_SET) < 0 ? 0 : possible;
    }

    static la_int64_t Seek(archive*, void* data, la_int64_t place, int origin) noexcept
    {
        AVIOContext* const file = static_cast<PackedFile*>(data)->m_file;
        const int64_t begin = origin == SEEK_CUR ? avio_tell(file) : origin == SEEK_END ? avio_size(file) : 0;
        const int64_t reached = avio_seek(file, begin + place, SEEK_SET);
        return reached < 0 ? ARCHIVE_FATAL : reached;
    }

    AVIOContext* const m_file;
    const std::unique_ptr<archive, decltype(&archive_read_free)> m_reader;
    std::vector<uint8_t> m_buffer;
    archive_entry* m_entry = nullptr;
};

} // namespace

size_t FindFirstPage(const std::vector<std::wstring>& names)
{
    constexpr int kMostOthers = 3;
    size_t first = names.size();
    int others = 0;
    for (size_t i = 0; i < names.size(); ++i)
    {
        if (IsIgnored(names[i]))
        {
            continue;
        }
        if (!IsPicture(names[i]))
        {
            ++others;
            continue;
        }
        // Page 2 comes before page 10.
        const bool isBefore = first == names.size() || StrCmpLogicalW(names[i].c_str(), names[first].c_str()) < 0;
        first = isBefore ? i : first;
    }
    // Pictures inside of a document say nothing about it.
    const auto isMark = [](const std::wstring& name) { return name == L"[Content_Types].xml" || name == L"mimetype"; };
    const bool isDocument = others > kMostOthers || std::ranges::any_of(names, isMark);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, first == names.size() || isDocument);
    return first;
}

std::vector<uint8_t> ReadFirstPage(AVIOContext* file)
{
    constexpr size_t kMostFiles = 100'000;
    std::vector<std::wstring> names;
    PackedFile list(file);
    for (auto name = list.Next(); name && names.size() < kMostFiles; name = list.Next())
    {
        names.push_back(std::move(*name));
    }
    const size_t page = FindFirstPage(names);
    PackedFile again(file);
    for (size_t i = 0; i <= page; ++i)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !again.Next());
    }
    return again.Extract();
}

} // namespace lc
