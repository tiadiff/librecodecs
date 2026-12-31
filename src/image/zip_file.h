#pragma once

// Reads archives. Many programs put everything they store into one, together with a finished picture of it.

#include "common/ffmpeg.h"

namespace lc
{

class InputStream;

class ZipFile
{
public:
    struct Entry
    {
        std::string name;
        int method = 0;
        int64_t packedSize = 0;
        int64_t size = 0;
        int64_t place = 0; // of its header
        uint16_t date = 0; // in the way of MS-DOS, which begins with 1980
        uint16_t time = 0;
    };

    // The context has to stay as long as this is used. Throws when it is no archive.
    explicit ZipFile(AVIOContext* file);

    const std::vector<Entry>& Entries() const noexcept { return m_entries; }
    // Null if there is none. Small and capital letters are the same.
    const Entry* Find(std::string_view name) const noexcept;
    // The same, wherever its folder is.
    const Entry* FindBelow(std::string_view name) const noexcept;
    std::vector<uint8_t> Extract(const Entry& entry) const;

private:
    void FindList(std::span<const uint8_t> end, int64_t& place, int64_t& length) const;
    std::vector<uint8_t> ReadAt(int64_t place, int64_t size) const;

    AVIOContext* const m_file;
    std::vector<Entry> m_entries;
};

// An archive that somebody has taken out of another file
class InnerZipFile
{
public:
    explicit InnerZipFile(std::span<const uint8_t> data);
    ~InnerZipFile();

    const ZipFile& operator*() const noexcept { return *m_file; }

private:
    std::unique_ptr<InputStream> m_input;
    std::unique_ptr<ZipFile> m_file;
};

} // namespace lc
