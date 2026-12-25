#include "pch.h"

#include "subtitles/picture_converter.h"
#include "common/log.h"
#include "subtitles/disc_pictures.h"

#include <unordered_map>

namespace lc
{
namespace
{

// Windows keeps a picture of the whole screen for each of them. No television has a larger one.
constexpr SIZE kLargestScreen{4096, 2304};

// The numbers of up to 255 colours.
class Palette
{
public:
    std::vector<uint32_t> colors;

    uint8_t NumberOf(uint32_t color)
    {
        if (color >> 24 == 0)
        {
            return 0; // whatever colour it is, it cannot be seen
        }
        const auto [entry, isNew] = m_numbers.try_emplace(color, uint8_t{0});
        if (isNew)
        {
            constexpr size_t kLimit = 255;
            if (colors.size() < kLimit)
            {
                colors.push_back(color);
                entry->second = static_cast<uint8_t>(colors.size());
            }
            else
            {
                entry->second = FindSimilar(color);
            }
        }
        return entry->second;
    }

private:
    uint8_t FindSimilar(uint32_t color) const noexcept
    {
        const auto distance = [&](uint32_t other) {
            int sum = 0;
            for (int shift = 0; shift < 32; shift += 8)
            {
                const int difference =
                    static_cast<int>(color >> shift & 0xff) - static_cast<int>(other >> shift & 0xff);
                sum += difference * difference;
            }
            return sum;
        };
        return static_cast<uint8_t>(std::ranges::min_element(colors, {}, distance) - colors.begin() + 1);
    }

    std::unordered_map<uint32_t, uint8_t> m_numbers;
};

struct Area
{
    int left = INT_MAX;
    int top = INT_MAX;
    int right = 0;
    int bottom = 0;

    bool IsEmpty() const noexcept { return left >= right || top >= bottom; }
    void Add(int x, int y) noexcept
    {
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x + 1);
        bottom = std::max(bottom, y + 1);
    }
};

// The pictures of a DVD have up to four colours, but which ones is in another file, so the decoder only guesses them.
// The letters tell more: their outline touches what is transparent, and what is inside of it does not.
void GuessColors(AVSubtitleRect& rect)
{
    struct Color
    {
        uint32_t guess = 0; // two entries of the palette may be the same colour with a different opacity
        double pixels = 0;
        double inside = 0;

        double ShareInside() const noexcept { return inside / pixels; }
    };
    constexpr uint32_t kColorBits = 0xffffff;
    const std::span palette(reinterpret_cast<uint32_t*>(rect.data[1]), AVPALETTE_COUNT);
    const auto entryAt = [&](int x, int y) -> uint32_t {
        const bool isInside = x >= 0 && x < rect.w && y >= 0 && y < rect.h;
        return isInside ? palette[rect.data[0][static_cast<ptrdiff_t>(y) * rect.linesize[0] + x]] : 0;
    };
    const auto isSeen = [&](int x, int y) { return entryAt(x, y) >> 24 != 0; };
    std::vector<Color> colors;
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x)
        {
            if (!isSeen(x, y))
            {
                continue;
            }
            const uint32_t guess = entryAt(x, y) & kColorBits;
            auto color = std::ranges::find(colors, guess, &Color::guess);
            color = color != colors.end() ? color : colors.insert(colors.end(), {guess});
            const bool isInside = isSeen(x - 1, y) && isSeen(x + 1, y) && isSeen(x, y - 1) && isSeen(x, y + 1);
            color->pixels += 1;
            color->inside += isInside ? 1 : 0;
        }
    }
    std::ranges::sort(colors, {}, &Color::ShareInside);
    for (uint32_t& entry : palette.first(static_cast<size_t>(rect.nb_colors)))
    {
        const auto color = std::ranges::find(colors, entry & kColorBits, &Color::guess);
        if (color != colors.end())
        {
            // From black at the edge to white inside
            const auto steps = static_cast<uint32_t>(colors.size() - 1);
            const uint32_t grey = steps > 0 ? 255 * static_cast<uint32_t>(color - colors.begin()) / steps : 255;
            entry = (entry & ~kColorBits) | grey << 16 | grey << 8 | grey;
        }
    }
}

// Calls a function with the place and the colour of every point that can be seen.
template <typename Function>
void ForEachPoint(const AVSubtitle& subtitle, SIZE screen, Function function)
{
    for (const AVSubtitleRect* rect : std::span(subtitle.rects, subtitle.num_rects))
    {
        if (rect->type != SUBTITLE_BITMAP || !rect->data[0] || !rect->data[1])
        {
            continue;
        }
        const std::span colors(reinterpret_cast<const uint32_t*>(rect->data[1]), AVPALETTE_COUNT);
        for (int row = std::max(0, -rect->y); row < rect->h && rect->y + row < screen.cy; ++row)
        {
            const uint8_t* pixels = rect->data[0] + static_cast<ptrdiff_t>(row) * rect->linesize[0];
            for (int column = std::max(0, -rect->x); column < rect->w && rect->x + column < screen.cx; ++column)
            {
                const uint32_t color = colors[pixels[column]];
                if (color >> 24 != 0)
                {
                    function(rect->x + column, rect->y + row, color);
                }
            }
        }
    }
}

} // namespace

PictureConverter::PictureConverter(const AVCodecParameters& parameters, SIZE screen, std::optional<int> language)
    : SubtitleConverter(SubtitleFormat::Pgs, SubtitleEnd::Replaced), m_parameters(avcodec_parameters_alloc()),
      m_screen(screen), m_language(language)
{
    THROW_IF_NULL_ALLOC(m_parameters.get());
    ThrowIfAvFailed(avcodec_parameters_copy(m_parameters.get(), &parameters));
    Flush();
}

