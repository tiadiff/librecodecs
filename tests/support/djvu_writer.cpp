#include "pch.h"

#include "support/djvu_writer.h"

#include <algorithm>
#include <numeric>

namespace lctest
{
namespace
{

constexpr uint32_t kWhole = 0x10000;
constexpr uint32_t kHalf = 0x8000;
constexpr int kLargest = 262'142;
constexpr int kLowest = -262'143;

std::string Number(uint32_t number, int bytes)
{
    std::string text;
    for (int shift = 8 * (bytes - 1); shift >= 0; shift -= 8)
    {
        text += static_cast<char>(number >> shift);
    }
    return text;
}

} // namespace

// --- Answers --------------------------------------------------------------------------------------------------------

void AnswerWriter::Decide(bool isAbove, uint32_t border)
{
    if (isAbove)
    {
        uint32_t rest = border - m_begin;
        for (size_t i = m_bits.size(); i > 0 && rest > 0; --i)
        {
            rest += m_bits[i - 1] ? 1 : 0;
            m_bits[i - 1] = (rest & 1) != 0;
            rest >>= 1;
        }
        m_begin = border;
    }
    else
    {
        m_begin += kWhole - border;
    }
    while (m_begin >= kHalf)
    {
        m_begin = 2 * m_begin - kWhole;
        m_bits.push_back(false);
    }
}

void AnswerWriter::Write(bool answer, Memory& memory)
{
    const lc::Knowledge& known = lc::KnowledgeOf(memory);
    const bool isExpected = answer == ((memory & 1) != 0);
    const uint32_t plain = m_begin + known.share;
    const uint32_t border = std::min(plain, 0x6000 + ((plain + m_begin) >> 2));
    if (!isExpected)
    {
        memory = known.surprise;
    }
    else if (plain >= kHalf && m_begin >= known.border)
    {
        memory = known.expected;
    }
    Decide(isExpected, border);
}

void AnswerWriter::Write(bool answer)
{
    Decide(!answer, kHalf + (m_begin >> 1));
}

void AnswerWriter::WriteInPhoto(bool answer)
{
    Decide(!answer, kHalf + ((3 * m_begin) >> 3));
}

std::string AnswerWriter::Finish() const
{
    std::string text((m_bits.size() + 7) / 8, '\xff');
    for (size_t i = 0; i < m_bits.size(); ++i)
    {
        if (!m_bits[i])
        {
            text[i / 8] = static_cast<char>(text[i / 8] & ~(0x80 >> i % 8));
        }
    }
    return text;
}

// --- Texts ----------------------------------------------------------------------------------------------------------

std::string PackDjvuText(const std::string& text)
{
    AnswerWriter answers;
    const auto writePlain = [&](size_t number) {
        for (int bit = 23; bit >= 0; --bit)
        {
            answers.Write((number >> bit & 1) != 0);
        }
    };
    // Every ending of the text, sorted. In front of each is a letter, and only these are written.
    const size_t length = text.size() + 1;
    std::vector<size_t> endings(length);
    std::iota(endings.begin(), endings.end(), size_t{0});
    const std::string_view all = text;
    std::ranges::sort(endings, [&](size_t one, size_t other) { return all.substr(one) < all.substr(other); });
    writePlain(length);
    answers.Write(false); // The place of a letter in the list only depends on what was there just before.
    std::vector<uint8_t> letters(256);
    std::iota(letters.begin(), letters.end(), uint8_t{0});
    std::array<uint32_t, 4> counts{};
    std::array<AnswerWriter::Memory, 262> known{};
    uint32_t weight = 4;
    size_t before = 3;
    for (const size_t ending : endings)
    {
        const bool isEnd = ending == 0;
        const auto found = isEnd ? letters.end() : std::ranges::find(letters, static_cast<uint8_t>(text[ending - 1]));
        const auto place = static_cast<size_t>(found - letters.begin());
        const size_t kind = std::min<size_t>(before, 2);
        before = place;
        answers.Write(place == 0, known[kind]);
        if (place == 0)
        {
            // the most common one
        }
        else if (answers.Write(place == 1, known[3 + kind]); place > 1)
        {
            size_t question = 6;
            for (size_t bits = 1; bits < 8; ++bits)
            {
                const bool isHere = place < size_t{2} << bits;
                answers.Write(isHere, known[question]);
                for (size_t i = 0; isHere && i < bits; ++i)
                {
                    answers.Write((place >> (bits - 1 - i) & 1) != 0, known[question + (place >> (bits - i))]);
                }
                if (isHere)
                {
                    break;
                }
                question += size_t{1} << bits;
            }
        }
        if (isEnd)
        {
            continue;
        }
        const uint8_t letter = *found;
        weight *= 2;
        if (weight > 0x10000000)
        {
            weight >>= 24;
            std::ranges::for_each(counts, [](uint32_t& count) { count >>= 24; });
        }
        const uint32_t count = weight + (place < 4 ? counts[place] : 0);
        size_t target = place;
        for (; target > 0 && (target > 3 || count >= counts[target - 1]); --target)
        {
            letters[target] = letters[target - 1];
            if (target < 4)
            {
                counts[target] = counts[target - 1];
            }
        }
        letters[target] = letter;
        counts[target] = count;
    }
    writePlain(0);
    return answers.Finish();
}

// --- Ink ------------------------------------------------------------------------------------------------------------

namespace
{

// The kinds of numbers and pieces have the same order as in the description of the format.
enum
{
    Kind,
    PageSize,
    Index,
    Width,
    Height,
    WidthDifference,
    HeightDifference,
    Column,
    Row,
    ColumnInLine,
    RowInLine,
    ColumnOfLine,
    RowOfLine,
    CommonShapes = 15,
};

int WidthOf(const Rows& shape)
{
    return shape.empty() ? 0 : static_cast<int>(shape[0].size());
}

int HeightOf(const Rows& shape)
{
    return static_cast<int>(shape.size());
}

bool IsBlack(const Rows& shape, int x, int y)
{
    return y >= 0 && y < HeightOf(shape) && x >= 0 && x < WidthOf(shape) &&
           shape[static_cast<size_t>(y)][static_cast<size_t>(x)] == '#';
}

} // namespace

InkWriter::InkWriter(int width, int height, int common) : m_width(width), m_height(height), m_shapes(common)
{
    if (common > 0)
    {
        WriteNumber(Kind, 9, 0, 11);
        WriteNumber(CommonShapes, common, 0, kLargest);
    }
    WriteNumber(Kind, 0, 0, 11);
    WriteNumber(PageSize, width, 0, kLargest);
    WriteNumber(PageSize, height, 0, kLargest);
    m_answers.Write(false, m_isRefined);
    m_lineBottom = height;
    m_bottom = height;
}

void InkWriter::WriteNumber(size_t kind, int number, int smallest, int largest)
{
    uint32_t* next = &m_first[kind];
    const auto isAtLeast = [&](int border) {
        if (*next == 0)
        {
            m_questions.emplace_back();
            *next = static_cast<uint32_t>(m_questions.size());
        }
        Question& question = m_questions[*next - 1];
        const bool answer = number >= border;
        if (smallest < border && largest >= border)
        {
            m_answers.Write(answer, question.memory);
        }
        next = answer ? &question.yes : &question.no;
        return answer;
    };
    if (!isAtLeast(0))
    {
        number = -number - 1;
        std::swap(smallest, largest);
        smallest = -smallest - 1;
        largest = -largest - 1;
    }
    int found = 0;
    int count = 1;
    while (isAtLeast(found + count))
    {
        found += count;
        count *= 2;
    }
    while (count > 1)
    {
        count /= 2;
        found += isAtLeast(found + count) ? count : 0;
    }
}

void InkWriter::WriteShape(const Rows& shape)
{
    WriteNumber(Width, WidthOf(shape), 0, kLargest);
    WriteNumber(Height, HeightOf(shape), 0, kLargest);
    for (int y = 0; y < HeightOf(shape); ++y)
    {
        for (int x = 0; x < WidthOf(shape); ++x)
        {
            size_t around = 0;
            for (const auto& [right, down] : std::vector<std::pair<int, int>>{
                     {-1, -2}, {0, -2}, {1, -2}, {-2, -1}, {-1, -1}, {0, -1}, {1, -1}, {2, -1}, {-2, 0}, {-1, 0}})
            {
                around = around << 1 | (IsBlack(shape, x + right, y + down) ? 1 : 0);
            }
            m_answers.Write(IsBlack(shape, x, y), m_direct[around]);
        }
    }
}

void InkWriter::Place(const Rows& shape, int left, int top, bool isInLine)
{
    // Everything is counted from 1, and from the bottom.
    const int first = left + 1;
    const int last = first + WidthOf(shape) - 1;
    const int highest = m_height - top;
    const int lowest = highest - HeightOf(shape) + 1;
    m_answers.Write(!isInLine, m_isNewLine);
    if (isInLine)
    {
        WriteNumber(ColumnInLine, first - m_right, kLowest, kLargest);
        WriteNumber(RowInLine, lowest - m_bottom, kLowest, kLargest);
    }
    else
    {
        WriteNumber(ColumnOfLine, first - m_lineLeft, kLowest, kLargest);
        WriteNumber(RowOfLine, highest - m_lineBottom, kLowest, kLargest);
        m_lineLeft = first;
        m_lineBottom = lowest;
        m_bottom = lowest;
    }
    m_right = last;
}

void InkWriter::Add(const Rows& shape, int left, int top, bool isOnPage)
{
    WriteNumber(Kind, isOnPage ? 1 : 2, 0, 11);
    WriteShape(shape);
    ++m_shapes;
    if (isOnPage)
    {
        Place(shape, left, top, false);
    }
}

void InkWriter::AddChanged(int other, const Rows& before, const Rows& shape, int left, int top)
{
    WriteNumber(Kind, 6, 0, 11);
    WriteNumber(Index, other, 0, m_shapes - 1);
    WriteNumber(WidthDifference, WidthOf(shape) - WidthOf(before), kLowest, kLargest);
    WriteNumber(HeightDifference, HeightOf(shape) - HeightOf(before), kLowest, kLargest);
    const int right = (WidthOf(before) - 1) / 2 - (WidthOf(shape) - 1) / 2;
    const int down = HeightOf(before) / 2 - HeightOf(shape) / 2;
    for (int y = 0; y < HeightOf(shape); ++y)
    {
        for (int x = 0; x < WidthOf(shape); ++x)
        {
            size_t around = 0;
            for (const auto& [across, below] : std::vector<std::pair<int, int>>{{-1, -1}, {0, -1}, {1, -1}, {-1, 0}})
            {
                around = around << 1 | (IsBlack(shape, x + across, y + below) ? 1 : 0);
            }
            for (const auto& [across, below] :
                 std::vector<std::pair<int, int>>{{0, -1}, {-1, 0}, {0, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}})
            {
                around = around << 1 | (IsBlack(before, x + right + across, y + down + below) ? 1 : 0);
            }
            m_answers.Write(IsBlack(shape, x, y), m_changed[around]);
        }
    }
    Place(shape, left, top, false);
}

void InkWriter::AddSame(int number, const Rows& shape, int left, int top, bool isInLine)
{
    WriteNumber(Kind, 7, 0, 11);
    WriteNumber(Index, number, 0, m_shapes - 1);
    Place(shape, left, top, isInLine);
}

void InkWriter::AddOther(const Rows& shape, int left, int top)
{
    WriteNumber(Kind, 8, 0, 11);
    WriteShape(shape);
    WriteNumber(Column, left + 1, 1, m_width);
    WriteNumber(Row, m_height - top, 1, m_height);
}

std::string InkWriter::Finish()
{
    WriteNumber(Kind, 11, 0, 11);
    return m_answers.Finish();
}

// --- Photos ---------------------------------------------------------------------------------------------------------

namespace
{

// The brightness, or a difference between colours. Only the first number of every block is not 0. All others are
// written, too, but only as a note that they stay 0.
class ChannelWriter
{
public:
    explicit ChannelWriter(std::vector<int> wanted) : m_wanted(std::move(wanted)), m_found(m_wanted.size()) {}

