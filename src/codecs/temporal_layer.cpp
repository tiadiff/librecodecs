#include "pch.h"

#include "codecs/temporal_layer.h"

namespace lc
{
namespace
{

// Where the record of an MP4 file says how many layers there are, and how long the lengths of the units are.
constexpr size_t kLayersInRecord = 21;

// The same question that FFmpeg asks: do the headers begin with a start code, or are they the record of an MP4 file?
bool IsRecord(std::span<const uint8_t> headers) noexcept
{
    return headers.size() > kLayersInRecord && (headers[0] != 0 || headers[1] != 0 || headers[2] > 1);
}

// The next unit of a packet. What remains of the packet begins after it, or at least after its beginning.
std::span<const uint8_t> TakeUnit(std::span<const uint8_t>& packet, int lengthSize) noexcept
{
    if (lengthSize == 0)
    {
        constexpr uint8_t kStartCode[] = {0, 0, 1};
        const auto unit = std::ranges::search(packet, kStartCode).end();
        packet = packet.subspan(static_cast<size_t>(unit - packet.begin()));
        return packet; // it ends somewhere in there
    }
    const size_t prefix = std::min(static_cast<size_t>(lengthSize), packet.size());
    size_t length = 0;
    for (const uint8_t byte : packet.first(prefix))
    {
        length = length << 8 | byte;
    }
    packet = packet.subspan(prefix);
    const std::span<const uint8_t> unit = packet.first(std::min(length, packet.size()));
    packet = packet.subspan(unit.size());
    return unit;
}

} // namespace

TemporalLayers ReadTemporalLayers(std::span<const uint8_t> packet, int lengthSize) noexcept
{
    constexpr size_t kHeaderSize = 2;
    constexpr int kFirstWithoutPicture = 32; // among the types of units
    constexpr int kSequenceParameters = 33;
    TemporalLayers layers;
    for (;;)
    {
        const std::span<const uint8_t> unit = TakeUnit(packet, lengthSize);
        if (unit.size() < kHeaderSize)
        {
            return layers;
        }
        const int type = unit[0] >> 1 & 0x3f;
        if (type < kFirstWithoutPicture)
        {
            layers.ofPicture = (unit[1] & 7) - 1;
            return layers;
        }
        // Films with several views have more of these, and only the first view says how many layers there are.
        const bool isFirstView = (unit[0] & 1) == 0 && unit[1] >> 3 == 0;
        if (type == kSequenceParameters && isFirstView && unit.size() > kHeaderSize)
        {
            layers.highest = unit[kHeaderSize] >> 1 & 7;
        }
    }
}

int LengthSizeOf(std::span<const uint8_t> headers) noexcept
{
    return IsRecord(headers) ? (headers[kLayersInRecord] & 3) + 1 : 0;
}

int HighestLayerIn(std::span<const uint8_t> headers) noexcept
{
    // The record has the number of layers, or 0 if whoever wrote it did not know.
    return IsRecord(headers) ? (headers[kLayersInRecord] >> 3 & 7) - 1 : ReadTemporalLayers(headers).highest;
}

} // namespace lc
