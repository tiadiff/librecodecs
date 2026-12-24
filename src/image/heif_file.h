#pragma once

// The structure of a HEIF file: the images in it, what they are made of, and what belongs to them. ISO/IEC 23008-12
// describes it, and the Alliance for Open Media what is different in AVIF. FFmpeg reads such files as well, but only as
// far as phones need it: it does not cut images, and does not know most of those that are made of others.

#include "common/input_stream.h"

#include <map>

namespace lc
{

// The name of a box, an item or a reference, as it is stored.
constexpr uint32_t HeifName(const char (&text)[5]) noexcept
{
    uint32_t name = 0;
    for (size_t i = 0; i < 4; ++i)
    {
        name = name << 8 | static_cast<uint8_t>(text[i]);
    }
    return name;
}

struct HeifBox
{
    uint32_t name = 0;
    std::span<const uint8_t> data; // without the header
};

// Reads what is in a box. Throws WINCODEC_ERR_BADIMAGE when there is less than expected.
class HeifBoxReader
{
public:
    explicit HeifBoxReader(std::span<const uint8_t> data) noexcept : m_data(data) {}

    std::span<const uint8_t> Rest() const noexcept { return m_data; }
    std::span<const uint8_t> Bytes(size_t size);
    // A number of up to eight bytes, the highest first. No bytes at all mean zero.
    uint64_t Number(size_t bytes);
    int32_t Signed32() { return static_cast<int32_t>(Number(4)); }
    // The next box in this one, or nothing at the end.
    std::optional<HeifBox> NextBox();

private:
    std::span<const uint8_t> m_data;
};

struct HeifItem
{
    uint32_t id = 0;
    uint32_t type = 0;
    std::vector<HeifBox> properties; // some are instructions, to be followed in this order

    // The first property with a name, or null.
    const HeifBox* Find(uint32_t name) const noexcept;

    struct Reference
    {
        uint32_t name = 0;
        uint32_t id = 0;
    };
    std::vector<Reference> targets; // the items it refers to
    std::vector<Reference> sources; // and those that refer to it

    struct Extent
    {
        uint64_t offset = 0;
        uint64_t length = 0; // 0: up to the end
    };
    std::vector<Extent> extents; // where the data is
    bool isInStructure = false;  // it is in there, and not somewhere else in the file
};

class HeifFile
{
public:
    // Reads the structure. A file without one has no items.
    explicit HeifFile(InputStream& input);

    HeifFile(const HeifFile&) = delete;
    HeifFile& operator=(const HeifFile&) = delete;

    // The image that is meant to be shown, or null.
    const HeifItem* Primary() const noexcept { return Find(m_primary); }

    // The items an item refers to, such as the tiles of a grid. Null stands for one that is missing.
    std::vector<const HeifItem*> TargetsOf(const HeifItem& item, uint32_t reference) const;
    // The items that refer to an item, such as the metadata of an image.
    std::vector<const HeifItem*> SourcesOf(const HeifItem& item, uint32_t reference) const;

    // What is stored for an item. There is less of it when the end of the file is missing.
    std::vector<uint8_t> ReadData(const HeifItem& item);

private:
    const HeifItem* Find(uint32_t id) const noexcept;
    void ReadStructure(int64_t position, int64_t size);
    void ReadPart(const HeifBox& box);
    void ReadItems(HeifBoxReader reader);
    void ReadLocations(HeifBoxReader reader);
    void ReadReferences(HeifBoxReader reader);
    void ReadProperties(HeifBoxReader reader);

    AVIOContext* m_file;
    int64_t m_size;
    std::vector<uint8_t> m_structure;
    std::span<const uint8_t> m_data; // of items, within the structure
    uint32_t m_primary = 0;
    std::map<uint32_t, HeifItem> m_items;
};

} // namespace lc
