#include "pch.h"

#include "source/subtitles.h"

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

// The same packet with another content.
PacketPtr WithText(const AVPacket& packet, std::string_view text)
{
    PacketPtr result = AllocatePacket();
    ThrowIfAvFailed(av_new_packet(result.get(), static_cast<int>(text.size())));
    memcpy(result->data, text.data(), text.size());
    ThrowIfAvFailed(av_packet_copy_props(result.get(), &packet));
    return result;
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

// --- Pictures --------------------------------------------------------------------------------------------------

// A picture for a Blu-ray Disc consists of parts, each with its kind, its size and its content. The last one is empty.
bool IsCompletePicture(std::span<const uint8_t> data) noexcept
{
    constexpr size_t kHeaderSize = 3;
    constexpr uint8_t kEnd = 0x80;
    while (data.size() >= kHeaderSize)
    {
        if (data[0] == kEnd)
        {
            return true;
        }
        data = data.subspan(std::min(data.size(), kHeaderSize + AV_RB16(data.data() + 1)));
    }
    return false;
}

std::optional<SubtitleFormat> FormatOf(const AVCodecParameters& parameters) noexcept
{
    const std::string_view header(reinterpret_cast<const char*>(parameters.extradata),
                                  static_cast<size_t>(std::max(0, parameters.extradata_size)));
    switch (parameters.codec_id)
    {
    case AV_CODEC_ID_SUBRIP:
    case AV_CODEC_ID_TEXT:
    case AV_CODEC_ID_WEBVTT: // it has more tags, but Windows leaves out what it does not know
    case AV_CODEC_ID_MOV_TEXT:
        return SubtitleFormat::Srt;
    case AV_CODEC_ID_ASS:
        return SubtitleFormat::Ssa;
    case AV_CODEC_ID_HDMV_PGS_SUBTITLE:
        return SubtitleFormat::Pgs;
    case AV_CODEC_ID_DVD_SUBTITLE:
        // On a DVD the colours are in another file, and without them nobody can read the letters.
        return header.find("palette:") != std::string_view::npos ? std::optional(SubtitleFormat::VobSub) : std::nullopt;
    default:
        return std::nullopt;
    }
}

} // namespace

SubtitleConverter::SubtitleConverter(const AVCodecParameters& parameters, SubtitleFormat format)
    : m_codec(parameters.codec_id), m_format(format)
{
    if (format == SubtitleFormat::Ssa || format == SubtitleFormat::VobSub)
    {
        m_header.assign(parameters.extradata, parameters.extradata + parameters.extradata_size);
    }
}

std::optional<SubtitleConverter> SubtitleConverter::Create(const AVCodecParameters& parameters)
{
    const std::optional<SubtitleFormat> format = FormatOf(parameters);
    return format ? std::optional(SubtitleConverter(parameters, *format)) : std::nullopt;
}

PacketPtr SubtitleConverter::Convert(PacketPtr packet)
{
    switch (m_codec)
    {
    case AV_CODEC_ID_HDMV_PGS_SUBTITLE:
        return CompletePicture(std::move(packet));
    case AV_CODEC_ID_SUBRIP:
    case AV_CODEC_ID_TEXT:
        packet = WithText(*packet, WithoutInstructions(TextOf(*packet)));
        break;
    case AV_CODEC_ID_MOV_TEXT:
        packet = WithText(*packet, FromQuickTime({packet->data, static_cast<size_t>(packet->size)}));
        break;
    default:
        break;
    }
    // In MP4 files, every pause is a text of its own.
    return m_format == SubtitleFormat::Srt && IsBlank(TextOf(*packet)) ? nullptr : std::move(packet);
}

// On the discs themselves, every part of a picture comes in a packet of its own.
PacketPtr SubtitleConverter::CompletePicture(PacketPtr packet)
{
    if (m_unfinished)
    {
        const int size = m_unfinished->size;
        ThrowIfAvFailed(av_grow_packet(m_unfinished.get(), packet->size));
        memcpy(m_unfinished->data + size, packet->data, packet->size);
    }
    else
    {
        m_unfinished = std::move(packet);
    }
    constexpr int kLimit = 16 << 20; // far more than a picture needs
    if (m_unfinished->size > kLimit)
    {
        m_unfinished.reset();
    }
    const bool isComplete =
        m_unfinished && IsCompletePicture({m_unfinished->data, static_cast<size_t>(m_unfinished->size)});
    return isComplete ? std::exchange(m_unfinished, nullptr) : nullptr;
}

} // namespace lc
