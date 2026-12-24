#include "pch.h"

#include "image/heif_file.h"

#include <wincodec.h>

namespace lc
{
namespace
{

// The structure of a photo with 200 megapixels has 40 KiB.
constexpr int64_t kLargestStructure = 8 * 1024 * 1024;

// Every tile of the largest grid has one. Damaged files could ask for any number without using a byte.
constexpr size_t kMostExtents = 256 * 1024;

// The small version of a photo, its metadata, and what phones know about its parts. They are searched for every tile.
constexpr size_t kMostSources = 64;

} // namespace

std::span<const uint8_t> HeifBoxReader::Bytes(size_t size)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size > m_data.size());
    const auto bytes = m_data.first(size);
    m_data = m_data.subspan(size);
    return bytes;
}

uint64_t HeifBoxReader::Number(size_t bytes)
{
    uint64_t number = 0;
    for (const uint8_t byte : Bytes(bytes))
    {
        number = number << 8 | byte;
    }
    return number;
}

std::optional<HeifBox> HeifBoxReader::NextBox()
{
    constexpr size_t kHeaderSize = 8;
    if (m_data.size() < kHeaderSize)
    {
        return std::nullopt;
    }
    const size_t available = m_data.size();
    uint64_t size = Number(4);
    HeifBox box{.name = static_cast<uint32_t>(Number(4))};
    if (size == 1)
    {
        size = Number(8);
    }
    else if (size == 0)
    {
        size = available;
    }
    const size_t headerSize = available - m_data.size();
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size < headerSize || size > available);
    box.data = Bytes(static_cast<size_t>(size) - headerSize);
    return box;
}

const HeifBox* HeifItem::Find(uint32_t name) const noexcept
{
    const auto found = std::ranges::find(properties, name, &HeifBox::name);
    return found != properties.end() ? &*found : nullptr;
}

HeifFile::HeifFile(InputStream& input) : m_file(input.Context()), m_size(avio_size(m_file))
{
    int64_t position = 0;
    uint8_t header[16];
    while (avio_seek(m_file, position, SEEK_SET) >= 0 && avio_read(m_file, header, 8) == 8)
    {
        HeifBoxReader reader(header);
        int64_t headerSize = 8;
        auto size = static_cast<int64_t>(reader.Number(4));
        const auto name = static_cast<uint32_t>(reader.Number(4));
        if (size == 1 && avio_read(m_file, header + 8, 8) == 8)
        {
            headerSize = 16;
            size = static_cast<int64_t>(reader.Number(8));
        }
        else if (size == 0)
        {
            size = m_size - position;
        }
        if (size < headerSize)
        {
            break;
        }
        if (name == HeifName("meta"))
        {
            ReadStructure(position + headerSize, std::min(size, m_size - position) - headerSize);
            break;
        }
        if (size > m_size - position)
        {
            break;
        }
        position += size;
    }
}

void HeifFile::ReadStructure(int64_t position, int64_t size)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size <= 0 || size > kLargestStructure);
    m_structure.resize(static_cast<size_t>(size));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_seek(m_file, position, SEEK_SET) < 0);
    const int read = avio_read(m_file, m_structure.data(), static_cast<int>(size));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, read <= 0);
    m_structure.resize(static_cast<size_t>(read));

    HeifBoxReader reader(m_structure);
    reader.Number(4); // version and flags
    while (const auto box = reader.NextBox())
    {
        try
        {
            ReadPart(*box);
        }
        CATCH_LOG(); // the other parts may be enough
    }
}

void HeifFile::ReadPart(const HeifBox& box)
{
    HeifBoxReader content(box.data);
    switch (box.name)
    {
    case HeifName("pitm"):
    {
        const uint64_t version = content.Number(4) >> 24;
        m_primary = static_cast<uint32_t>(content.Number(version == 0 ? 2 : 4));
        break;
    }
    case HeifName("iinf"):
        ReadItems(content);
        break;
    case HeifName("iloc"):
        ReadLocations(content);
        break;
    case HeifName("iref"):
        ReadReferences(content);
        break;
    case HeifName("iprp"):
        ReadProperties(content);
        break;
    case HeifName("idat"):
        m_data = box.data;
        break;
    default:
        break;
    }
}

void HeifFile::ReadItems(HeifBoxReader reader)
{
    const uint64_t version = reader.Number(4) >> 24;
    reader.Number(version == 0 ? 2 : 4); // how many there are
    while (const auto box = reader.NextBox())
    {
        HeifBoxReader content(box->data);
        const uint64_t entryVersion = content.Number(4) >> 24;
        if (box->name != HeifName("infe") || entryVersion < 2) // the older ones do not describe images
        {
            continue;
        }
        const auto id = static_cast<uint32_t>(content.Number(entryVersion == 2 ? 2 : 4));
        content.Number(2); // how it is protected
        HeifItem& item = m_items[id];
        item.id = id;
        item.type = static_cast<uint32_t>(content.Number(4));
    }
}

