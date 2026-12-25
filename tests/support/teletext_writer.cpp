#include "pch.h"

#include "support/teletext_writer.h"

#include <bit>

namespace lctest
{
namespace
{

uint8_t ProtectFourBits(int value)
{
    constexpr uint8_t kCodes[] = {0x15, 0x02, 0x49, 0x5e, 0x64, 0x73, 0x38, 0x2f,
                                  0xd0, 0xc7, 0x8c, 0x9b, 0xa1, 0xb6, 0xfd, 0xea};
    return kCodes[value & 15];
}

// Six bits are set so that certain groups of the 24 always have an odd number of them.
std::array<uint8_t, 3> ProtectEighteenBits(uint32_t value)
{
    uint32_t bits = (value & 1) << 2 | (value & 0xe) << 3 | (value & 0x7f0) << 4 | (value & 0x3f800) << 5;
    constexpr std::pair<uint32_t, int> kGroups[] = {{0x555555, 0}, {0x666666, 1},  {0x787878, 3},
                                                    {0x007f80, 7}, {0x7f8000, 15}, {0xffffff, 23}};
    for (const auto& [group, place] : kGroups)
    {
        bits |= std::popcount(bits & group) % 2 == 0 ? 1u << place : 0;
    }
    return {static_cast<uint8_t>(bits), static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits >> 16)};
}

uint8_t WithParity(char character)
{
    const auto value = static_cast<uint8_t>(character);
    return std::popcount(value) % 2 == 0 ? value | 0x80 : value;
}

uint8_t Reverse(uint8_t byte)
{
    int result = 0;
    for (int bit = 0; bit < 8; ++bit)
    {
        result |= (byte >> bit & 1) << (7 - bit);
    }
    return static_cast<uint8_t>(result);
}

} // namespace

void TeletextWriter::Add(int page, int row, const std::vector<uint8_t>& content)
{
    const int address = (page >> 8 & 7) | row << 3;
    std::vector<uint8_t> line{ProtectFourBits(address), ProtectFourBits(address >> 4)};
    line.insert(line.end(), content.begin(), content.end());
    line.resize(42, WithParity(' '));
    m_data.insert(m_data.end(), {0x03, 0x2c, 0xe0, 0xe4});
    std::ranges::transform(line, std::back_inserter(m_data), Reverse);
}

TeletextWriter& TeletextWriter::Header(const TeletextHeader& header)
{
    const int option = (header.option >> 2 & 1) | (header.option & 2) | (header.option & 1) << 2;
    std::vector<uint8_t> content;
    for (const int part : {header.page, header.page >> 4, 0, header.erases ? 8 : 0, 0, header.hasSubtitles ? 8 : 0, 0,
                           (header.isSerial ? 1 : 0) | option << 1})
    {
        content.push_back(ProtectFourBits(part));
    }
    Add(header.page, 0, content);
    return *this;
}

TeletextWriter& TeletextWriter::Row(int page, int row, std::string_view text)
{
    std::vector<uint8_t> content;
    std::ranges::transform(text, std::back_inserter(content), WithParity);
    Add(page, row, content);
    return *this;
}

TeletextWriter& TeletextWriter::Additions(int page, const std::vector<std::array<int, 3>>& triplets)
{
    std::vector<uint8_t> content{ProtectFourBits(0)};
    for (const auto& [address, mode, code] : triplets)
    {
        const auto bytes = ProtectEighteenBits(static_cast<uint32_t>(address | mode << 6 | code << 11));
        content.insert(content.end(), bytes.begin(), bytes.end());
    }
    while (content.size() < 40)
    {
        const auto end = ProtectEighteenBits(0x3f | 0x1f << 6 | 0x7f << 11);
        content.insert(content.end(), end.begin(), end.end());
    }
    Add(page, 26, content);
    return *this;
}

TeletextWriter& TeletextWriter::Region(int page, int row, int region)
{
    std::vector<uint8_t> content{ProtectFourBits(0)};
    const auto bytes = ProtectEighteenBits(static_cast<uint32_t>(region << 3 << 7));
    content.insert(content.end(), bytes.begin(), bytes.end());
    Add(page, row, content);
    return *this;
}

TeletextWriter& TeletextWriter::Damage(size_t fromEnd, uint8_t bits)
{
    m_data.at(m_data.size() - 1 - fromEnd) ^= bits;
    return *this;
}

lc::PacketPtr TeletextWriter::Packet(int64_t time) const
{
    lc::PacketPtr packet = lc::AllocatePacket();
    lc::ThrowIfAvFailed(av_new_packet(packet.get(), static_cast<int>(m_data.size())));
    std::ranges::copy(m_data, packet->data);
    packet->pts = packet->dts = time;
    return packet;
}

} // namespace lctest
