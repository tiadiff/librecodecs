#include "pch.h"

#include "source/program_map.h"
#include "codecs/codec_table.h"

extern "C"
{
#include <libavutil/crc.h>
}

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

// Collects the tables that say which streams there are. One lists the programs, and each of these has one of its own.
// A table is spread over packets with the same number, and repeated several times in a second.
class ProgramMap
{
public:
    std::map<int, Announcement> streams;

    void Read(Packet packet)
    {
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
            ReadTables(data, table->first == kListOfPrograms);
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
    void ReadTables(std::vector<uint8_t>& data, bool isListOfPrograms)
    {
        constexpr uint8_t kFilling = 0xff;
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
                    isListOfPrograms ? ReadPrograms(content) : ReadStreams(content);
                }
            }
            data.erase(data.begin(), data.begin() + static_cast<ptrdiff_t>(size));
        }
        data.clear();
    }

    void ReadPrograms(std::span<const uint8_t> table)
    {
        for (size_t i = kHeaderSize; i + 4 <= table.size(); i += 4)
        {
            const int program = table[i] << 8 | table[i + 1];
            if (program != 0) // that would be the table of the network
            {
                m_tables.try_emplace(Number13(table[i + 2], table[i + 3]));
            }
        }
    }

    void ReadStreams(std::span<const uint8_t> table)
    {
        constexpr size_t kEntrySize = 5;
        size_t i = kHeaderSize + 4;
        if (table.size() < i)
        {
            return;
        }
        i += Number12(table[i - 2], table[i - 1]); // what is said about the whole program
        while (i + kEntrySize <= table.size())
        {
            const auto rest = table.subspan(i + kEntrySize);
            const size_t size = std::min(Number12(table[i + 3], table[i + 4]), rest.size());
            streams.try_emplace(Number13(table[i + 1], table[i + 2]),
                                Announcement{.type = table[i], .isDolby = HasDolbyDescriptor(rest.first(size))});
            i += kEntrySize + size;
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
};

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
    ProgramMap map;
    const auto isComplete = [&] {
        return std::ranges::all_of(std::span(context.streams, context.nb_streams), [&](const AVStream* stream) {
            const bool isProgrammeGuide =
                stream->codecpar->codec_id == AV_CODEC_ID_EPG; // it always has the same number
            return isProgrammeGuide || map.streams.contains(stream->id);
        });
    };
    const int64_t place = avio_tell(context.pb);
    if (avio_seek(context.pb, 0, SEEK_SET) < 0)
    {
        return {};
    }
    // Everything has been repeated by then, even when there are 100 Mbit/s.
    constexpr size_t kLimit = 5 * 1024 * 1024;
    constexpr int kStep = 64 * 1024;
    std::vector<uint8_t> data;
    std::optional<PacketLayout> layout;
    size_t next = 0;
    while (!isComplete() && data.size() < kLimit)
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
            map.Read(Packet(data.data() + next, kPacketSize));
        }
    }
    avio_seek(context.pb, place, SEEK_SET);
    return std::move(map.streams);
}

} // namespace lc
