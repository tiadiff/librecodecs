#include "pch.h"

#include "source/recording.h"

extern "C"
{
#include <libavutil/intreadwrite.h>
}

namespace lc
{
namespace
{

// The elements of a Matroska file begin with their name and their length, and both say themselves how long they are.
constexpr uint32_t kCluster = 0x1f43b675;
constexpr uint32_t kTime = 0xe7;
constexpr uint32_t kSimpleBlock = 0xa3;
constexpr uint32_t kBlockGroup = 0xa0;
constexpr uint32_t kBlock = 0xa1;
constexpr uint32_t kBlockDuration = 0x9b;
constexpr uint32_t kChecksum = 0xbf;
constexpr uint32_t kVoid = 0xec;

constexpr int64_t kUnknownLength = INT64_MAX;

class ElementReader
{
public:
    explicit ElementReader(std::span<const uint8_t> data) : m_data(data) {}

    struct Element
    {
        uint32_t name = 0;
        int64_t length = 0;            // of what is in it
        std::span<const uint8_t> data; // as much of it as there is
    };

    // Nothing at the end, or if this is no element.
    std::optional<Element> Next()
    {
        const auto name = Number(4, false);
        const auto length = name ? Number(8, true) : std::nullopt;
        if (!length)
        {
            return std::nullopt;
        }
        const auto available = static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(*length), m_data.size()));
        Element element{static_cast<uint32_t>(*name), *length, m_data.first(available)};
        m_data = m_data.subspan(element.name == kCluster || element.name == kBlockGroup ? 0 : available);
        return element;
    }

    size_t Left() const noexcept { return m_data.size(); }

private:
    // The first byte that is not zero says with its zeros how many follow. In a name they belong to the number.
    std::optional<int64_t> Number(int longest, bool isLength)
    {
        if (m_data.empty() || m_data[0] == 0)
        {
            return std::nullopt;
        }
        const int size = std::countl_zero(m_data[0]) + 1;
        if (size > longest || m_data.size() < static_cast<size_t>(size))
        {
            return std::nullopt;
        }
        uint64_t number = isLength ? m_data[0] & (0xffu >> size) : m_data[0];
        bool isAllOnes = number == (0xffu >> size);
        for (int i = 1; i < size; ++i)
        {
            number = number << 8 | m_data[i];
            isAllOnes = isAllOnes && m_data[i] == 0xff;
        }
        m_data = m_data.subspan(size);
        return isLength && isAllOnes ? kUnknownLength : static_cast<int64_t>(number);
    }

    std::span<const uint8_t> m_data;
};

int64_t ReadUnsigned(std::span<const uint8_t> data) noexcept
{
    uint64_t number = 0;
    for (const uint8_t byte : data.first(std::min<size_t>(data.size(), 8)))
    {
        number = number << 8 | byte;
    }
    return static_cast<int64_t>(std::min<uint64_t>(number, INT64_MAX / 2));
}

