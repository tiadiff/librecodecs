#include "pch.h"

#include "source/program_map.h"
#include "codecs/codec_table.h"

extern "C"
{
#include <libavutil/crc.h>
}

#include <set>

namespace lc
{
namespace
{

constexpr size_t kPacketSize = PacketLayout::kSize;

using Packet = std::span<const uint8_t, kPacketSize>;

int Number13(uint8_t high, uint8_t low) noexcept
{
    return (high & 0x1f) << 8 | low;
}

size_t Number12(uint8_t high, uint8_t low) noexcept
{
    return static_cast<size_t>((high & 0x0f) << 8 | low);
}

bool IsPictures(uint8_t type) noexcept
{
    // MPEG-1, MPEG-2, MPEG-4, H.264, HEVC, VVC, AVS, Dirac and VC-1
    constexpr uint8_t kTypes[] = {0x01, 0x02, 0x10, 0x1b, 0x24, 0x33, 0x42, 0xd1, 0xea};
    return std::ranges::find(kTypes, type) != std::end(kTypes);
}

// Collects the tables that say which streams there are. One lists the programs, and each of these has one of its own.
// A table is spread over packets with the same number, and repeated several times in a second.
class ProgramMap
{
public:
    std::map<int, Announcement> streams;
    TableChanges changes;

    void Read(Packet packet, int64_t place)
    {
        m_place = place;
        const auto table = m_tables.find(StreamOf(packet));
        const bool hasPayload = (packet[3] & 0x10) != 0;
        if (table == m_tables.end() || !hasPayload)
        {
            return;
        }
        const bool hasExtraFields = (packet[3] & 0x20) != 0;
        const size_t start = hasExtraFields ? size_t{5} + packet[4] : 4;
        if (start >= kPacketSize)
        {
            return;
        }
        std::span<const uint8_t> content = packet.subspan(start);
        std::vector<uint8_t>& data = table->second;
        const auto add = [&](std::span<const uint8_t> part) {
            data.insert(data.end(), part.begin(), part.end());
            ReadTables(data, table->first);
        };
        const bool isBeginning = (packet[1] & 0x40) != 0;
        if (isBeginning)
        {
            // The first byte says how much of the one before is still to come.
            const size_t rest = std::min<size_t>(content[0], content.size() - 1);
            if (!data.empty())
            {
                add(content.subspan(1, rest));
            }
            data.clear();
            content = content.subspan(1 + rest);
        }
        if (isBeginning || !data.empty())
        {
            add(content);
        }
    }

private:
    static constexpr int kListOfPrograms = 0;
    static constexpr size_t kHeaderSize = 8;
    static constexpr size_t kChecksumSize = 4;

    // There may be several, one after the other, and others that do not matter here.
    void ReadTables(std::vector<uint8_t>& data, int number)
    {
        constexpr uint8_t kFilling = 0xff;
        const bool isListOfPrograms = number == kListOfPrograms;
        while (!data.empty() && data[0] != kFilling)
        {
            const size_t size = data.size() >= 3 ? 3 + Number12(data[1], data[2]) : SIZE_MAX;
            if (data.size() < size)
            {
                return; // the rest is in the next packet
            }
            const std::span<const uint8_t> table(data.data(), size);
            const bool isIntact = av_crc(av_crc_get_table(AV_CRC_32_IEEE), UINT32_MAX, table.data(), size) == 0;
            const bool isWanted = table[0] == (isListOfPrograms ? 0 : 2);
            if (isIntact && isWanted && size >= kHeaderSize + kChecksumSize)
            {
                const bool isValidYet = (table[5] & 1) != 0;
                const auto content = table.first(size - kChecksumSize);
                if (isValidYet)
                {
                    isListOfPrograms ? ReadPrograms(content) : ReadStreams(content, number);
                }
            }
            data.erase(data.begin(), data.begin() + static_cast<ptrdiff_t>(size));
        }
        data.clear();
    }

    void ReadPrograms(std::span<const uint8_t> table)
    {
        std::set<int> programs;
        for (size_t i = kHeaderSize; i + 4 <= table.size(); i += 4)
        {
            const int program = table[i] << 8 | table[i + 1];
            if (program != 0) // that would be the table of the network
            {
                m_tables.try_emplace(Number13(table[i + 2], table[i + 3]));
                programs.insert(program);
            }
        }
        const bool isComplete = table[6] == 0 && table[7] == 0; // it can have several parts
        if (!isComplete || programs.empty())
        {
            return;
        }
        if (m_programs.empty())
        {
            m_programs = std::move(programs);
            return;
        }
        const auto isKnown = [&](int program) { return m_programs.contains(program); };
        changes.hasOtherPrograms = changes.hasOtherPrograms || std::ranges::none_of(programs, isKnown);
    }

    void ReadStreams(std::span<const uint8_t> table, int number)
    {
        constexpr size_t kEntrySize = 5;
        size_t i = kHeaderSize + 4;
        if (table.size() < i)
        {
            return;
        }
        i += Number12(table[i - 2], table[i - 1]); // what is said about the whole program
        bool hasPictures = false;
        while (i + kEntrySize <= table.size())
        {
            hasPictures = hasPictures || IsPictures(table[i]);
            const auto rest = table.subspan(i + kEntrySize);
            const size_t size = std::min(Number12(table[i + 3], table[i + 4]), rest.size());
            streams.try_emplace(Number13(table[i + 1], table[i + 2]),
                                Announcement{.type = table[i], .isDolby = HasDolbyDescriptor(rest.first(size))});
            i += kEntrySize + size;
        }
        const bool hadPictures = m_hasPictures.try_emplace(number, hasPictures).first->second;
        if (hasPictures && !hadPictures && changes.pictures == 0)
        {
            changes.pictures = m_place;
        }
    }

