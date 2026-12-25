#include "pch.h"

#include "subtitles/subtitle_converter.h"
#include "subtitles/disc_pictures.h"
#include "subtitles/picture_converter.h"
#include "subtitles/teletext_converter.h"

extern "C"
{
#include <libavutil/intreadwrite.h>
}

namespace lc
{
namespace
{

std::string_view TextOf(const AVPacket& packet) noexcept
{
    return {reinterpret_cast<const char*>(packet.data), static_cast<size_t>(packet.size)};
}

bool IsBlank(std::string_view text) noexcept
{
    constexpr std::string_view kBlanks(" \t\r\n\0", 5);
    return text.find_first_not_of(kBlanks) == std::string_view::npos;
}

// Many files have instructions from another format in their text, as in "{\an8}". Windows would show them.
std::string WithoutInstructions(std::string_view text)
{
    std::string result;
    while (!text.empty())
    {
        const size_t start = text.find("{\\");
        const size_t end = start == std::string_view::npos ? start : text.find('}', start);
        result += text.substr(0, end == std::string_view::npos ? end : start);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
    return result;
}

// --- Text in MP4 and QuickTime files ---------------------------------------------------------------------------

struct Style
{
    size_t start = 0; // in characters
    size_t end = 0;
    uint8_t face = 0; // bold, italic and underlined
};

constexpr std::pair<uint8_t, char> kFaces[] = {{1, 'b'}, {2, 'i'}, {4, 'u'}};

// Behind the text are boxes, of which one says what some of the letters look like.
std::vector<Style> ReadStyles(std::span<const uint8_t> boxes)
{
    constexpr size_t kHeaderSize = 8;
    constexpr size_t kRecordSize = 12;
    std::vector<Style> styles;
    while (boxes.size() >= kHeaderSize)
    {
        const size_t size = AV_RB32(boxes.data());
        if (size < kHeaderSize || size > boxes.size())
        {
            break;
        }
        std::span<const uint8_t> content = boxes.first(size).subspan(kHeaderSize);
        if (AV_RB32(boxes.data() + 4) == MKBETAG('s', 't', 'y', 'l') && content.size() >= 2)
        {
            content = content.subspan(2); // how many there are
            for (; content.size() >= kRecordSize; content = content.subspan(kRecordSize))
            {
                styles.push_back({AV_RB16(content.data()), AV_RB16(content.data() + 2), content[6]});
            }
        }
        boxes = boxes.subspan(size);
    }
    return styles;
}

// Most of these texts are in UTF-8. The others begin with a mark.
std::string ReadQuickTimeText(std::span<const uint8_t> data)
{
    if (data.size() < 2 || (AV_RB16(data.data()) != 0xfeff && AV_RL16(data.data()) != 0xfeff))
    {
        return {reinterpret_cast<const char*>(data.data()), data.size()};
    }
    const bool isBigEndian = AV_RB16(data.data()) == 0xfeff;
    std::wstring text;
    for (data = data.subspan(2); data.size() >= 2; data = data.subspan(2))
    {
        text += static_cast<wchar_t>(isBigEndian ? AV_RB16(data.data()) : AV_RL16(data.data()));
    }
    const int length = static_cast<int>(text.size());
    std::string result(static_cast<size_t>(length) * 3, '\0');
    result.resize(WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), static_cast<int>(result.size()),
                                      nullptr, nullptr));
    return result;
}

std::string FromQuickTime(std::span<const uint8_t> sample)
{
    if (sample.size() < 2)
    {
        return {};
    }
    const size_t length = std::min<size_t>(AV_RB16(sample.data()), sample.size() - 2);
    const std::string text = ReadQuickTimeText(sample.subspan(2, length));
    const std::vector<Style> styles = ReadStyles(sample.subspan(2 + length));

    std::string result;
    uint8_t face = 0;
    const auto change = [&](uint8_t next) {
        for (auto tag = std::rbegin(kFaces); next != face && tag != std::rend(kFaces); ++tag)
        {
            result += (face & tag->first) != 0 ? std::string("</") + tag->second + '>' : "";
        }
        for (auto tag = std::begin(kFaces); next != face && tag != std::end(kFaces); ++tag)
        {
            result += (next & tag->first) != 0 ? std::string("<") + tag->second + '>' : "";
        }
        face = next;
    };
    size_t character = 0;
    for (const char byte : text)
    {
        // All bytes of a character but the first begin with the bits 10.
        if ((byte & 0xc0) != 0x80)
        {
            const auto style = std::ranges::find_if(
                styles, [&](const Style& style) { return style.start <= character && character < style.end; });
            change(style == styles.end() ? 0 : style->face & 7);
            ++character;
        }
        switch (byte)
        {
        case '&':
            result += "&amp;";
            break;
        case '<':
            result += "&lt;";
            break;
        case '>':
            result += "&gt;";
            break;
        case '\r':
            result += '\n';
            break;
        default:
            result += byte;
            break;
        }
    }
    change(0);
    return result;
}

// --- The converters -------------------------------------------------------------------------------------------------

std::vector<PacketPtr> Only(PacketPtr packet)
{
    std::vector<PacketPtr> packets;
    packets.push_back(std::move(packet));
    return packets;
}

std::vector<uint8_t> HeaderOf(const AVCodecParameters& parameters)
{
    return {parameters.extradata, parameters.extradata + std::max(0, parameters.extradata_size)};
}

// Windows knows these as they are.
class KnownSubtitles final : public SubtitleConverter
{
public:
    KnownSubtitles(const AVCodecParameters& parameters, SubtitleFormat format)
        : SubtitleConverter(format, SubtitleEnd::Known, HeaderOf(parameters))
    {
    }
    std::vector<PacketPtr> Convert(const AVPacket& packet) override { return Only(ClonePacket(packet)); }
};

class PlainText final : public SubtitleConverter
{
public:
    explicit PlainText(AVCodecID codec) : SubtitleConverter(SubtitleFormat::Srt, SubtitleEnd::Known), m_codec(codec) {}

