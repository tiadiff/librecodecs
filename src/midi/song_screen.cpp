#include "pch.h"

#include "midi/song_screen.h"
#include "common/ffmpeg.h"
#include "common/log.h"
#include "common/text.h"

#include <cmath>

namespace lc
{
namespace
{

constexpr int64_t kLead = 7 * kTicksPerSecond / 2; // a verse is there so long before its first word
constexpr int64_t kRest = 5 * kTicksPerSecond / 2; // and so long after the last one
constexpr int64_t kFading = 4 * kTicksPerSecond / 10;
constexpr int64_t kScrolling = 7 * kTicksPerSecond / 20;

constexpr int kTextWidth = 1680;
constexpr int kLeft = (SongScreen::kWidth - kTextWidth) / 2;
constexpr int kMiddle = 480; // the line that is sung

struct Color
{
    int y = 0;
    int u = 0;
    int v = 0;
};

// What goes from 0 to 1, as the numbers in a film.
constexpr Color ToColor(float red, float green, float blue, float noise = 0) noexcept
{
    const float y = 0.2126f * red + 0.7152f * green + 0.0722f * blue;
    const float shift = noise + 0.5f; // to the nearest number
    return {
        .y = static_cast<int>(16 + 219 * y + shift),
        .u = static_cast<int>(128 + 224 * (blue - y) / 1.8556f + shift),
        .v = static_cast<int>(128 + 224 * (red - y) / 1.5748f + shift),
    };
}

// How much of every pixel in the rows of a text has been sung. If there is nothing, nobody has begun.
using Progress = std::vector<std::vector<uint8_t>>;

struct Ink
{
    float opacity = 1;
    const Progress* progress = nullptr;
};

// Puts a shape on a picture. The left edge is even, because two pixels share a colour.
void Print(const TextShape& shape, int left, int top, const Ink& ink, std::span<uint8_t> picture)
{
    constexpr Color kPlain = ToColor(1, 1, 1);
    constexpr Color kSung = ToColor(1, 0.78f, 0.24f);
    constexpr int kWidth = SongScreen::kWidth;
    constexpr int kHeight = SongScreen::kHeight;
    const int strength = static_cast<int>(std::lround(std::clamp(ink.opacity, 0.0f, 1.0f) * 257));
    const bool isPlain = !ink.progress || ink.progress->empty();
    const std::vector<uint8_t> nothing(shape.width);
    const auto shareOf = [&](int row) {
        return isPlain ? nothing.data() : (*ink.progress)[row / shape.rowHeight].data();
    };
    const auto mix = [](int plain, int sung, int share) { return plain + (((sung - plain) * share) >> 8); };
    const auto blend = [](uint8_t& pixel, int target, int opacity) {
        pixel = static_cast<uint8_t>(pixel + (((target - pixel) * opacity + 0x8000) >> 16));
    };
    const int firstRow = std::max(0, -top);
    const int lastRow = std::min(shape.Height(), kHeight - top);
    for (int row = firstRow; row < lastRow; ++row)
    {
        const uint8_t* const opacity = shape.opacity.data() + ptrdiff_t{shape.width} * row;
        const uint8_t* const share = shareOf(row);
        uint8_t* const target = picture.data() + ptrdiff_t{kWidth} * (top + row) + left;
        for (int x = 0; x < shape.width; ++x)
        {
            if (opacity[x] != 0)
            {
                blend(target[x], mix(kPlain.y, kSung.y, share[x]), opacity[x] * strength);
            }
        }
    }
    const auto opacityOf = [&](int row) {
        return row < firstRow || row >= lastRow ? nothing.data() : shape.opacity.data() + ptrdiff_t{shape.width} * row;
    };
    for (int y = (top + firstRow) / 2; 2 * y < top + lastRow; ++y)
    {
        const int row = 2 * y - top;
        const uint8_t* const upper = opacityOf(row);
        const uint8_t* const lower = opacityOf(row + 1);
        const uint8_t* const share = shareOf(std::max(row, firstRow));
        uint8_t* const target = picture.data() + ptrdiff_t{kWidth} * (kHeight + y) + left;
        for (int x = 0; x + 1 < shape.width; x += 2)
        {
            const int opacity = (upper[x] + upper[x + 1] + lower[x] + lower[x + 1] + 2) / 4;
            if (opacity != 0)
            {
                blend(target[x], mix(kPlain.u, kSung.u, share[x]), opacity * strength);
                blend(target[x + 1], mix(kPlain.v, kSung.v, share[x]), opacity * strength);
            }
        }
    }
}

constexpr float kFar = 1'000'000; // farther than any pixel

struct Range
{
    float left = kFar;
    float right = -kFar;

