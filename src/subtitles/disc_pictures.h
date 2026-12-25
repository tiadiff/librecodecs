#pragma once

// The pictures that Blu-ray Discs have as subtitles. They are the only kind Windows shows that has enough colours for
// those of broadcasts, too.

#include "subtitles/subtitle_converter.h"

namespace lc
{

// Those of a disc, where every part of a picture may come in a packet of its own.
class DiscPictures final : public SubtitleConverter
{
public:
    DiscPictures() : SubtitleConverter(SubtitleFormat::Pgs, SubtitleEnd::Updated) {}

    std::vector<PacketPtr> Convert(const AVPacket& packet) override;
    void Flush() override { m_unfinished.reset(); }

private:
    PacketPtr m_unfinished;
};

// A picture that is seen in front of a film.
struct Overlay
{
    SIZE screen{}; // what the place refers to
    POINT place{};
    SIZE size{};
    std::vector<uint8_t> pixels;  // row by row, with the numbers of the colours. 0 is transparent.
    std::vector<uint32_t> colors; // from number 1 on: opacity, red, green and blue, from the highest bits to the lowest
};

// Makes one for a disc of it. Two that follow each other have different numbers.
std::vector<uint8_t> WriteDiscPicture(const Overlay& overlay, uint16_t number);

} // namespace lc
