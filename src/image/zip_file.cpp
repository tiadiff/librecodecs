#include "pch.h"

#include "image/zip_file.h"
#include "common/input_stream.h"

extern "C"
{
#include <libavutil/avstring.h>
#include <libavutil/intreadwrite.h>
}
#include <shlwapi.h>
#include <wincodec.h>
#include <zlib.h>
#include <zstd.h>

namespace lc
{
namespace
{

// What does not fit into 32 bits is in a list behind the name, but only that.
void ReadLargeNumbers(std::span<const uint8_t> list, std::initializer_list<int64_t*> numbers) noexcept
{
    constexpr uint16_t kLarge = 1;
    while (list.size() >= 4)
    {
        const size_t length = std::min<size_t>(AV_RL16(list.data() + 2), list.size() - 4);
        if (AV_RL16(list.data()) == kLarge)
        {
            size_t place = 4;
            for (int64_t* const number : numbers)
            {
                if (*number == UINT32_MAX && place + 8 <= 4 + length)
                {
                    *number = static_cast<int64_t>(AV_RL64(list.data() + place));
                    place += 8;
                }
            }
            return;
        }
        list = list.subspan(4 + length);
    }
}

} // namespace

// The list of what is in an archive is at its end.
ZipFile::ZipFile(AVIOContext* file) : m_file(file)
{
    constexpr int64_t kEndSize = 22;
    constexpr int64_t kLongestRemark = 65535;
    constexpr int64_t kLongestList = 16 * 1024 * 1024;
    constexpr std::string_view kEndName("PK\5\6", 4);
    const int64_t size = avio_size(file);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size < kEndSize);
    const int64_t tail = std::min(size, kEndSize + kLongestRemark);
    const std::vector<uint8_t> rest = ReadAt(size - tail, tail);
    const auto end = std::ranges::find_end(rest, kEndName);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, rest.end() - end.begin() < kEndSize);
    int64_t place = AV_RL32(&end.begin()[16]);
    int64_t length = AV_RL32(&end.begin()[12]);
    FindList(std::span(rest.begin(), end.begin()), place, length);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length < 0 || length > kLongestList);
    const std::vector<uint8_t> list = ReadAt(place, length);

    constexpr size_t kHeader = 46;
    for (std::span<const uint8_t> left(list); left.size() >= kHeader;)
    {
        const uint8_t* const header = left.data();
        const size_t nameLength = AV_RL16(header + 28);
        const size_t moreLength = AV_RL16(header + 30);
        const size_t whole = kHeader + nameLength + moreLength + AV_RL16(header + 32);
        if (AV_RL32(header) != MKTAG('P', 'K', 1, 2) || whole > left.size())
        {
            break;
        }
        Entry entry{
            .name = std::string(reinterpret_cast<const char*>(header) + kHeader, nameLength),
            .method = AV_RL16(header + 10),
            .packedSize = AV_RL32(header + 20),
            .size = AV_RL32(header + 24),
            .place = AV_RL32(header + 42),
            .date = AV_RL16(header + 14),
            .time = AV_RL16(header + 12),
        };
        ReadLargeNumbers(left.subspan(kHeader + nameLength, moreLength),
                         {&entry.size, &entry.packedSize, &entry.place});
        std::ranges::replace(entry.name, '\\', '/'); // Some programs write them as Windows does.
        m_entries.push_back(std::move(entry));
        left = left.subspan(whole);
    }
}

// Large archives, and those of some programs, have a second end in front of the first one, with longer numbers.
void ZipFile::FindList(std::span<const uint8_t> end, int64_t& place, int64_t& length) const
{
    constexpr size_t kPointer = 20;
    constexpr int64_t kLargeEnd = 56;
    if ((place != UINT32_MAX && length != UINT32_MAX) || end.size() < kPointer ||
        AV_RL32(&end[end.size() - kPointer]) != MKTAG('P', 'K', 6, 7))
    {
        return;
    }
    const std::vector<uint8_t> large = ReadAt(static_cast<int64_t>(AV_RL64(&end[end.size() - 12])), kLargeEnd);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, AV_RL32(large.data()) != MKTAG('P', 'K', 6, 6));
    length = static_cast<int64_t>(AV_RL64(&large[40]));
    place = static_cast<int64_t>(AV_RL64(&large[48]));
}

const ZipFile::Entry* ZipFile::Find(std::string_view name) const noexcept
{
    const auto found = std::ranges::find_if(m_entries, [&](const Entry& entry) {
        return entry.name.size() == name.size() && av_strncasecmp(entry.name.c_str(), name.data(), name.size()) == 0;
    });
    return found != m_entries.end() ? &*found : nullptr;
}

const ZipFile::Entry* ZipFile::FindBelow(std::string_view name) const noexcept
{
    const auto found = std::ranges::find_if(m_entries, [&](const Entry& entry) {
        return entry.name.size() > name.size() && entry.name.ends_with(name) &&
               entry.name[entry.name.size() - name.size() - 1] == '/';
    });
    return found != m_entries.end() ? &*found : nullptr;
}

std::vector<uint8_t> ZipFile::Extract(const Entry& entry) const
{
    constexpr int kStored = 0;
    constexpr int kDeflated = 8;
    constexpr int kZstandard = 93; // the newest versions of Fusion
    constexpr int64_t kHeader = 30;
    constexpr int64_t kLargest = 1024 * 1024 * 1024;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, entry.size < 0 || entry.size > kLargest);
    const std::vector<uint8_t> header = ReadAt(entry.place, kHeader);
    const int64_t begin = entry.place + kHeader + AV_RL16(header.data() + 26) + AV_RL16(header.data() + 28);
    std::vector<uint8_t> packed = ReadAt(begin, entry.packedSize);
    if (entry.method == kStored)
    {
        return packed;
    }
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, entry.method != kDeflated && entry.method != kZstandard);
    std::vector<uint8_t> data(static_cast<size_t>(entry.size));
    if (entry.method == kZstandard)
    {
        const size_t length = ZSTD_decompress(data.data(), data.size(), packed.data(), packed.size());
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, ZSTD_isError(length) || length != data.size());
        return data;
    }
    z_stream stream{};
    THROW_HR_IF(E_OUTOFMEMORY, inflateInit2(&stream, -MAX_WBITS) != Z_OK);
    const auto end = wil::scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = packed.data();
    stream.avail_in = static_cast<uInt>(packed.size());
    stream.next_out = data.data();
    stream.avail_out = static_cast<uInt>(data.size());
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, inflate(&stream, Z_FINISH) != Z_STREAM_END);
    return data;
}

InnerZipFile::InnerZipFile(std::span<const uint8_t> data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    m_input = InputStream::Create(stream.get());
    m_file = std::make_unique<ZipFile>(m_input->Context());
}

InnerZipFile::~InnerZipFile() = default;

std::vector<uint8_t> ZipFile::ReadAt(int64_t place, int64_t size) const
{
    const int64_t whole = avio_size(m_file);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                place < 0 || size < 0 || place > whole || size > whole - place || size > INT_MAX);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_seek(m_file, place, SEEK_SET) < 0 ||
                                           avio_read(m_file, data.data(), static_cast<int>(size)) != size);
    return data;
}

} // namespace lc