    void WriteBand(AnswerWriter& answers, size_t band)
    {
        const std::span steps = band == 0 ? std::span(m_steps).first(7) : std::span(m_steps).subspan(6 + band, 1);
        for (size_t block = 0; block < m_wanted.size(); ++block)
        {
            if (band == 0)
            {
                WriteFirst(answers, m_wanted[block], m_found[block]);
            }
            else if (IsInUse(steps[0]))
            {
                const int groups = band < 4 ? 1 : band < 7 ? 4 : 0;
                for (int group = 0; group < groups; ++group)
                {
                    answers.Write(false, m_isGroupRead[band]);
                }
                if (groups == 0)
                {
                    answers.Write(false, m_isBlockRead);
                }
            }
        }
        std::ranges::for_each(steps, [](int& step) { step /= 2; });
    }

private:
    static bool IsInUse(int step) { return step > 0 && step < 0x8000; }

    // The first group, in which some numbers have steps of their own
    void WriteFirst(AnswerWriter& answers, int wanted, int& found)
    {
        const int step = m_steps[0];
        int others = 0;
        for (size_t number = 1; number < 16; ++number)
        {
            others += IsInUse(m_steps[number < 4 ? number : 3 + number / 4]) ? 1 : 0;
        }
        const bool isActive = found != 0;
        const bool isBegin = !isActive && step > 0 && std::abs(wanted) >= step;
        if (!isActive ? step > 0 || others > 0 : others > 0)
        {
            answers.Write(isBegin, isActive && step > 0 ? m_hasOthers : m_isGroupRead[0]);
        }
        if (isBegin)
        {
            answers.Write(true, m_isNumberThere[static_cast<size_t>(std::min(others + 1, 7))]);
            answers.WriteInPhoto(wanted < 0);
            for (int i = 0; i < others; ++i)
            {
                answers.Write(false, m_isNumberThere[0]);
            }
            found = step + step / 2 - step / 8;
        }
        if (isActive && step > 0)
        {
            const bool isSecond = found <= 3 * step;
            found += isSecond ? step / 4 : 0;
            const bool isLarger = std::abs(wanted) >= found;
            if (isSecond)
            {
                answers.Write(isLarger, m_isLarger);
            }
            else
            {
                answers.WriteInPhoto(isLarger);
            }
            found += isLarger ? step / 2 : step / 2 - step;
        }
    }