    // Each begins with its kind and its size. Those for Dolby Digital are different in Europe, where there is one more
    // for Dolby Digital Plus, and in America.
    static bool HasDolbyDescriptor(std::span<const uint8_t> descriptors) noexcept
    {
        constexpr uint8_t kDolby[] = {0x6a, 0x7a, 0x81};
        for (size_t i = 0; i + 2 <= descriptors.size(); i += size_t{2} + descriptors[i + 1])
        {
            if (std::ranges::find(kDolby, descriptors[i]) != std::end(kDolby))
            {
                return true;
            }
        }
        return false;
    }

    std::map<int, std::vector<uint8_t>> m_tables{{kListOfPrograms, {}}}; // by the numbers of their packets
    std::set<int> m_programs;                                            // in the first list
    std::map<int, bool> m_hasPictures;                                   // what the first table said
    int64_t m_place = 0;                                                 // of the packet that is being read
};

// Reads the tables from the beginning of a broadcast on. The place in the file stays as it is.
template <typename Predicate>
ProgramMap ReadTables(const AVFormatContext& context, size_t limit, Predicate isEnough)
{
    ProgramMap map;
    const int64_t place = avio_tell(context.pb);
    if (avio_seek(context.pb, 0, SEEK_SET) < 0)
    {
        return map;
    }
    constexpr int kStep = 64 * 1024;
    std::vector<uint8_t> data;
    std::optional<PacketLayout> layout;
    size_t next = 0;
    while (!isEnough(map) && data.size() < limit)
    {
        const size_t size = data.size();
        data.resize(size + kStep);
        const int count = avio_read(context.pb, data.data() + size, kStep);
        data.resize(size + static_cast<size_t>(std::max(count, 0)));
        if (count <= 0)
        {
            break;
        }
        if (!layout)
        {
            layout = FindPackets(data);
            if (!layout)
            {
                break;
            }
            next = layout->first;
        }
        for (; next + kPacketSize <= data.size(); next += layout->distance)
        {
            map.Read(Packet(data.data() + next, kPacketSize), static_cast<int64_t>(next));
        }
    }
    avio_seek(context.pb, place, SEEK_SET);
    return map;
}

} // namespace

const AVProgram* FindProgram(const AVFormatContext& context) noexcept
{
    const AVProgram* onlySound = nullptr;
    if (context.nb_programs < 2)
    {
        return nullptr;
    }
    for (const AVProgram* program : std::span(context.programs, context.nb_programs))
    {
        for (const unsigned index : std::span(program->stream_index, program->nb_stream_indexes))
        {
            const AVCodecParameters& parameters = *context.streams[index]->codecpar;
            if (!FindCodec(parameters.codec_id))
            {
                continue;
            }
            if (parameters.codec_type == AVMEDIA_TYPE_VIDEO)
            {
                return program;
            }
            if (parameters.codec_type == AVMEDIA_TYPE_AUDIO && !onlySound)
            {
                onlySound = program;
            }
        }
    }
    return onlySound;
}

std::vector<AVStream*> PlayedStreams(const AVFormatContext& context)
{
    const std::span all(context.streams, context.nb_streams);
    const AVProgram* program = FindProgram(context);
    if (!program)
    {
        return {all.begin(), all.end()};
    }
    std::vector<AVStream*> streams;
    for (const unsigned index : std::span(program->stream_index, program->nb_stream_indexes))
    {
        streams.push_back(context.streams[index]);
    }
    return streams;
}

int StreamOf(std::span<const uint8_t> packet) noexcept
{
    return Number13(packet[1], packet[2]);
}

// They follow each other directly, or after four bytes with the time at which they came, as on Blu-ray Discs, or after
// sixteen that help to repair the one before.
std::optional<PacketLayout> FindPackets(std::span<const uint8_t> data) noexcept
{
    constexpr uint8_t kFirstByte = 0x47;
    constexpr size_t kCertain = 8; // so many cannot be a coincidence
    for (size_t first = 0; first < data.size(); ++first)
    {
        for (const size_t distance : {kPacketSize, kPacketSize + 4, kPacketSize + 16})
        {
            size_t count = 0;
            for (size_t i = first; i < data.size() && data[i] == kFirstByte && count < kCertain; i += distance)
            {
                ++count;
            }
            if (count == kCertain)
            {
                return PacketLayout{first, distance};
            }
        }
    }
    return std::nullopt;
}

std::map<int, Announcement> ReadAnnouncements(const AVFormatContext& context)
{
    const auto isComplete = [&](const ProgramMap& map) {
        return std::ranges::all_of(std::span(context.streams, context.nb_streams), [&](const AVStream* stream) {
            const bool isProgrammeGuide =
                stream->codecpar->codec_id == AV_CODEC_ID_EPG; // it always has the same number
            return isProgrammeGuide || map.streams.contains(stream->id);
        });
    };
    // Everything has been repeated by then, even when there are 100 Mbit/s.
    constexpr size_t kLimit = 5 * 1024 * 1024;
    return ReadTables(context, kLimit, isComplete).streams;
}

TableChanges FindTableChanges(const AVFormatContext& context)
{
    constexpr size_t kLimit = 1024 * 1024; // the tables come several times in a second
    return ReadTables(context, kLimit, [](const ProgramMap& map) { return map.changes.pictures > 0; }).changes;
}

} // namespace lc