// The time at the beginning of a cluster. Nothing if this only looks like one.
std::optional<int64_t> ReadClusterTime(std::span<const uint8_t> data)
{
    ElementReader reader(data);
    const auto cluster = reader.Next();
    if (!cluster || cluster->name != kCluster)
    {
        return std::nullopt;
    }
    while (const auto element = reader.Next())
    {
        if (element->name == kTime && element->length >= 1 && element->length <= 8 &&
            element->data.size() == static_cast<size_t>(element->length))
        {
            return ReadUnsigned(element->data);
        }
        if (element->name != kChecksum && element->name != kVoid)
        {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

// Every block begins with the number of its stream, and its time after that of the cluster.
std::optional<int64_t> ReadBlockTime(std::span<const uint8_t> block)
{
    const size_t number = block.empty() ? 0 : static_cast<size_t>(std::countl_zero(block[0])) + 1;
    if (number == 0 || number > 8 || block.size() < number + 2)
    {
        return std::nullopt;
    }
    return static_cast<int16_t>(block[number] << 8 | block[number + 1]);
}

std::vector<uint8_t> Read(AVIOContext* file, int64_t place, size_t size)
{
    std::vector<uint8_t> data(size);
    const int count =
        avio_seek(file, place, SEEK_SET) == place ? avio_read(file, data.data(), static_cast<int>(size)) : 0;
    data.resize(static_cast<size_t>(std::max(count, 0)));
    return data;
}

} // namespace

bool HasFragments(const AVFormatContext& context)
{
    AVIOContext* file = context.pb;
    const PlaceKeeper keeper(file);
    const int64_t size = avio_size(file);
    constexpr int kMostBoxes = 32; // a few before the film, and one or two for every fragment
    int64_t place = 0;
    for (int i = 0; i < kMostBoxes && place + 8 <= size; ++i)
    {
        if (avio_seek(file, place, SEEK_SET) != place)
        {
            return false;
        }
        int64_t length = avio_rb32(file);
        const uint32_t name = avio_rl32(file);
        if (name == MKTAG('m', 'o', 'o', 'f'))
        {
            return true;
        }
        if (length == 1)
        {
            length = static_cast<int64_t>(std::min<uint64_t>(avio_rb64(file), INT64_MAX / 2));
        }
        if (length < 8)
        {
            return false; // it takes the rest of the file
        }
        place += length;
    }
    return false;
}

bool WasLive(const AVFormatContext& context)
{
    constexpr uint8_t kProperties[] = {0xa1, 0xdc, 0xab, 0x8c, 0x47, 0xa9, 0xcf, 0x11,
                                       0x8e, 0xe4, 0x00, 0xc0, 0x0c, 0x20, 0x53, 0x65};
    constexpr size_t kSearched = 64 * 1024;
    constexpr size_t kCount = 56; // of packets, after the identifier, three sizes and a date
    constexpr size_t kFlags = 88;
    constexpr uint8_t kBroadcast = 1;
    if (std::string_view(context.iformat->name) != "asf")
    {
        return false;
    }
    const PlaceKeeper keeper(context.pb);
    const std::vector<uint8_t> header = Read(context.pb, 0, kSearched);
    const std::span<const uint8_t> properties(std::ranges::search(header, kProperties).begin(), header.end());
    return properties.size() > kFlags &&
           ((properties[kFlags] & kBroadcast) != 0 || AV_RL64(properties.data() + kCount) == 0);
}

std::optional<ClusterFinder> ClusterFinder::Create(const AVFormatContext& context, bool isLengthDoubtful)
{
    const bool isMatroska = std::string_view(context.iformat->name).starts_with("matroska");
    if (!isMatroska || (context.duration != AV_NOPTS_VALUE && !isLengthDoubtful))
    {
        return std::nullopt;
    }
    const PlaceKeeper keeper(context.pb);
    ClusterFinder finder(context.pb);
    constexpr int64_t kLongestHeader = 16 * 1024 * 1024; // there may be fonts and a cover
    const auto first = finder.FindNext(0, std::min(finder.m_size, kLongestHeader));
    if (!first)
    {
        return std::nullopt;
    }
    finder.m_first = finder.m_last = *first;
    // The last one is not far from the end, but how far depends on the film.
    constexpr int64_t kNearest = 1024 * 1024;
    constexpr int64_t kFarthest = 256 * 1024 * 1024;
    for (int64_t distance = kNearest; distance <= kFarthest; distance *= 4)
    {
        const int64_t begin = std::max(finder.m_size - distance, first->place);
        int64_t place = begin;
        while (const auto next = finder.FindNext(place, finder.m_size))
        {
            finder.m_last = *next;
            place = next->place + 4;
        }
        if (place > begin || begin == first->place)
        {
            break;
        }
    }
    finder.m_end = finder.ReadSpan(finder.m_last, kFarthest).end;
    return finder.m_end > 0 ? std::optional(finder) : std::nullopt;
}

std::optional<ClusterFinder::Cluster> ClusterFinder::FindNext(int64_t begin, int64_t end) const
{
    constexpr std::array<uint8_t, 4> kName{0x1f, 0x43, 0xb6, 0x75};
    constexpr size_t kStep = 256 * 1024;
    constexpr size_t kNeeded = 64; // to read the time
    for (int64_t place = begin; place < end; place += kStep)
    {
        const std::vector<uint8_t> data = Read(m_file, place, kStep + kNeeded);
        const size_t searched =
            std::min<size_t>(data.size(), static_cast<size_t>(std::min<int64_t>(kStep, end - place)));
        auto from = data.begin();
        for (;;)
        {
            const auto found = std::ranges::search(from, data.end(), kName.begin(), kName.end()).begin();
            const auto offset = static_cast<size_t>(found - data.begin());
            if (offset >= searched)
            {
                break;
            }
            if (const auto time = ReadClusterTime(std::span(data).subspan(offset)))
            {
                return Cluster{place + static_cast<int64_t>(offset), *time};
            }
            from = found + 1;
        }
        if (data.size() < kStep)
        {
            break;
        }
    }
    return std::nullopt;
}

ClusterFinder::Span ClusterFinder::ReadSpan(const Cluster& cluster, int64_t longest) const
{
    const std::vector<uint8_t> data =
        Read(m_file, cluster.place, static_cast<size_t>(std::min(m_size - cluster.place, longest)));
    ElementReader reader(data);
    Span span{cluster.time, cluster.time};
    std::optional<int64_t> time;
    while (const auto element = reader.Next())
    {
        if (element->name == kSimpleBlock || element->name == kBlock)
        {
            time = ReadBlockTime(element->data);
            span.begin = std::min(span.begin, cluster.time + time.value_or(0));
            span.end = std::max(span.end, cluster.time + time.value_or(0));
        }
        else if (element->name == kBlockDuration && time)
        {
            constexpr int64_t kLongestFrame = 10'000;
            span.end = std::max(span.end, cluster.time + *time + std::min(ReadUnsigned(element->data), kLongestFrame));
        }
    }
    return span;
}

ClusterFinder::Cluster ClusterFinder::Find(int64_t time) const
{
    // Its first frames may come a little before the time that it has itself.
    constexpr int64_t kBeginning = 256 * 1024;
    const PlaceKeeper keeper(m_file);
    const Cluster cluster = FindLastBefore(time);
    return {cluster.place, ReadSpan(cluster, kBeginning).begin};
}

ClusterFinder::Cluster ClusterFinder::FindLastBefore(int64_t time) const
{
    if (time <= m_first.time)
    {
        return m_first;
    }
    if (time >= m_last.time)
    {
        return m_last;
    }
    // The one that is looked for is the lower one, or between both.
    Cluster lower = m_first;
    int64_t upper = m_last.place;
    constexpr int64_t kNear = 1024 * 1024;
    while (upper - lower.place > kNear)
    {
        const int64_t middle = lower.place + (upper - lower.place) / 2;
        const auto next = FindNext(middle, upper);
        if (next && next->time <= time)
        {
            lower = *next;
        }
        else
        {
            upper = middle;
        }
    }
    while (const auto next = FindNext(lower.place + 4, m_last.place + 4))
    {
        if (next->time > time)
        {
            break;
        }
        lower = *next;
    }
    return lower;
}

} // namespace lc