    using Memory = AnswerWriter::Memory;

    std::vector<int> m_wanted;
    std::vector<int> m_found; // so far, without the sign
    std::array<int, 16> m_steps = {0x4000,  0x8000,  0x8000,  0x10000, 0x10000, 0x10000, 0x20000, 0x20000,
                                   0x20000, 0x40000, 0x40000, 0x40000, 0x80000, 0x40000, 0x40000, 0x80000};
    std::array<Memory, 10> m_isGroupRead{};
    Memory m_hasOthers = 0; // the same, if the first number is there already
    Memory m_isBlockRead = 0;
    std::array<Memory, 8> m_isNumberThere{};
    Memory m_isLarger = 0;
};

} // namespace

std::string MakeScannedPhoto(int width, int height, const std::vector<uint32_t>& colors)
{
    // The other way round: red = light + 3/2 b, green = light - a/4 - 3/4 b, blue = light + 7/4 a. There are six bits
    // behind the point.
    std::array<std::vector<int>, 3> wanted;
    for (const uint32_t color : colors)
    {
        const float red = static_cast<float>(color >> 16 & 255);
        const float green = static_cast<float>(color >> 8 & 255);
        const float blue = static_cast<float>(color & 255);
        const float light = (7 * red + 14 * green + 2 * blue) / 23;
        wanted[0].push_back(static_cast<int>((light - 128) * 64));
        wanted[1].push_back(static_cast<int>((blue - light) * 64 * 4 / 7));
        wanted[2].push_back(static_cast<int>((red - light) * 64 * 2 / 3));
    }
    std::vector<ChannelWriter> channels(wanted.begin(), wanted.end());
    AnswerWriter answers;
    constexpr size_t kBands = 121;
    for (size_t i = 0; i < kBands; ++i)
    {
        for (ChannelWriter& channel : channels)
        {
            channel.WriteBand(answers, i % 10);
        }
    }
    const std::string head = std::string("\0", 1) + static_cast<char>(kBands) + "\1\2";
    return head + Number(static_cast<uint32_t>(width), 2) + Number(static_cast<uint32_t>(height), 2) + "\x80" +
           answers.Finish();
}

// --- Files ----------------------------------------------------------------------------------------------------------

std::string MakePiece(const std::string& name, const std::string& content)
{
    return name + Number(static_cast<uint32_t>(content.size()), 4) + content + std::string(content.size() % 2, '\0');
}

std::string MakePageInfo(int width, int height, char turn)
{
    return MakePiece("INFO", Number(static_cast<uint32_t>(width), 2) + Number(static_cast<uint32_t>(height), 2) +
                                 std::string("\x1a\0\x2c\x01\x16", 5) + turn);
}

} // namespace lctest
