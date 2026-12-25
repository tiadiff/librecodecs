#include "pch.h"

#include "subtitles/teletext_converter.h"
#include "subtitles/teletext_characters.h"

namespace lc
{
namespace
{

// The letters have the size and the margins that Windows gives to text without styles. Whoever has chosen a style for
// captions in the settings sees that one. For all others there has to be something dark behind the letters, as on
// television, and Windows only knows the box of style 3: it ignores outlines and shadows.
constexpr std::string_view kStyles =
    "[Script Info]\n"
    "ScriptType: v4.00+\n"
    "PlayResX: 1920\n"
    "PlayResY: 1080\n"
    "\n"
    "[V4+ Styles]\n"
    "Format: Name, Fontname, Fontsize, PrimaryColour, OutlineColour, Bold, Italic, "
    "BorderStyle, Outline, Alignment, MarginL, MarginR, MarginV\n"
    "Style: Default,Arial,54,&H00FFFFFF,&H40000000,0,0,3,2,2,96,96,64\n"
    "\n"
    "[Events]\n"
    "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";

std::string ToUtf8(std::wstring_view text)
{
    const int length = static_cast<int>(text.size());
    std::string result(3 * text.size(), '\0');
    result.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(),
                                                          static_cast<int>(result.size()), nullptr, nullptr)));
    return result;
}

} // namespace

TeletextConverter::TeletextConverter(int page, std::string_view language)
    : SubtitleConverter(SubtitleFormat::Ssa, SubtitleEnd::Replaced, {kStyles.begin(), kStyles.end()}),
      m_page(page, FirstAlphabet(std::wstring(language.begin(), language.end())))
{
}

void TeletextConverter::Flush()
{
    m_page.Clear();
    m_time.reset();
    m_lines.clear();
}

std::vector<PacketPtr> TeletextConverter::Convert(const AVPacket& packet)
{
    std::vector<PacketPtr> results;
    if ((packet.flags & AV_PKT_FLAG_CORRUPT) != 0)
    {
        m_page.Interrupt();
        return results;
    }
    bool hasNews = false;
    for (const TeletextPage::Packet& part : TeletextPage::Split({packet.data, static_cast<size_t>(packet.size)}))
    {
        if (m_page.BeginsWith(part))
        {
            if (hasNews)
            {
                Show(packet, results);
            }
            m_time = packet.pts != AV_NOPTS_VALUE ? std::optional(packet.pts) : std::nullopt;
        }
        hasNews = m_page.Read(part) || hasNews;
    }
    if (hasNews)
    {
        Show(packet, results);
    }
    return results;
}

// A page is sent in several packets, but all of it is meant to be seen from the first one on.
void TeletextConverter::Show(const AVPacket& packet, std::vector<PacketPtr>& results)
{
    std::vector<TeletextLine> lines = m_page.Lines();
    if (!m_time || lines == m_lines)
    {
        return;
    }
    PacketPtr result = WithContent(packet, lines.empty() ? std::string() : Write(lines));
    result->pts = result->dts = *m_time;
    result->duration = 0;
    results.push_back(std::move(result));
    m_lines = std::move(lines);
}

// Some stations put all lines at the left edge, and those of live programmes always begin there, because they grow word
// by word. In others they are in the middle, or near the one who speaks.
TeletextConverter::Side TeletextConverter::FindSide(const std::vector<TeletextLine>& lines)
{
    constexpr int kEdge = 5;
    constexpr int kTolerance = 4;
    int first = TeletextPage::kColumns;
    int shortest = TeletextPage::kColumns;
    int longest = 0;
    for (const TeletextLine& line : lines)
    {
        first = std::min(first, line.column);
        shortest = std::min(shortest, line.end);
        longest = std::max(longest, line.end);
    }
    const bool beginTogether =
        std::ranges::all_of(lines, [&](const TeletextLine& line) { return line.column == first; });
    const bool endTogether = longest - shortest <= kTolerance;
    const int right = TeletextPage::kColumns - longest;
    if (first <= kEdge && (first == m_edge || (beginTogether && !endTogether)))
    {
        m_edge = first; // a long line that begins here is not meant to be in the middle
        return Side::Left;
    }
    if (std::abs(first - right) <= kTolerance)
    {
        return Side::Middle;
    }
    if (first > right)
    {
        return Side::Right;
    }
    m_edge = first <= kEdge ? first : m_edge;
    return Side::Left;
}

std::string TeletextConverter::Write(const std::vector<TeletextLine>& lines)
{
    constexpr uint8_t kWhite = 7;
    const bool isAtTop = lines.back().row <= TeletextPage::kRows / 2;
    const int place = 1 + static_cast<int>(FindSide(lines)) + (isAtTop ? 6 : 0); // as on the keys for numbers

    std::wstring text = std::to_wstring(m_count++) + L",0,Default,,0,0,0,,{\\an" + std::to_wstring(place) + L"}";
    uint8_t color = kWhite;
    for (const TeletextLine& line : lines)
    {
        text += &line != &lines.front() ? L"\\N" : L"";
        for (const TeletextLine::Part& part : line.parts)
        {
            if (part.color != color)
            {
                color = part.color;
                text += L"{\\c&H";
                for (const int primary : {4, 2, 1})
                {
                    text += (color & primary) != 0 ? L"FF" : L"00";
                }
                text += L"&}";
            }
            for (const wchar_t character : part.text)
            {
                // These would be the beginning and the end of an instruction.
                text += character == L'{' ? L'(' : character == L'}' ? L')' : character == L'\\' ? L'/' : character;
            }
        }
    }
    return ToUtf8(text);
}

SubtitleLanguage DescribeTeletext(int page, std::string_view language, bool isForTheDeaf)
{
    std::array<wchar_t, 8> number{};
    swprintf_s(number.data(), number.size(), L"%x", static_cast<unsigned>(page));
    return {std::make_unique<TeletextConverter>(page, language), std::string(language),
            std::wstring(number.data()) + (isForTheDeaf ? L" CC" : L"")};
}

std::vector<SubtitleLanguage> ReadTeletextLanguages(const AVCodecParameters& parameters, std::string_view codes)
{
    constexpr int kSubtitles = 2;
    constexpr int kSubtitlesForTheDeaf = 5;
    std::vector<SubtitleLanguage> languages;
    for (int i = 0; i + 1 < parameters.extradata_size; i += 2)
    {
        const size_t end = codes.find(',');
        const std::string_view language = codes.substr(0, end);
        codes = end != std::string_view::npos ? codes.substr(end + 1) : std::string_view();

        const int kind = parameters.extradata[i] >> 3;
        const int magazine = parameters.extradata[i] & 7;
        if (kind == kSubtitles || kind == kSubtitlesForTheDeaf)
        {
            const int page = (magazine == 0 ? 8 : magazine) << 8 | parameters.extradata[i + 1];
            languages.push_back(DescribeTeletext(page, language, kind == kSubtitlesForTheDeaf));
        }
    }
    return languages;
}

} // namespace lc
