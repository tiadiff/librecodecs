#pragma once

// The structure of TIFF files: directories with the properties of pictures. Most raw photos are such files as well, and
// so is the metadata of all others.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace lc
{

struct TiffEntry
{
    uint16_t tag = 0;
    uint16_t type = 0;
    uint32_t count = 0;
    std::array<uint8_t, 4> field{}; // the value, or where it is when it is longer
};

struct TiffDirectory
{
    std::vector<TiffEntry> entries;
    uint32_t next = 0; // where another one is, or 0

    // Null when there is no such property.
    const TiffEntry* Find(uint16_t tag) const noexcept;
};

struct TiffValue
{
    uint16_t tag = 0;
    uint16_t type = 0;
    uint32_t count = 0;
    std::vector<uint8_t> bytes;
};

class TiffFile
{
public:
    // Fills a buffer with what is at a place of the file, and throws when that is not there.
    using ReadFunction = std::function<void(uint32_t place, std::span<uint8_t> target)>;

    // Throws WINCODEC_ERR_BADIMAGE when there is no byte order. The number that follows is not looked at, because some
    // cameras have one of their own.
    explicit TiffFile(ReadFunction read);
    // For a file that is in memory, and stays there.
    explicit TiffFile(std::span<const uint8_t> data);

    bool IsLittleEndian() const noexcept { return m_isLittleEndian; }
    uint32_t FirstDirectory() const noexcept { return m_first; }
    TiffDirectory ReadDirectory(uint32_t place) const;

    uint32_t PlaceOf(const TiffEntry& entry) const noexcept { return static_cast<uint32_t>(Decode(entry.field)); }
    // A value as it is stored. Throws when it is unreasonably long.
    std::vector<uint8_t> ReadBytes(const TiffEntry& entry) const;
    // The numbers of a property, whatever their type is. There are none when it is missing.
    std::vector<double> ReadNumbers(const TiffDirectory& directory, uint16_t tag) const;
    std::optional<double> ReadNumber(const TiffDirectory& directory, uint16_t tag) const;
    // The same as whole numbers. What is too low or too high becomes the lowest or the highest one that fits.
    std::vector<uint32_t> ReadWholeNumbers(const TiffDirectory& directory, uint16_t tag) const;
    int ReadWholeNumber(const TiffDirectory& directory, uint16_t tag, int otherwise = 0) const;
    // The entries as they are stored. What cannot be read is left out.
    std::vector<TiffValue> ReadValues(std::span<const TiffEntry> entries) const;

private:
    uint64_t Decode(std::span<const uint8_t> bytes) const noexcept;
    double ToNumber(uint16_t type, std::span<const uint8_t> bytes) const noexcept;

    ReadFunction m_read;
    bool m_isLittleEndian = true;
    uint32_t m_first = 0;
};

// Makes a small file of what is worth keeping from others.
class TiffWriter
{
public:
    explicit TiffWriter(bool isLittleEndian);

    static TiffValue Text(uint16_t tag, std::string_view text);
    TiffValue Short(uint16_t tag, uint16_t value) const;
    // Points to a directory that has been added before.
    TiffValue Link(uint16_t tag, uint32_t place) const;

    // Returns where the directory is. The values have to be in the byte order of this file.
    uint32_t AddDirectory(std::vector<TiffValue> values);

    std::vector<uint8_t> Finish(uint32_t firstDirectory);

private:
    void Append(uint64_t number, size_t size);
    void Store(size_t place, uint64_t number, size_t size) noexcept;

    const bool m_isLittleEndian;
    std::vector<uint8_t> m_data;
};

} // namespace lc