std::unique_ptr<SubtitleConverter> PictureConverter::Create(const AVCodecParameters& parameters, SIZE screen,
                                                            std::optional<int> language)
try
{
    const bool isPossible = avcodec_find_decoder(parameters.codec_id) != nullptr;
    return std::unique_ptr<SubtitleConverter>(isPossible ? new PictureConverter(parameters, screen, language)
                                                         : nullptr);
}
catch (const wil::ResultException& error)
{
    Log(LogLevel::Warning, "cannot read subtitles with the codec %s: 0x%08lX", avcodec_get_name(parameters.codec_id),
        static_cast<unsigned long>(error.GetErrorCode()));
    return nullptr;
}

// The decoders have no other way to forget what they know.
void PictureConverter::Flush()
{
    const AVCodec* decoder = avcodec_find_decoder(m_parameters->codec_id);
    m_context.reset(avcodec_alloc_context3(decoder));
    THROW_IF_NULL_ALLOC(m_context.get());
    ThrowIfAvFailed(avcodec_parameters_to_context(m_context.get(), m_parameters.get()));
    if (m_language)
    {
        ThrowIfAvFailed(av_opt_set_int(m_context->priv_data, "dvb_substream", *m_language, 0));
    }
    ThrowIfAvFailed(avcodec_open2(m_context.get(), decoder, nullptr));
}

std::vector<PacketPtr> PictureConverter::Convert(const AVPacket& packet)
{
    AVSubtitle subtitle{};
    const auto free = wil::scope_exit([&] { avsubtitle_free(&subtitle); });
    int isThere = 0;
    std::vector<PacketPtr> pictures;
    if (avcodec_decode_subtitle2(m_context.get(), &subtitle, &isThere, &packet) < 0 || !isThere)
    {
        return pictures;
    }
    for (AVSubtitleRect* rect : std::span(subtitle.rects, subtitle.num_rects))
    {
        constexpr int kColorsOfDvds = 4; // an HD DVD has more, and tells which ones
        if (m_context->codec_id == AV_CODEC_ID_DVD_SUBTITLE && rect->nb_colors == kColorsOfDvds && rect->data[0])
        {
            GuessColors(*rect);
        }
    }
    constexpr int64_t kTicksPerMillisecond = kTicksPerSecond / 1000;
    PacketPtr picture = WithContent(packet, Draw(subtitle));
    const bool hasEnd =
        subtitle.end_display_time > subtitle.start_display_time && subtitle.end_display_time != UINT32_MAX;
    picture->pts += picture->pts != AV_NOPTS_VALUE ? subtitle.start_display_time * kTicksPerMillisecond : 0;
    picture->duration =
        hasEnd ? int64_t{subtitle.end_display_time - subtitle.start_display_time} * kTicksPerMillisecond : 0;
    pictures.push_back(std::move(picture));
    return pictures;
}

// Everything that is seen at the same time becomes one picture. It is empty when that is nothing.
std::vector<uint8_t> PictureConverter::Draw(const AVSubtitle& subtitle)
{
    const bool knowsScreen = m_context->width > 0 && m_context->height > 0;
    Overlay overlay{.screen = knowsScreen ? SIZE{m_context->width, m_context->height} : m_screen};
    if (overlay.screen.cx <= 0 || overlay.screen.cy <= 0 || overlay.screen.cx > kLargestScreen.cx ||
        overlay.screen.cy > kLargestScreen.cy)
    {
        return {};
    }
    Area area;
    ForEachPoint(subtitle, overlay.screen, [&](int x, int y, uint32_t) { area.Add(x, y); });
    if (area.IsEmpty())
    {
        return {};
    }
    const bool isFull = area.right - area.left == overlay.screen.cx && area.bottom - area.top == overlay.screen.cy;
    area.bottom -= isFull ? 1 : 0; // Windows refuses such a picture, and all that come after it
    overlay.place = {area.left, area.top};
    overlay.size = {area.right - area.left, area.bottom - area.top};
    overlay.pixels.resize(size_t{1} * overlay.size.cx * overlay.size.cy);
    Palette palette;
    ForEachPoint(subtitle, overlay.screen, [&](int x, int y, uint32_t color) {
        if (y < area.bottom)
        {
            overlay.pixels[size_t{1} * (y - area.top) * overlay.size.cx + (x - area.left)] = palette.NumberOf(color);
        }
    });
    overlay.colors = std::move(palette.colors);
    return WriteDiscPicture(overlay, m_number++);
}

std::vector<SubtitleLanguage> ReadPictureLanguages(const AVCodecParameters& parameters, std::string_view codes)
{
    constexpr SIZE kScreen{720, 576}; // unless they say something else, also in films with a higher resolution
    constexpr int kEntrySize = 5; // for every language: two numbers with 16 bits, and what kind of subtitles they are
    const int count = std::max(1, parameters.extradata_size / kEntrySize);
    std::vector<SubtitleLanguage> languages;
    for (int i = 0; i < count; ++i)
    {
        const bool isKnown = parameters.extradata_size >= (i + 1) * kEntrySize;
        const uint8_t kind = isKnown ? parameters.extradata[i * kEntrySize + kEntrySize - 1] : 0;
        const bool isForTheDeaf = kind >= 0x20 && kind < 0x30;
        const size_t end = codes.find(',');
        if (auto converter = PictureConverter::Create(parameters, kScreen, isKnown ? std::optional(i) : std::nullopt))
        {
            languages.push_back({std::move(converter), std::string(codes.substr(0, end)), isForTheDeaf ? L"CC" : L""});
        }
        codes = end != std::string_view::npos ? codes.substr(end + 1) : std::string_view();
    }
    return languages;
}

} // namespace lc
