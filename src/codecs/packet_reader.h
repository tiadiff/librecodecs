#pragma once

// Turns the samples of a compressed stream into packets that hold exactly one frame each.

#include "codecs/stream_format.h"

namespace lc
{

// What decoders have to know besides the data: that the colours have changed, for example. Our media source puts it
// into attributes of the sample, where the reader finds it again.
void WriteSideData(const AVPacket& packet, IMFSample* sample);

class PacketReader
{
public:
    explicit PacketReader(const StreamFormat& format);

    // Appends the packets that a sample completes.
    void Read(IMFSample* sample, std::deque<PacketPtr>& packets);

    // Appends what is left at the end of the stream.
    void Finish(std::deque<PacketPtr>& packets);

    // Forgets partial data, before a seek.
    void Reset();

    void SetPalette(const Palette& palette) { m_format.palette = palette; }

private:
    bool FollowsWithoutTime(IMFSample* sample);
    void Parse(const uint8_t* data, int size, int64_t pts, int64_t dts, std::deque<PacketPtr>& packets);

    StreamFormat m_format;
    bool m_isFromDvd = false;              // see HasDvdHeader()
    int64_t m_endOfInput = AV_NOPTS_VALUE; // where the source says that the last sample has ended
    CodecContextPtr m_parserContext;
    ParserPtr m_parser; // null when every sample is a complete frame
    std::vector<uint8_t> m_buffer;
};

} // namespace lc
