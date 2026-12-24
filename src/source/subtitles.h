#pragma once

// Brings subtitles to one of the forms that Windows can show.

#include "common/ffmpeg.h"

namespace lc
{

enum class SubtitleFormat : uint8_t
{
    Srt,    // text with a few tags
    Ssa,    // text with styles, which are in the header
    Pgs,    // the pictures of Blu-ray Discs
    VobSub, // the pictures of DVDs, whose colours are in the header
};

class SubtitleConverter
{
public:
    // Nothing when Windows cannot show what is in the stream.
    static std::optional<SubtitleConverter> Create(const AVCodecParameters& parameters);

    SubtitleFormat Format() const noexcept { return m_format; }
    const std::vector<uint8_t>& Header() const noexcept { return m_header; }

    // What the packet shows, or null when that is nothing, or not complete yet.
    PacketPtr Convert(PacketPtr packet);

    // Forgets what was not complete.
    void Flush() noexcept { m_unfinished.reset(); }

private:
    explicit SubtitleConverter(const AVCodecParameters& parameters, SubtitleFormat format);
    PacketPtr CompletePicture(PacketPtr packet);

    AVCodecID m_codec;
    SubtitleFormat m_format;
    std::vector<uint8_t> m_header;
    PacketPtr m_unfinished;
};

} // namespace lc
