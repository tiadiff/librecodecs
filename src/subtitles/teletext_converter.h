#pragma once

// Makes subtitles with colours and places of the pages of teletext that have some.

#include "subtitles/subtitle_converter.h"
#include "subtitles/teletext.h"

namespace lc
{

class TeletextConverter final : public SubtitleConverter
{
public:
    // The number is the one on the screen, but every digit has four bits.
    TeletextConverter(int page, std::string_view language);

    std::vector<PacketPtr> Convert(const AVPacket& packet) override;
    void Flush() override;

private:
    enum class Side
    {
        Left,
        Middle,
        Right,
    };

    void Show(const AVPacket& packet, std::vector<PacketPtr>& results);
    Side FindSide(const std::vector<TeletextLine>& lines);
    std::string Write(const std::vector<TeletextLine>& lines);

    TeletextPage m_page;
    std::optional<int64_t> m_time;     // at which the page was sent
    std::vector<TeletextLine> m_lines; // that are seen
    int m_edge = 0;                    // the column in which the lines at the left edge begin
    int m_count = 0;
};

// The subtitles on a page.
SubtitleLanguage DescribeTeletext(int page, std::string_view language, bool isForTheDeaf = false);

// The pages with subtitles that a broadcast announces. The codes are a list of languages with commas.
std::vector<SubtitleLanguage> ReadTeletextLanguages(const AVCodecParameters& parameters, std::string_view codes);

} // namespace lc
