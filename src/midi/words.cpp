#include "pch.h"

#include "midi/words.h"
#include "common/ffmpeg.h"
#include "common/text.h"

namespace lc
{
namespace
{

struct Line
{
    int64_t begin = 0;
    int64_t last = 0; // when its last word begins
    std::string text;
};

bool IsBlank(char character) noexcept
{
    return character == ' ' || character == '\t';
}

bool IsBreak(char character) noexcept
{
    return character == '\r' || character == '\n';
}

// Whether the pieces have the spaces between the words with them. In some files each piece is a word.
bool HasSpaces(std::span<const MidiWord> words) noexcept
{
    return std::ranges::any_of(words, [](const MidiWord& word) {
        return !word.text.empty() && (IsBlank(word.text.front()) || IsBlank(word.text.back()));
    });
}

class LineMaker
{
public:
    explicit LineMaker(bool hasSpaces) : m_hasSpaces(hasSpaces) {}

    void Add(const MidiWord& word)
    {
        constexpr int64_t kPause = 4 * kTicksPerSecond;
        constexpr size_t kWide = 60; // characters, for files that do not say where a line ends
        std::string_view text = word.text;
        while (text.starts_with('/') || text.starts_with('\\'))
        {
            Finish();
            text.remove_prefix(1);
        }
        const bool isLong = m_line.text.size() > kWide && !text.empty() && (IsBlank(text.front()) || !m_isInWord);
        if (word.time > m_line.last + kPause || isLong)
        {
            Finish();
        }
        for (const char character : text)
        {
            if (IsBreak(character))
            {
                Finish();
                continue;
            }
            if (m_line.text.empty())
            {
                m_line.begin = word.time;
            }
            if (!m_line.text.empty() || !IsBlank(character))
            {
                m_line.text += character == '<' || character == '>' ? ' ' : character;
                m_line.last = word.time;
            }
        }
        EndPiece();
    }

    std::vector<Line> Take()
    {
        Finish();
        return std::move(m_lines);
    }

private:
    // A syllable in the middle of a word has a hyphen at its end.
    void EndPiece()
    {
        std::string& text = m_line.text;
        m_isInWord = text.size() > 1 && text.back() == '-' && !IsBlank(text[text.size() - 2]);
        if (m_isInWord)
        {
            text.pop_back();
        }
        else if (!m_hasSpaces && !text.empty())
        {
            text += ' ';
        }
        m_isInWord = m_isInWord || (m_hasSpaces && !text.empty() && !IsBlank(text.back()));
    }

    void Finish()
    {
        std::string& text = m_line.text;
        while (!text.empty() && IsBlank(text.back()))
        {
            text.pop_back();
        }
        if (!text.empty())
        {
            m_lines.push_back(std::move(m_line));
        }
        m_line = {};
        m_line.last = INT64_MAX / 2; // no pause before the first word
        m_isInWord = false;
    }

    const bool m_hasSpaces;
    std::vector<Line> m_lines;
    Line m_line{.last = INT64_MAX / 2};
    bool m_isInWord = false;
};

} // namespace

std::vector<WordLine> ToLines(std::span<const MidiWord> words, int64_t duration)
{
    constexpr int64_t kBefore = kTicksPerSecond;    // so much earlier a line is there, for those who sing
    constexpr int64_t kAfter = 4 * kTicksPerSecond; // nobody knows how long the last word is
    constexpr int64_t kSoon = 8 * kTicksPerSecond;
    LineMaker maker(HasSpaces(words));
    for (const MidiWord& word : words)
    {
        maker.Add(word);
    }
    const std::vector<Line> lines = maker.Take();

    std::vector<WordLine> result;
    int64_t end = 0;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        const Line* const next = i + 1 < lines.size() ? &lines[i + 1] : nullptr;
        const auto convert = [](const Line& line) { return ToUtf8(ToWide(line.text.c_str())); };
        WordLine line{.begin = std::max(end, lines[i].begin - kBefore), .text = "<b>" + convert(lines[i]) + "</b>"};
        line.end = std::min(duration, lines[i].last + kAfter);
        if (next)
        {
            // The one after it takes over when its first word comes, or earlier if there is time.
            const int64_t change = std::max(lines[i].last + kBefore, next->begin - kBefore);
            line.end = std::min({line.end, change, next->begin});
            line.text += next->begin - lines[i].last < kSoon ? "\n" + convert(*next) : "";
        }
        if (line.end > line.begin)
        {
            end = line.end;
            result.push_back(std::move(line));
        }
    }
    return result;
}

} // namespace lc