    std::vector<PacketPtr> Convert(const AVPacket& packet) override
    {
        const std::string text = Convert(TextOf(packet));
        // In MP4 files, every pause is a text of its own.
        return IsBlank(text) ? std::vector<PacketPtr>() : Only(WithContent(packet, text));
    }

private:
    std::string Convert(std::string_view text) const
    {
        switch (m_codec)
        {
        case AV_CODEC_ID_MOV_TEXT:
            return FromQuickTime({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
        case AV_CODEC_ID_WEBVTT: // it has more tags, but Windows leaves out what it does not know
            return std::string(text);
        default:
            return WithoutInstructions(text);
        }
    }

    const AVCodecID m_codec;
};

// The places of its subtitles refer to a whole screen, also when the pictures have only a quarter of the resolution.
SIZE ScreenOfDvd(SIZE film) noexcept
{
    constexpr SIZE kPal{720, 576};
    constexpr SIZE kNtsc{720, 480};
    if (film.cx > kPal.cx || film.cy > kPal.cy)
    {
        return film; // an HD DVD
    }
    return film.cy == kNtsc.cy || film.cy == kNtsc.cy / 2 ? kNtsc : kPal;
}

} // namespace

PacketPtr WithContent(const AVPacket& packet, std::span<const uint8_t> content)
{
    PacketPtr result = AllocatePacket();
    ThrowIfAvFailed(av_new_packet(result.get(), static_cast<int>(content.size())));
    std::ranges::copy(content, result->data);
    ThrowIfAvFailed(av_packet_copy_props(result.get(), &packet));
    return result;
}

PacketPtr WithContent(const AVPacket& packet, std::string_view text)
{
    return WithContent(packet, std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

std::vector<SubtitleLanguage> ReadLanguages(const AVStream& stream, SIZE film)
{
    const AVCodecParameters& parameters = *stream.codecpar;
    const AVDictionaryEntry* entry = av_dict_get(stream.metadata, "language", nullptr, 0);
    const std::string language = entry ? entry->value : "";
    std::unique_ptr<SubtitleConverter> converter;
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_SUBRIP:
    case AV_CODEC_ID_TEXT:
    case AV_CODEC_ID_WEBVTT:
    case AV_CODEC_ID_MOV_TEXT:
        converter = std::make_unique<PlainText>(parameters.codec_id);
        break;
    case AV_CODEC_ID_ASS:
        converter = std::make_unique<KnownSubtitles>(parameters, SubtitleFormat::Ssa);
        break;
    case AV_CODEC_ID_HDMV_PGS_SUBTITLE:
        converter = std::make_unique<DiscPictures>();
        break;
    case AV_CODEC_ID_DVD_SUBTITLE:
    {
        // On a DVD the colours are in another file. Then somebody has to guess them.
        const std::vector<uint8_t> header = HeaderOf(parameters);
        constexpr std::string_view kColors = "palette:";
        const bool hasColors = !std::ranges::search(header, kColors).empty();
        converter = hasColors ? std::make_unique<KnownSubtitles>(parameters, SubtitleFormat::VobSub)
                              : PictureConverter::Create(parameters, ScreenOfDvd(film));
        break;
    }
    case AV_CODEC_ID_DVB_SUBTITLE:
        return ReadPictureLanguages(parameters, language);
    case AV_CODEC_ID_DVB_TELETEXT:
        return ReadTeletextLanguages(parameters, language);
    default:
        break;
    }
    std::vector<SubtitleLanguage> languages;
    if (converter)
    {
        languages.push_back({std::move(converter), language, L""});
    }
    return languages;
}

} // namespace lc
