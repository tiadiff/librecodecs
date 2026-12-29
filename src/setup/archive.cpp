#include "pch.h"

#include "setup/archive.h"

#include <fstream>

#include <zlib.h>

namespace lc
{
namespace
{

constexpr HRESULT kDamaged = HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);

using Bytes = std::span<const uint8_t>;

Bytes Part(Bytes data, size_t position, size_t size)
{
    THROW_HR_IF(kDamaged, position > data.size() || size > data.size() - position);
    return data.subspan(position, size);
}

// Numbers are little-endian.
uint32_t Number(Bytes data, size_t position, size_t size)
{
    uint32_t number = 0;
    memcpy(&number, Part(data, position, size).data(), size);
    return number;
}

std::vector<uint8_t> ReadFile(const std::filesystem::path& path)
{
    constexpr uintmax_t kLargest = 512 * 1024 * 1024;
    const uintmax_t size = std::filesystem::file_size(path);
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), size > kLargest);
    std::vector<uint8_t> content(static_cast<size_t>(size));
    std::ifstream file(path, std::ios::binary);
    file.read(reinterpret_cast<char*>(content.data()), static_cast<std::streamsize>(content.size()));
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_READ_FAULT), !file);
    return content;
}

// An archive ends with a list of its files, and that with a description of 22 bytes and a comment.
Bytes FindList(Bytes archive, uint32_t& count)
{
    constexpr uint32_t kSignature = 0x06054b50;
    constexpr size_t kSize = 22;
    constexpr size_t kLongestComment = 0xffff;
    for (size_t distance = kSize; distance <= std::min(archive.size(), kSize + kLongestComment); ++distance)
    {
        const Bytes end = archive.subspan(archive.size() - distance);
        if (Number(end, 0, 4) == kSignature)
        {
            count = Number(end, 10, 2);
            return Part(archive, Number(end, 16, 4), Number(end, 12, 4));
        }
    }
    THROW_HR(kDamaged);
}

struct Entry
{
    std::string name;
    uint32_t method = 0;
    uint32_t checksum = 0;
    uint32_t packedSize = 0;
    uint32_t size = 0;
    uint32_t position = 0;
};

// Takes the first entry off the list.
Entry TakeEntry(Bytes& list)
{
    constexpr uint32_t kSignature = 0x02014b50;
    constexpr size_t kHeader = 46;
    THROW_HR_IF(kDamaged, Number(list, 0, 4) != kSignature);
    const Bytes name = Part(list, kHeader, Number(list, 28, 2));
    Entry entry{
        .name = std::string(name.begin(), name.end()),
        .method = Number(list, 10, 2),
        .checksum = Number(list, 16, 4),
        .packedSize = Number(list, 20, 4),
        .size = Number(list, 24, 4),
        .position = Number(list, 42, 4),
    };
    list = list.subspan(Part(list, 0, kHeader + name.size() + Number(list, 30, 2) + Number(list, 32, 2)).size());
    return entry;
}

Bytes FindPackedData(Bytes archive, const Entry& entry)
{
    constexpr uint32_t kSignature = 0x04034b50;
    constexpr size_t kHeader = 30;
    const Bytes header = Part(archive, entry.position, kHeader);
    THROW_HR_IF(kDamaged, Number(header, 0, 4) != kSignature);
    return Part(archive, entry.position + kHeader + Number(header, 26, 2) + Number(header, 28, 2), entry.packedSize);
}

std::vector<uint8_t> Unpack(Bytes packed, const Entry& entry)
{
    constexpr uint32_t kStored = 0;
    constexpr uint32_t kDeflated = 8;
    std::vector<uint8_t> content;
    if (entry.method == kStored)
    {
        content.assign(packed.begin(), packed.end());
    }
    else
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), entry.method != kDeflated);
        // Nothing gets smaller than a thousandth with this method.
        THROW_HR_IF(kDamaged, entry.size / 1100 > packed.size());
        content.resize(entry.size);
        z_stream stream{};
        THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, -MAX_WBITS) != Z_OK);
        const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
        stream.next_in = const_cast<uint8_t*>(packed.data());
        stream.avail_in = static_cast<uInt>(packed.size());
        stream.next_out = content.data();
        stream.avail_out = static_cast<uInt>(content.size());
        THROW_HR_IF(kDamaged, inflate(&stream, Z_FINISH) != Z_STREAM_END);
        content.resize(stream.total_out);
    }
    THROW_HR_IF(kDamaged, content.size() != entry.size ||
                              crc32(0, content.data(), static_cast<uInt>(content.size())) != entry.checksum);
    return content;
}

// Whether a file stays in the folder: its name does not begin with a drive or at the top of one, and does not go up.
bool IsBelow(const std::string& name)
{
    return !name.empty() && name.front() != '\\' && name.find(':') == std::string::npos &&
           name.find("..") == std::string::npos;
}

} // namespace

void ExtractArchive(const std::filesystem::path& archive, const std::filesystem::path& folder)
{
    const std::vector<uint8_t> content = ReadFile(archive);
    uint32_t count = 0;
    Bytes list = FindList(content, count);
    for (uint32_t i = 0; i < count; ++i)
    {
        Entry entry = TakeEntry(list);
        std::ranges::replace(entry.name, '/', '\\'); // different programs write different ones
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_NAME), !IsBelow(entry.name));
        const std::filesystem::path target = folder / entry.name;
        if (entry.name.ends_with('\\'))
        {
            std::filesystem::create_directories(target);
            continue;
        }
        std::filesystem::create_directories(target.parent_path());
        const std::vector<uint8_t> unpacked = Unpack(FindPackedData(content, entry), entry);
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(unpacked.data()), static_cast<std::streamsize>(unpacked.size()));
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), !file.flush());
    }
}

} // namespace lc
