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

// How something that is seen comes to its end.
enum class SubtitleEnd : uint8_t
{
    Known,    // the packet says when
    Updated,  // the next packet says what is different from then on
    Replaced, // the next packet says what is seen from then on, all of it
};

class SubtitleConverter
{
public:
    virtual ~SubtitleConverter() = default;
    SubtitleConverter(const SubtitleConverter&) = delete;
    SubtitleConverter& operator=(const SubtitleConverter&) = delete;

    SubtitleFormat Format() const noexcept { return m_format; }
    SubtitleEnd End() const noexcept { return m_end; }
    const std::vector<uint8_t>& Header() const noexcept { return m_header; }

    // What is seen from the times of the results on. There are none while nothing changes, or something is not complete
    // yet. If the end is not known, a duration is the longest one there can be, and nothing is seen any more from an
    // empty packet on.
    virtual std::vector<PacketPtr> Convert(const AVPacket& packet) = 0;

    // Forgets what was before, because the next packet is from another place.
    virtual void Flush() {}

protected:
    SubtitleConverter(SubtitleFormat format, SubtitleEnd end, std::vector<uint8_t> header = {})
        : m_format(format), m_end(end), m_header(std::move(header))
    {
    }

private:
    const SubtitleFormat m_format;
    const SubtitleEnd m_end;
    const std::vector<uint8_t> m_header;
};

// A stream may have subtitles in several languages.
struct SubtitleLanguage
{
    std::unique_ptr<SubtitleConverter> converter;
    std::string code;  // of the language, as the file says it
    std::wstring note; // what makes them different from others in the same language
};

// Those that Windows can show in one of its forms. The film matters for pictures that do not say to which size their
// places refer.
std::vector<SubtitleLanguage> ReadLanguages(const AVStream& stream, SIZE film);

// A packet with something else in it, for the same time.
PacketPtr WithContent(const AVPacket& packet, std::span<const uint8_t> content);
PacketPtr WithContent(const AVPacket& packet, std::string_view text);

} // namespace lc