    void Add(float first, float last) noexcept
    {
        left = std::min(left, first);
        right = std::max(right, last);
    }
};

Progress FindProgress(const TextShape& shape, const SongLine& line, int64_t time)
{
    constexpr float kSoft = 8; // pixels, from one colour to the other
    std::vector<Range> rows(shape.rows);
    std::vector<Range> sung(shape.rows);
    bool hasBegun = false;
    for (const TextShape::Part& part : shape.parts)
    {
        const Syllable& syllable = line.syllables[part.piece];
        if (part.row < 0 || part.row >= shape.rows)
        {
            continue;
        }
        rows[part.row].Add(part.left, part.right);
        if (time > syllable.begin)
        {
            const auto length = static_cast<float>(std::max<int64_t>(syllable.end - syllable.begin, 1));
            const float share = std::min(static_cast<float>(time - syllable.begin) / length, 1.0f);
            const float width = share * (part.right - part.left);
            sung[part.row].Add(part.isReversed ? part.right - width : part.left,
                               part.isReversed ? part.right : part.left + width);
            hasBegun = true;
        }
    }
    Progress progress;
    for (int row = 0; hasBegun && row < shape.rows; ++row)
    {
        // Letters can be a little wider than the place that they take.
        const float left = sung[row].left <= rows[row].left ? -kFar : sung[row].left;
        const float right = sung[row].right >= rows[row].right ? kFar : sung[row].right;
        std::vector<uint8_t>& shares = progress.emplace_back(shape.width);
        for (int x = 0; x < shape.width && sung[row].left < kFar; ++x)
        {
            const float place = static_cast<float>(x) + 0.5f;
            const float share = std::min(place - left, right - place) / kSoft + 0.5f;
            shares[x] = static_cast<uint8_t>(std::lround(std::clamp(share, 0.0f, 1.0f) * 255));
        }
    }
    return progress;
}

// From 0 to 1 in a certain time, without a jerk at the beginning or the end.
float Rise(int64_t time, int64_t length) noexcept
{
    const float share = std::clamp(static_cast<float>(time) / static_cast<float>(length), 0.0f, 1.0f);
    return share * share * (3 - 2 * share);
}

// A line that is so many lines below the middle, or above it.
float OpacityAt(float distance) noexcept
{
    constexpr std::array kOpacities = {0.0f, 0.12f, 0.3f, 1.0f, 0.62f, 0.42f, 0.25f, 0.0f};
    constexpr float kAbove = 3;
    const float place = std::clamp(distance + kAbove, 0.0f, static_cast<float>(kOpacities.size() - 1));
    const size_t index = std::min(static_cast<size_t>(place), kOpacities.size() - 2);
    const float share = place - static_cast<float>(index);
    return kOpacities[index] + (kOpacities[index + 1] - kOpacities[index]) * share;
}

TextShape MakeDot()
{
    constexpr int kDiameter = 26;
    constexpr float kRadius = kDiameter / 2.0f;
    TextShape dot{.width = kDiameter, .rowHeight = kDiameter, .rows = 1};
    for (int y = 0; y < kDiameter; ++y)
    {
        for (int x = 0; x < kDiameter; ++x)
        {
            const float distance =
                std::hypot(static_cast<float>(x) + 0.5f - kRadius, static_cast<float>(y) + 0.5f - kRadius);
            dot.opacity.push_back(static_cast<uint8_t>(std::clamp(kRadius - distance, 0.0f, 1.0f) * 255));
        }
    }
    return dot;
}

} // namespace

std::unique_ptr<SongScreen> SongScreen::Create(const MidiFile& song)
try
{
    std::vector<SongLine> lines = ReadLines(song);
    return lines.empty() ? nullptr : std::make_unique<SongScreen>(song, std::move(lines));
}
catch (const wil::ResultException& exception)
{
    Log(LogLevel::Warning, "the words of a song cannot be drawn: 0x%08lx", exception.GetErrorCode());
    return nullptr;
}

SongScreen::SongScreen(const MidiFile& song, std::vector<SongLine> lines)
    : m_duration(song.duration), m_lines(std::move(lines)), m_dot(MakeDot())
{
    FindVerses();
    FindChanges();
    ChooseSize();
    PaintTitle(song);
    PaintBackground();
}

void SongScreen::FindVerses()
{
    constexpr int64_t kPause = 8 * kTicksPerSecond;
    static_assert(kPause > kRest + kLead);
    for (size_t i = 0; i < m_lines.size(); ++i)
    {
        const int64_t begin = m_lines[i].syllables.front().begin;
        const int64_t end = m_lines[i].syllables.back().end + kRest;
        if (m_verses.empty() || begin > m_verses.back().end - kRest + kPause)
        {
            m_verses.push_back({.first = i, .begin = std::max<int64_t>(begin - kLead, 0)});
        }
        m_verses.back().last = i;
        m_verses.back().end = end;
    }
}

// A line comes to the middle before its first word, but not while the one before it is still needed.
void SongScreen::FindChanges()
{
    constexpr int64_t kEarly = kTicksPerSecond / 2;
    constexpr int64_t kLate = kTicksPerSecond / 10;
    constexpr int64_t kLastWord = 3 * kTicksPerSecond / 10;
    m_changes.push_back(0);
    for (size_t i = 1; i < m_lines.size(); ++i)
    {
        const int64_t begin = m_lines[i].syllables.front().begin;
        const int64_t wanted = std::max(begin - kEarly, m_lines[i - 1].syllables.back().begin + kLastWord);
        m_changes.push_back(std::max(std::min(wanted, begin - kLate), m_changes.back()));
    }
}

// Most lines fit into the width. The others get another row.
void SongScreen::ChooseSize()
{
    constexpr float kSmallest = 64;
    constexpr float kLargest = 112;
    constexpr size_t kEnough = 500;
    std::vector<float> widths;
    for (const SongLine& line : std::span(m_lines).first(std::min(m_lines.size(), kEnough)))
    {
        widths.push_back(m_painter.Measure(line.text, kLargest));
    }
    const auto wide = widths.begin() + static_cast<ptrdiff_t>(widths.size() * 19 / 20);
    std::ranges::nth_element(widths, wide);
    m_size = std::clamp(kLargest * kTextWidth / std::max(*wide, 1.0f), kSmallest, kLargest);
}

void SongScreen::PaintTitle(const MidiFile& song)
{
    constexpr float kTitle = 108;
    constexpr float kArtist = 58;
    constexpr size_t kLongest = 80;
    const auto paint = [&](const std::wstring& text, float size) {
        return text.empty() ? TextShape() : m_painter.Draw(text.substr(0, kLongest), size, kTextWidth);
    };
    m_title = paint(song.title.empty() ? L"\u266a" : ToWide(song.title.c_str()), kTitle); // or a note
    m_artist = paint(ToWide(song.artist.c_str()), kArtist);
}

// Dark, so that the words are easy to read, and a little lighter behind them. Noise hides the steps between the shades.
void SongScreen::PaintBackground()
{
    const auto glowAt = [](float distance) { return std::exp(-6 * distance * distance); };
    std::vector<float> glow;
    for (int x = 0; x < kWidth; ++x)
    {
        glow.push_back(0.75f * glowAt(static_cast<float>(x) / kWidth - 0.5f));
    }
    m_background.resize(kSize);
    uint32_t random = 1;
    for (int y = 0; y < kHeight; ++y)
    {
        const float down = static_cast<float>(y) / kHeight;
        const float glowOfRow = glowAt(0.8f * (down - static_cast<float>(kMiddle) / kHeight));
        uint8_t* const luma = m_background.data() + ptrdiff_t{kWidth} * y;
        uint8_t* const chroma = m_background.data() + ptrdiff_t{kWidth} * (kHeight + y / 2);
        for (int x = 0; x < kWidth; ++x)
        {
            random = random * 1664525 + 1013904223;
            const float noise = static_cast<float>(random >> 16) / 65536 - 0.5f;
            const float share = (static_cast<float>(x) / kWidth + down) / 2;
            const float light = 0.62f + glow[x] * glowOfRow;
            const Color color = ToColor(light * (0.02f + 0.04f * share), light * (0.17f - 0.09f * share),
                                        light * (0.19f + 0.11f * share), noise);
            luma[x] = static_cast<uint8_t>(color.y);
            if (x % 2 == 0 && y % 2 == 0)
            {
                chroma[x] = static_cast<uint8_t>(color.u);
                chroma[x + 1] = static_cast<uint8_t>(color.v);
            }
        }
    }
}

const TextShape& SongScreen::ShapeOf(size_t line)
{
    const auto found = m_shapes.find(line);
    if (found != m_shapes.end())
    {
        return found->second;
    }
    std::vector<size_t> pieces;
    for (const Syllable& syllable : m_lines[line].syllables)
    {
        pieces.push_back(syllable.length);
    }
    return m_shapes.emplace(line, m_painter.Draw(m_lines[line].text, m_size, kTextWidth, pieces)).first->second;
}

// From the middle of a line to that of the next one.
int SongScreen::Distance(size_t line)
{
    const int gap = static_cast<int>(m_size / 3);
    return (ShapeOf(line).Height() + ShapeOf(line + 1).Height()) / 2 + gap;
}

void SongScreen::Draw(int64_t time, std::span<uint8_t> picture)
{
    std::ranges::copy(m_background, picture.begin());
    const auto verse = std::ranges::find_if(m_verses, [&](const Verse& each) { return time < each.end; });
    if (verse != m_verses.end() && time >= verse->begin)
    {
        DrawVerse(*verse, time, picture);
        return;
    }
    // While nobody sings, there is the title, if it can be read in that time.
    constexpr int64_t kShortest = 2 * kTicksPerSecond;
    const int64_t begin = verse == m_verses.begin() ? 0 : std::prev(verse)->end;
    const int64_t end = verse == m_verses.end() ? m_duration : verse->begin;
    if (end - begin > kShortest)
    {
        DrawTitle(Rise(time - begin, kFading) * Rise(end - time, kFading), picture);
    }
}

void SongScreen::DrawTitle(float opacity, std::span<uint8_t> picture) const
{
    constexpr float kArtistOpacity = 0.7f;
    const int top = kMiddle - (m_title.Height() + m_artist.Height()) / 2;
    Print(m_title, kLeft, top, {.opacity = opacity}, picture);
    Print(m_artist, kLeft, top + m_title.Height(), {.opacity = kArtistOpacity * opacity}, picture);
}

void SongScreen::DrawVerse(const Verse& verse, int64_t time, std::span<uint8_t> picture)
{
    float place = static_cast<float>(verse.first);
    for (size_t i = verse.first + 1; i <= verse.last && m_changes[i] < time; ++i)
    {
        place += Rise(time - m_changes[i], kScrolling);
    }
    const float opacity = (verse.begin > 0 ? Rise(time - verse.begin, kFading) : 1) * Rise(verse.end - time, kFading);
    const auto draw = [&](size_t line, int middle) {
        constexpr float kEdge = 60; // where a line goes away before it is cut off
        const TextShape& shape = ShapeOf(line);
        const Progress progress = FindProgress(shape, m_lines[line], time);
        const int top = middle - shape.Height() / 2;
        const int space = std::min(top, kHeight - top - shape.Height());
        const float visible = opacity * OpacityAt(static_cast<float>(line) - place) *
                              std::clamp(static_cast<float>(space) / kEdge, 0.0f, 1.0f);
        Print(shape, kLeft, top, {.opacity = visible, .progress = &progress}, picture);
    };
    const size_t current = std::min(static_cast<size_t>(place), verse.last);
    const float share = place - static_cast<float>(current);
    const int moved = share > 0 && current < verse.last
                          ? static_cast<int>(std::lround(share * static_cast<float>(Distance(current))))
                          : 0;

    constexpr size_t kAbove = 2;
    constexpr size_t kBelow = 4;
    int middle = kMiddle - moved;
    for (size_t line = current; line <= std::min(current + kBelow, verse.last); ++line)
    {
        draw(line, middle);
        middle += line < verse.last ? Distance(line) : 0;
    }
    middle = kMiddle - moved;
    for (size_t line = current; line > verse.first && line + kAbove > current; --line)
    {
        middle -= Distance(line - 1);
        draw(line - 1, middle);
    }

    const int64_t firstWord = m_lines[verse.first].syllables.front().begin;
    if (time < firstWord && firstWord - verse.begin >= kLead)
    {
        DrawCountdown(firstWord - time, kMiddle - ShapeOf(verse.first).Height() / 2, opacity, picture);
    }
    std::erase_if(m_shapes, [&](const auto& shape) {
        return shape.first + kAbove + 1 < current || shape.first > current + kBelow + 1;
    });
}

// Three dots, of which one disappears with every second.
void SongScreen::DrawCountdown(int64_t rest, int bottom, float opacity, std::span<uint8_t> picture) const
{
    constexpr int kDots = 3;
    constexpr int kStep = 60;
    constexpr int kAbove = 40;
    for (int i = 0; i < kDots; ++i)
    {
        const float visible = Rise(rest - i * kTicksPerSecond, kFading / 2);
        const int left = kWidth / 2 + (i - 1) * kStep - m_dot.width / 2;
        Print(m_dot, left & ~1, bottom - kAbove, {.opacity = opacity * visible}, picture);
    }
}

} // namespace lc
