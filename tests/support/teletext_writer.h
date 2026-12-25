#pragma once

// Writes pages of teletext the way stations send them.

#include "common/ffmpeg.h"

#include <string_view>
#include <vector>

namespace lctest
{

struct TeletextHeader
{
    int page = 0x777;
    int option = 0; // which of the eight alphabets of a region
    bool erases = true;
    bool hasSubtitles = true;
    bool isSerial = true;
};

class TeletextWriter
{
public:
    TeletextWriter& Header(const TeletextHeader& header);

    // The characters have the numbers that they have on the screen, below 0x20 also those for colours and other things.
    TeletextWriter& Row(int page, int row, std::string_view text);

    // Additional letters: the column, or 40 and the row, then what it is, and its number.
    TeletextWriter& Additions(int page, const std::vector<std::array<int, 3>>& triplets);

    // Says to which region the alphabet of a page (28) or of all pages with the same first digit (29) belongs.
    TeletextWriter& Region(int page, int row, int region);

    // Changes some of the last bytes that were written, as they are sent.
    TeletextWriter& Damage(size_t fromEnd, uint8_t bits);

    lc::PacketPtr Packet(int64_t time = 0) const;
    const std::vector<uint8_t>& Data() const noexcept { return m_data; }

private:
    void Add(int page, int row, const std::vector<uint8_t>& content);

    std::vector<uint8_t> m_data{0x10};
};

} // namespace lctest
