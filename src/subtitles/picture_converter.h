#pragma once

// Subtitles that are pictures in a form Windows does not know. FFmpeg decodes them, and they become pictures like those
// of Blu-ray Discs.

#include "subtitles/subtitle_converter.h"

struct AVSubtitle;

namespace lc
{

class PictureConverter final : public SubtitleConverter
{
public:
    // The number says which of the languages in a stream is meant, if there are several. The screen is for those that
    // do not say to which size their places refer. Null without a decoder, or if it does not accept the description.
    static std::unique_ptr<SubtitleConverter> Create(const AVCodecParameters& parameters, SIZE screen,
                                                     std::optional<int> language = std::nullopt);

    std::vector<PacketPtr> Convert(const AVPacket& packet) override;
    void Flush() override;

private:
    PictureConverter(const AVCodecParameters& parameters, SIZE screen, std::optional<int> language);
    std::vector<uint8_t> Draw(const AVSubtitle& subtitle);

    struct FreeParameters
    {
        void operator()(AVCodecParameters* parameters) const noexcept { avcodec_parameters_free(&parameters); }
    };
    std::unique_ptr<AVCodecParameters, FreeParameters> m_parameters;
    const SIZE m_screen;
    const std::optional<int> m_language;
    CodecContextPtr m_context;
    uint16_t m_number = 0;
};

// The languages of subtitles in broadcasts. The code is a list with commas.
std::vector<SubtitleLanguage> ReadPictureLanguages(const AVCodecParameters& parameters, std::string_view codes);

} // namespace lc
