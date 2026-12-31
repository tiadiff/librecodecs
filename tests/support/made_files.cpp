#include "pch.h"

#include "support/made_files.h"

#include <shlwapi.h>
#include <zlib.h>

namespace lctest
{

using namespace std::string_literals;

wil::com_ptr<IStream> ToStream(const std::string& data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(stream);
    return stream;
}

std::string Pack(const std::string& data, int bits)
{
    std::string packed(data.size() + 100, '\0');
    z_stream stream{};
    THROW_HR_IF(E_FAIL, deflateInit2(&stream, 9, Z_DEFLATED, bits, 8, Z_DEFAULT_STRATEGY) != Z_OK);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(packed.data());
    stream.avail_out = static_cast<uInt>(packed.size());
    deflate(&stream, Z_FINISH);
    packed.resize(stream.total_out);
    deflateEnd(&stream);
    return packed;
}

static std::string MakePng(const std::vector<uint32_t>& colors, bool isSheer)
{
    std::string file = "\x89PNG\r\n\x1a\n";
    const auto add = [&](const std::string& content) {
        const auto length = static_cast<uint32_t>(content.size() - 4);
        const auto checksum = static_cast<uint32_t>(
            crc32(0, reinterpret_cast<const Bytef*>(content.data()), static_cast<uInt>(content.size())));
        file += Bytes(_byteswap_ulong(length)) + content + Bytes(_byteswap_ulong(checksum));
    };
    std::string row(1, '\0');
    for (const uint32_t color : colors)
    {
        row += {static_cast<char>(color >> 16), static_cast<char>(color >> 8), static_cast<char>(color)};
        row += isSheer ? std::string(1, static_cast<char>(color >> 24)) : "";
    }
    const auto width = static_cast<uint32_t>(colors.size());
    add("IHDR" + Bytes(_byteswap_ulong(width)) + Bytes(_byteswap_ulong(1)) +
        (isSheer ? "\x08\x06\0\0\0"s : "\x08\x02\0\0\0"s));
    add("IDAT" + Pack(row, MAX_WBITS));
    add("IEND");
    return file;
}

std::string MakePng(uint32_t color)
{
    return MakePng(std::vector{color}, false);
}

std::string MakePng(const std::vector<uint32_t>& colors)
{
    return MakePng(colors, false);
}

std::string MakeSheerPng(const std::vector<uint32_t>& colors)
{
    return MakePng(colors, true);
}

std::string EncodeBase64(const std::string& data)
{
    constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    for (size_t i = 0; i < data.size(); i += 3)
    {
        uint32_t bits = 0;
        for (size_t j = 0; j < 3; ++j)
        {
            bits = bits << 8 | (i + j < data.size() ? static_cast<uint8_t>(data[i + j]) : 0);
        }
        for (int shift = 18; shift >= 0; shift -= 6)
        {
            text += kLetters[bits >> shift & 63];
        }
    }
    return text;
}

std::string MakeArchive(const std::vector<ArchivedFile>& files, bool isLarge)
{
    std::string archive;
    std::string list;
    for (const auto& [name, content] : files)
    {
        const auto size = static_cast<uint32_t>(content.size());
        const auto place = static_cast<uint32_t>(archive.size());
        const std::string sizes = Bytes(isLarge ? UINT32_MAX : size) + Bytes(isLarge ? UINT32_MAX : size);
        const std::string more =
            isLarge ? "\1\0\x18\0"s + Bytes(uint64_t{size}) + Bytes(uint64_t{size}) + Bytes(uint64_t{place}) : "";
        const std::string lengths =
            Bytes(static_cast<uint16_t>(name.size())) + Bytes(static_cast<uint16_t>(more.size()));
        const std::string sum =
            Bytes(static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(content.data()), size)));
        archive += "PK\3\4\x14\0\0\0\0\0\0\0\0\0"s + sum + sizes + lengths + name + more + content;
        list += "PK\1\2\x14\0\x14\0\0\0\0\0\0\0\0\0"s + sum + sizes + lengths + std::string(10, '\0') +
                Bytes(isLarge ? UINT32_MAX : place) + name + more;
    }
    const auto place = static_cast<uint32_t>(archive.size());
    const auto length = static_cast<uint32_t>(list.size());
    archive += list;
    if (isLarge)
    {
        const uint64_t end = archive.size();
        archive += "PK\6\6"s + std::string(36, '\0') + Bytes(uint64_t{length}) + Bytes(uint64_t{place});
        archive += "PK\6\7\0\0\0\0"s + Bytes(end) + "\1\0\0\0"s;
    }
    const std::string count = Bytes(static_cast<uint16_t>(files.size()));
    return archive + "PK\5\6\0\0\0\0"s + count + count + Bytes(isLarge ? UINT32_MAX : length) +
           Bytes(isLarge ? UINT32_MAX : place) + "\0\0"s;
}

std::string MakeStorage(const std::vector<ArchivedFile>& files)
{
    wil::com_ptr<ILockBytes> bytes;
    wil::com_ptr<IStorage> storage;
    THROW_IF_FAILED(CreateILockBytesOnHGlobal(nullptr, TRUE, &bytes));
    constexpr DWORD kWay = STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE;
    THROW_IF_FAILED(StgCreateDocfileOnILockBytes(bytes.get(), kWay, 0, &storage));
    for (const ArchivedFile& file : files)
    {
        wil::com_ptr<IStream> stream;
        const std::wstring name(file.name.begin(), file.name.end());
        THROW_IF_FAILED(storage->CreateStream(name.c_str(), kWay, 0, 0, &stream));
        THROW_IF_FAILED(stream->Write(file.content.data(), static_cast<ULONG>(file.content.size()), nullptr));
    }
    THROW_IF_FAILED(storage->Commit(STGC_DEFAULT));
    storage.reset();
    STATSTG about{};
    THROW_IF_FAILED(bytes->Stat(&about, STATFLAG_NONAME));
    std::string content(static_cast<size_t>(about.cbSize.QuadPart), '\0');
    THROW_IF_FAILED(bytes->ReadAt({}, content.data(), static_cast<ULONG>(content.size()), nullptr));
    return content;
}

} // namespace lctest