void HeifFile::ReadLocations(HeifBoxReader reader)
{
    const uint64_t version = reader.Number(4) >> 24;
    const uint64_t sizes = reader.Number(2); // of the numbers that follow, in bytes
    const size_t offsetSize = sizes >> 12 & 15;
    const size_t lengthSize = sizes >> 8 & 15;
    const size_t baseSize = sizes >> 4 & 15;
    const size_t indexSize = version == 0 ? 0 : sizes & 15;
    const size_t idSize = version < 2 ? 2 : 4;
    size_t extentsLeft = kMostExtents;
    for (uint64_t count = reader.Number(idSize); count > 0; --count)
    {
        HeifItem& item = m_items[static_cast<uint32_t>(reader.Number(idSize))];
        const uint64_t method = version == 0 ? 0 : reader.Number(2) & 15;
        reader.Number(2); // whether it is in another file
        const uint64_t base = reader.Number(baseSize);
        const auto extents = static_cast<size_t>(reader.Number(2));
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, extents > extentsLeft);
        extentsLeft -= extents;
        item.isInStructure = method == 1;
        item.extents.clear();
        for (size_t i = 0; i < extents; ++i)
        {
            reader.Number(indexSize);
            const uint64_t offset = base + reader.Number(offsetSize);
            const uint64_t length = reader.Number(lengthSize);
            if (method <= 1) // otherwise it is a part of another item, which nobody uses
            {
                item.extents.push_back({offset, length});
            }
        }
    }
}

void HeifFile::ReadReferences(HeifBoxReader reader)
{
    const size_t idSize = reader.Number(4) >> 24 == 0 ? 2 : 4;
    while (const auto box = reader.NextBox())
    {
        HeifBoxReader content(box->data);
        const auto source = static_cast<uint32_t>(content.Number(idSize));
        for (uint64_t count = content.Number(2); count > 0; --count)
        {
            const auto target = static_cast<uint32_t>(content.Number(idSize));
            m_items[source].targets.push_back({box->name, target});
            if (std::vector<HeifItem::Reference>& sources = m_items[target].sources; sources.size() < kMostSources)
            {
                sources.push_back({box->name, source});
            }
        }
    }
}

void HeifFile::ReadProperties(HeifBoxReader reader)
{
    std::vector<HeifBox> properties;
    while (const auto box = reader.NextBox())
    {
        HeifBoxReader content(box->data);
        if (box->name == HeifName("ipco"))
        {
            while (const auto property = content.NextBox())
            {
                properties.push_back(*property);
            }
        }
        else if (box->name == HeifName("ipma"))
        {
            const uint64_t header = content.Number(4);
            const size_t idSize = header >> 24 == 0 ? 2 : 4;
            const size_t indexSize = (header & 1) == 0 ? 1 : 2;
            for (uint64_t count = content.Number(4); count > 0; --count)
            {
                HeifItem& item = m_items[static_cast<uint32_t>(content.Number(idSize))];
                for (uint64_t number = content.Number(1); number > 0; --number)
                {
                    // They are counted from one, and the highest bit says that this one must be understood.
                    const uint64_t index = content.Number(indexSize) & (indexSize == 1 ? 0x7f : 0x7fff);
                    if (index > 0 && index <= properties.size())
                    {
                        item.properties.push_back(properties[static_cast<size_t>(index) - 1]);
                    }
                }
            }
        }
    }
}

const HeifItem* HeifFile::Find(uint32_t id) const noexcept
{
    const auto found = m_items.find(id);
    return found != m_items.end() && found->second.type != 0 ? &found->second : nullptr;
}

std::vector<const HeifItem*> HeifFile::TargetsOf(const HeifItem& item, uint32_t reference) const
{
    std::vector<const HeifItem*> items;
    for (const auto& [name, id] : item.targets)
    {
        if (name == reference)
        {
            items.push_back(Find(id));
        }
    }
    return items;
}

std::vector<const HeifItem*> HeifFile::SourcesOf(const HeifItem& item, uint32_t reference) const
{
    std::vector<const HeifItem*> items;
    for (const auto& [name, id] : item.sources)
    {
        const HeifItem* source = Find(id);
        if (source && name == reference)
        {
            items.push_back(source);
        }
    }
    return items;
}

std::vector<uint8_t> HeifFile::ReadData(const HeifItem& item)
{
    const uint64_t available = item.isInStructure ? m_data.size() : static_cast<uint64_t>(std::max<int64_t>(m_size, 0));
    std::vector<uint8_t> data;
    for (const HeifItem::Extent& extent : item.extents)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, extent.offset >= available);
        const uint64_t rest = available - extent.offset;
        const auto length = static_cast<size_t>(extent.length == 0 ? rest : std::min(extent.length, rest));
        // Nothing is used twice, so this cannot be more than there is.
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, length > available - data.size() || length > INT_MAX);
        if (item.isInStructure)
        {
            const auto part = m_data.subspan(static_cast<size_t>(extent.offset), length);
            data.insert(data.end(), part.begin(), part.end());
            continue;
        }
        const size_t before = data.size();
        data.resize(before + length);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, avio_seek(m_file, static_cast<int64_t>(extent.offset), SEEK_SET) < 0);
        const int read = avio_read(m_file, data.data() + before, static_cast<int>(length));
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, read <= 0);
        data.resize(before + static_cast<size_t>(read));
    }
    return data;
}

} // namespace lc
