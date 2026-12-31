#include "pch.h"

#include "image/djvu_layers.h"
#include "office/bytes.h"

#include <algorithm>
#include <bit>
#include <deque>

namespace lc
{
namespace
{

// --- Ink ------------------------------------------------------------------------------------------------------------

// 11: shapes that are compared with what was there before
class InkReader
{
public:
    InkReader(Bytes data, const InkShapes& common, PlaceInk place)
        : m_answers(data), m_place(std::move(place)), m_common(common)
    {
    }

    // Everything that can be used again
    const InkShapes& Shapes() const noexcept { return m_shapes; }

    void Read()
    {
        constexpr int kMostPieces = 2'000'000;
        for (int i = 0; i < kMostPieces && ReadPiece() && !m_answers.IsBehindEnd(); ++i)
        {
        }
    }

private:
    static constexpr int kLargest = 262'142;
    static constexpr int kLowest = -262'143;

    // Every kind of number has questions of its own.
    enum Number : uint8_t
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
        RemarkLength,
        RemarkLetter,
        CommonShapes,
        NumberCount,
    };

    // A question about a number, and the next ones after both answers. 0 if nobody has asked them yet.
    struct Question
    {
        AnswerReader::Memory memory = 0;
        uint32_t yes = 0;
        uint32_t no = 0;
    };

    // Is it 0 or more? Is it 1 or more, 3 or more, 7 or more? As soon as it is between two of them, the middle is
    // asked, and so on. What is clear from the possible numbers is not asked.
    int ReadNumber(Number kind, int smallest, int largest)
    {
        uint32_t* next = &m_first[kind];
        const auto isAtLeast = [&](int border) {
            if (*next == 0)
            {
                m_questions.emplace_back();
                *next = static_cast<uint32_t>(m_questions.size());
            }
            Question& question = m_questions[*next - 1];
            const bool answer = smallest >= border || (largest >= border && m_answers.Read(question.memory));
            next = answer ? &question.yes : &question.no;
            return answer;
        };
        const bool isNegative = !isAtLeast(0);
        if (isNegative)
        {
            smallest = std::exchange(largest, -smallest - 1);
            smallest = -smallest - 1;
        }
        int number = 0;
        int count = 1;
        while (isAtLeast(number + count))
        {
            number += count;
            count *= 2;
        }
        while (count > 1)
        {
            count /= 2;
            number += isAtLeast(number + count) ? count : 0;
        }
        return isNegative ? -number - 1 : number;
    }

    void ForgetNumbers()
    {
        m_first = {};
        m_questions.clear();
    }

    // False at the end
    bool ReadPiece()
    {
        enum
        {
            Begin,
            NewOnPageAndLater,
            NewForLater,
            NewOnPage,
            ChangedOnPageAndLater,
            ChangedForLater,
            ChangedOnPage,
            Same,
            NoLetter,
            CommonOrForget,
            Remark,
            End,
        };
        const int kind = ReadNumber(Kind, Begin, End);
        switch (kind)
        {
        case Begin:
            m_pageWidth = ReadNumber(PageSize, 0, kLargest);
            m_pageHeight = ReadNumber(PageSize, 0, kLargest);
            m_answers.Read(m_isRefined);
            m_line = {.right = 0, .bottoms = {m_pageHeight, m_pageHeight, m_pageHeight}};
            m_lineLeft = 0;
            m_lineBottom = m_pageHeight;
            m_hasBegun = true;
            return true;
        case NewOnPageAndLater:
        case NewForLater:
        case NewOnPage:
        case NoLetter:
        {
            const int width = ReadNumber(Width, 0, kLargest);
            const int height = ReadNumber(Height, 0, kLargest);
            const InkShape shape = ReadShape(width, height);
            if (kind == NoLetter)
            {
                Require(m_hasBegun);
                const int left = ReadNumber(Column, 1, std::max(m_pageWidth, 1));
                const int top = ReadNumber(Row, 1, std::max(m_pageHeight, 1));
                Place(shape, left, top - height + 1);
                return true;
            }
            Finish(shape, kind != NewForLater, kind != NewOnPage);
            return true;
        }
        case ChangedOnPageAndLater:
        case ChangedForLater:
        case ChangedOnPage:
        {
            const InkShape& other = FindShape();
            const int width = other.width + ReadNumber(WidthDifference, kLowest, kLargest);
            const int height = other.height + ReadNumber(HeightDifference, kLowest, kLargest);
            const InkShape shape = ReadChangedShape(width, height, other);
            Finish(shape, kind != ChangedForLater, kind != ChangedOnPage);
            return true;
        }
        case Same:
            PlaceInLine(FindShape());
            return true;
        case CommonOrForget:
            if (m_hasBegun)
            {
                ForgetNumbers();
                return true;
            }
            // Without them, all letters would be other ones.
            Require(ReadNumber(CommonShapes, 0, kLargest) == static_cast<int>(m_common.size()));
            m_shapes = m_common;
            return true;
        case Remark:
        {
            const int length = ReadNumber(RemarkLength, 0, kLargest);
            for (int i = 0; i < length && !m_answers.IsBehindEnd(); ++i)
            {
                ReadNumber(RemarkLetter, 0, 255);
            }
            return true;
        }
        default:
            return false;
        }
    }

    const InkShape& FindShape()
    {
        Require(!m_shapes.empty());
        return *m_shapes[ReadNumber(Index, 0, static_cast<int>(m_shapes.size()) - 1)];
    }

    InkShape MakeShape(int width, int height)
    {
        constexpr int64_t kMostPixels = 400'000'000; // of all of them together
        Require(width >= 0 && height >= 0);
        m_pixels += int64_t{width} * height;
        Require(m_pixels <= kMostPixels);
        return {width, height, std::vector<uint8_t>(static_cast<size_t>(width) * static_cast<size_t>(height))};
    }

    // Every pixel depends on ten others, two rows above, one row above, and on the left.
    InkShape ReadShape(int width, int height)
    {
        InkShape shape = MakeShape(width, height);
        for (int y = 0; y < height && !m_answers.IsBehindEnd(); ++y)
        {
            uint32_t highest = (shape.IsBlack(0, y - 2) ? 2 : 0) | (shape.IsBlack(1, y - 2) ? 1 : 0);
            uint32_t above = (shape.IsBlack(0, y - 1) ? 4 : 0) | (shape.IsBlack(1, y - 1) ? 2 : 0) |
                             (shape.IsBlack(2, y - 1) ? 1 : 0);
            uint32_t left = 0;
            uint8_t* const row = shape.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(width);
            for (int x = 0; x < width; ++x)
            {
                const bool isBlack = m_answers.Read(m_direct[highest << 7 | above << 2 | left]);
                row[x] = isBlack ? 1 : 0;
                highest = (highest << 1 & 7) | (shape.IsBlack(x + 2, y - 2) ? 1 : 0);
                above = (above << 1 & 31) | (shape.IsBlack(x + 3, y - 1) ? 1 : 0);
                left = (left << 1 & 3) | row[x];
            }
        }
        return shape;
    }

    // Every pixel depends on four others, and on seven of a letter that looks nearly the same.
    InkShape ReadChangedShape(int width, int height, const InkShape& other)
    {
        InkShape shape = MakeShape(width, height);
        // Their middles are at the same place.
        const int right = (other.width - 1) / 2 - (width - 1) / 2;
        const int down = other.height / 2 - height / 2;
        for (int y = 0; y < height && !m_answers.IsBehindEnd(); ++y)
        {
            uint8_t* const row = shape.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(width);
            for (int x = 0; x < width; ++x)
            {
                const int there = x + right;
                const int level = y + down;
                uint32_t around = 0;
                for (const bool isBlack :
                     {shape.IsBlack(x - 1, y - 1), shape.IsBlack(x, y - 1), shape.IsBlack(x + 1, y - 1),
                      shape.IsBlack(x - 1, y), other.IsBlack(there, level - 1), other.IsBlack(there - 1, level),
                      other.IsBlack(there, level), other.IsBlack(there + 1, level), other.IsBlack(there - 1, level + 1),
                      other.IsBlack(there, level + 1), other.IsBlack(there + 1, level + 1)})
                {
                    around = around << 1 | (isBlack ? 1 : 0);
                }
                row[x] = m_answers.Read(m_changed[around]) ? 1 : 0;
            }
        }
        return shape;
    }

    void Finish(const InkShape& shape, bool isOnPage, bool isForLater)
    {
        if (isOnPage)
        {
            PlaceInLine(shape);
        }
        if (isForLater)
        {
            m_shapes.push_back(std::make_shared<const InkShape>(Cut(shape)));
        }
    }

    // Without empty rows and columns at the edges
    static InkShape Cut(const InkShape& shape)
    {
        int left = shape.width;
        int right = -1;
        int top = shape.height;
        int bottom = -1;
        for (int y = 0; y < shape.height; ++y)
        {
            for (int x = 0; x < shape.width; ++x)
            {
                if (shape.IsBlack(x, y))
                {
                    left = std::min(left, x);
                    right = std::max(right, x);
                    top = std::min(top, y);
                    bottom = y;
                }
            }
        }
        if (right < 0)
        {
            return {};
        }
        InkShape cut{right - left + 1, bottom - top + 1, {}};
        for (int y = top; y <= bottom; ++y)
        {
            const auto row = shape.pixels.begin() + ptrdiff_t{y} * shape.width;
            cut.pixels.insert(cut.pixels.end(), row + left, row + right + 1);
        }
        return cut;
    }

    // 11.5.8: a letter is beside the last one, or it is the first one of a new line. Rows are counted from the bottom.
    void PlaceInLine(const InkShape& shape)
    {
        Require(m_hasBegun);
        int left = 0;
        int bottom = 0;
        if (m_answers.Read(m_isNewLine))
        {
            left = m_lineLeft + ReadNumber(ColumnOfLine, kLowest, kLargest);
            bottom = m_lineBottom + ReadNumber(RowOfLine, kLowest, kLargest) - shape.height + 1;
            m_lineLeft = left;
            m_lineBottom = bottom;
            m_line.bottoms = {bottom, bottom, bottom};
        }
        else
        {
            left = m_line.right + ReadNumber(ColumnInLine, kLowest, kLargest);
            // Letters stand on a line. Three of them know better where it is than one.
            std::array<int, 3> bottoms = m_line.bottoms;
            std::ranges::sort(bottoms);
            bottom = bottoms[1] + ReadNumber(RowInLine, kLowest, kLargest);
            m_line.bottoms = {m_line.bottoms[1], m_line.bottoms[2], bottom};
        }
        constexpr int kFarthest = 1 << 28;
        Require(std::abs(left) < kFarthest && std::abs(bottom) < kFarthest);
        m_line.right = left + shape.width - 1;
        Place(shape, left, bottom);
    }

    void Place(const InkShape& shape, int left, int bottom) const
    {
        m_place(shape, left - 1, m_pageHeight - bottom + 1 - shape.height);
    }

    struct Line
    {
        int right = 0;                // of the last letter
        std::array<int, 3> bottoms{}; // of the last ones
    };

    AnswerReader m_answers;
    PlaceInk m_place;
    const InkShapes& m_common;
    InkShapes m_shapes; // The first ones are the common ones, if somebody needs them.
    int64_t m_pixels = 0;
    bool m_hasBegun = false;
    int m_pageWidth = 0;
    int m_pageHeight = 0;
    int m_lineLeft = 0;
    int m_lineBottom = 0;
    Line m_line;
    std::array<uint32_t, NumberCount> m_first{};
    std::deque<Question> m_questions; // which stay where they are when others come
    AnswerReader::Memory m_isRefined = 0;
    AnswerReader::Memory m_isNewLine = 0;
    std::array<AnswerReader::Memory, 1024> m_direct{};
    std::array<AnswerReader::Memory, 2048> m_changed{};
};

} // namespace

InkShapes ReadCommonShapes(std::span<const uint8_t> data, const InkShapes& common)
{
    InkReader reader(data, common, [](const InkShape&, int, int) {});
    reader.Read();
    return reader.Shapes();
}

void ReadInk(std::span<const uint8_t> data, const InkShapes& common, const PlaceInk& place)
{
    InkReader(data, common, place).Read();
}

// --- Photos ---------------------------------------------------------------------------------------------------------

namespace
{

constexpr int kBlock = 32; // pixels in both directions
constexpr int kNumbers = kBlock * kBlock;
constexpr int kGroup = 16; // numbers that belong together
constexpr int kBands =
    10; // The first ones say how everything looks from far away, and the last ones are for the details.

// 10.1: where the groups of a band begin, and how many there are
struct Band
{
    int first = 0;
    int count = 0;
};
constexpr std::array<Band, kBands> kBandGroups = {
    {{0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 4}, {8, 4}, {12, 4}, {16, 16}, {32, 16}, {48, 16}}};

// 10.6.3: the bits of a number tell its row and its column in turns.
constexpr std::array<uint16_t, kNumbers> MakePlaces() noexcept
{
    std::array<uint16_t, kNumbers> places{};
    for (int number = 0; number < kNumbers; ++number)
    {
        int row = 0;
        int column = 0;
        for (int bit = 0; bit < 10; bit += 2)
        {
            column = column << 1 | (number >> bit & 1);
            row = row << 1 | (number >> (bit + 1) & 1);
        }
        places[static_cast<size_t>(number)] = static_cast<uint16_t>(row * kBlock + column);
    }
    return places;
}
constexpr std::array<uint16_t, kNumbers> kPlaces = MakePlaces();

// 10.6.4: puts the details at one scale between what is there already. There are `count` lines, which can be rows or
// columns, and numbers at the same place in neighbouring ones depend on each other.
void AddDetails(int16_t* first, int count, ptrdiff_t distance, int length, ptrdiff_t step) noexcept
{
    const auto numberIn = [&](int line, ptrdiff_t place) -> int {
        return line >= 0 && line < count ? first[line * distance + place] : 0;
    };
    for (int line = 0; line < count; line += 2)
    {
        int16_t* const here = first + line * distance;
        const bool isInside = line >= 3 && line + 3 < count;
        for (int i = 0; i < length; ++i)
        {
            const ptrdiff_t place = i * step;
            const int beside = isInside ? here[place - distance] + here[place + distance]
                                        : numberIn(line - 1, place) + numberIn(line + 1, place);
            const int beyond = isInside ? here[place - 3 * distance] + here[place + 3 * distance]
                                        : numberIn(line - 3, place) + numberIn(line + 3, place);
            here[place] = static_cast<int16_t>(here[place] - ((9 * beside - beyond + 16) >> 5));
        }
    }
    for (int line = 1; line < count; line += 2)
    {
        int16_t* const here = first + line * distance;
        const bool isInside = line >= 3 && line + 3 < count;
        const bool isLast = line + 1 >= count;
        for (int i = 0; i < length; ++i)
        {
            const ptrdiff_t place = i * step;
            const int before = here[place - distance];
            const int beside = isLast ? 2 * before : before + here[place + distance];
            const int change = isInside
                                   ? (9 * beside - here[place - 3 * distance] - here[place + 3 * distance] + 8) >> 4
                                   : (beside + 1) >> 1;
            here[place] = static_cast<int16_t>(here[place] + change);
        }
    }
}

} // namespace

// The brightness, or one of two differences between colours
class ScannedPhoto::Channel
{
public:
    Channel(int width, int height)
        : m_width(width), m_height(height), m_columns((width + kBlock - 1) / kBlock),
          m_rows((height + kBlock - 1) / kBlock),
          m_places(static_cast<size_t>(m_columns) * static_cast<size_t>(m_rows) * kGroups), m_groups(1)
    {
    }

    // 10.5: one more bit for all numbers of a band
    void ReadBand(AnswerReader& answers)
    {
        uint32_t inUse = 0;
        for (int number = 0; number < kGroup; ++number)
        {
            // At first, the steps are larger than all numbers.
            constexpr int kTooLarge = 0x8000;
            const int step = StepOf(number);
            inUse |= (step > 0 && step < kTooLarge ? 1u : 0u) << number;
        }
        for (size_t block = 0; inUse != 0 && block < m_places.size() && !answers.IsBehindEnd(); block += kGroups)
        {
            ReadBlock(answers, block, inUse);
        }
        const std::span steps = m_band == 0 ? std::span(m_steps).first(7) : std::span(m_steps).subspan(6 + m_band, 1);
        std::ranges::for_each(steps, [](int& step) { step /= 2; });
        m_band = (m_band + 1) % kBands;
    }

    // Only one of so many pixels in both directions, which has what belongs to its neighbours as well. Rows go from
    // bottom to top, and there are six bits behind the point.
    std::vector<int16_t> Finish(int finest) const
    {
        const size_t stride = Stride(finest);
        const auto side = static_cast<size_t>(kBlock / finest);
        std::vector<int16_t> values(stride * static_cast<size_t>(m_rows) * side);
        for (size_t block = 0; block < m_places.size() / kGroups; ++block)
        {
            const size_t row = block / static_cast<size_t>(m_columns);
            const size_t column = block % static_cast<size_t>(m_columns);
            int16_t* const corner = &values[(row * stride + column) * side];
            // The first numbers are those that are far away from each other.
            for (size_t i = 0; i < side * side; ++i)
            {
                const Numbers& numbers = m_groups[m_places[block * kGroups + i / kGroup]];
                const int place = kPlaces[i];
                corner[static_cast<size_t>(place / kBlock / finest) * stride + place % kBlock / finest] =
                    numbers[i % kGroup];
            }
        }
        for (int scale = kBlock / 2; scale >= finest; scale /= 2)
        {
            const int columns = (m_width + scale - 1) / scale;
            const int rows = (m_height + scale - 1) / scale;
            const int step = scale / finest;
            const ptrdiff_t down = static_cast<ptrdiff_t>(stride) * step;
            AddDetails(values.data(), rows, down, columns, step);
            for (int row = 0; row < rows; ++row)
            {
                AddDetails(values.data() + row * down, columns, step, 1, 1);
            }
        }
        return values;
    }

    size_t Stride(int finest) const noexcept
    {
        return static_cast<size_t>(m_columns) * static_cast<size_t>(kBlock / finest);
    }

private:
    using Memory = AnswerReader::Memory;
    using Numbers = std::array<int16_t, kGroup>;
    static constexpr size_t kGroups = kNumbers / kGroup; // of a block

    int StepOf(int number) const noexcept
    {
        constexpr std::array<uint8_t, kGroup> kSteps = {0, 1, 2, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6};
        return m_steps[m_band == 0 ? kSteps[static_cast<size_t>(number)] : static_cast<size_t>(6 + m_band)];
    }

    void ReadBlock(AnswerReader& answers, size_t block, uint32_t inUse)
    {
        struct Group
        {
            uint32_t active = 0; // a bit for every number that is not 0 any more
            bool isRead = false;
        };
        const Band band = kBandGroups[static_cast<size_t>(m_band)];
        const size_t first = block + static_cast<size_t>(band.first);
        std::array<Group, kGroup> all;
        const std::span groups = std::span(all).first(static_cast<size_t>(band.count));
        uint32_t active = 0;
        for (size_t i = 0; i < groups.size(); ++i)
        {
            if (const uint32_t place = m_places[first + i])
            {
                for (size_t number = 0; number < kGroup; ++number)
                {
                    groups[i].active |= (m_groups[place][number] != 0 ? 1u : 0u) << number;
                }
                groups[i].active &= inUse;
                active |= groups[i].active;
            }
        }
        // It can be said of many of them together that they stay 0.
        if (groups.size() < kGroup || active != 0 || answers.Read(m_isBlockRead))
        {
            for (size_t i = 0; i < groups.size(); ++i)
            {
                if (groups[i].active != inUse)
                {
                    const size_t question = CountBefore(first + i - block, block) + (active != 0 ? 4 : 0);
                    groups[i].isRead = answers.Read(m_isGroupRead[static_cast<size_t>(m_band)][question]);
                }
            }
        }
        for (size_t i = 0; i < groups.size(); ++i)
        {
            if (groups[i].isRead)
            {
                BeginNumbers(answers, m_places[first + i], inUse & ~groups[i].active, groups[i].active != 0);
            }
        }
        for (size_t i = 0; i < groups.size(); ++i)
        {
            for (uint32_t rest = groups[i].active; rest != 0; rest &= rest - 1)
            {
                const int number = std::countr_zero(rest);
                int16_t& value = m_groups[m_places[first + i]][static_cast<size_t>(number)];
                value = Refine(answers, value, StepOf(number));
            }
        }
    }

    // Four numbers of the band before belong to the same place as a group, only seen from farther away. How many of
    // them are not 0 says something about the group.
    size_t CountBefore(size_t group, size_t block) const noexcept
    {
        if (m_band == 0)
        {
            return 0;
        }
        const size_t number = 4 * group;
        const auto begin = m_groups[m_places[block + number / kGroup]].begin() + number % kGroup;
        const auto count = std::count_if(begin, begin + 4, [](int16_t value) { return value != 0; });
        return std::min<size_t>(static_cast<size_t>(count), 3);
    }

    // Some of those that were 0 get a value.
    void BeginNumbers(AnswerReader& answers, uint32_t& place, uint32_t possible, bool hasOthers)
    {
        int expected = std::popcount(possible);
        for (uint32_t rest = possible; rest != 0; rest &= rest - 1)
        {
            const size_t question = static_cast<size_t>(std::min(expected, 7)) + (hasOthers ? 8 : 0);
            expected = std::max(expected - 1, 0);
            if (answers.Read(m_isNumberThere[question]))
            {
                if (place == 0)
                {
                    place = static_cast<uint32_t>(m_groups.size());
                    m_groups.emplace_back();
                }
                const int number = std::countr_zero(rest);
                const int step = StepOf(number);
                const int value = step + step / 2 - step / 8;
                m_groups[place][static_cast<size_t>(number)] =
                    static_cast<int16_t>(answers.ReadInPhoto() ? -value : value);
                expected = 0;
            }
        }
    }

    int16_t Refine(AnswerReader& answers, int16_t value, int step)
    {
        int size = std::abs(value);
        bool isLarger = false;
        if (size <= 3 * step)
        {
            size += step / 4;
            isLarger = answers.Read(m_isLarger);
        }
        else
        {
            isLarger = answers.ReadInPhoto();
        }
        size += isLarger ? step / 2 : step / 2 - step;
        return static_cast<int16_t>(value > 0 ? size : -size);
    }

    int m_width = 0;
    int m_height = 0;
    int m_columns = 0; // of blocks, which begin at the bottom
    int m_rows = 0;
    std::vector<uint32_t>
        m_places; // Which of the groups below belongs to a place. Most are 0, and so is the first one.
    std::vector<Numbers> m_groups;
    int m_band = 0; // the next one
    std::array<int, 16> m_steps = {0x4000,  0x8000,  0x8000,  0x10000, 0x10000, 0x10000, 0x20000, 0x20000,
                                   0x20000, 0x40000, 0x40000, 0x40000, 0x80000, 0x40000, 0x40000, 0x80000};
    Memory m_isBlockRead = 0;
    std::array<std::array<Memory, 8>, kBands> m_isGroupRead{};
    std::array<Memory, 16> m_isNumberThere{};
    Memory m_isLarger = 0;
};

ScannedPhoto::ScannedPhoto() = default;
ScannedPhoto::~ScannedPhoto() = default;
ScannedPhoto::ScannedPhoto(ScannedPhoto&&) noexcept = default;
ScannedPhoto& ScannedPhoto::operator=(ScannedPhoto&&) noexcept = default;

void ScannedPhoto::Add(std::span<const uint8_t> piece)
{
    const auto number = At<uint8_t>(piece, 0);
    const auto bands = At<uint8_t>(piece, 1);
    size_t head = 2;
    if (number == 0)
    {
        constexpr size_t kLongHead = 9;
        constexpr int64_t kMostPixels = 400'000'000;
        const bool isGrey = (At<uint8_t>(piece, 2) & 0x80) != 0;
        const auto minor = At<uint8_t>(piece, 3);
        m_width = _byteswap_ushort(At<uint16_t>(piece, 4));
        m_height = _byteswap_ushort(At<uint16_t>(piece, 6));
        Require(m_width > 0 && m_height > 0 && int64_t{m_width} * m_height <= kMostPixels);
        m_delay = minor >= 2 ? AtOrZero<uint8_t>(piece, 8) & 0x7f : 0;
        m_channels.assign(isGrey ? 1 : 3, Channel(m_width, m_height));
        head = minor >= 2 ? kLongHead : kLongHead - 1;
    }
    Require(!m_channels.empty());
    AnswerReader answers(piece.subspan(std::min(head, piece.size())));
    for (int band = 0; band < bands; ++band)
    {
        m_channels[0].ReadBand(answers);
        for (size_t i = 1; i < m_channels.size() && m_delay == 0; ++i)
        {
            m_channels[i].ReadBand(answers);
        }
        m_delay = std::max(m_delay - 1, 0);
    }
}

Picture ScannedPhoto::Finish(int width) const
{
    // Nobody needs details that are not seen.
    int finest = 1;
    while (finest < kBlock / 2 && m_width / (2 * finest) >= width)
    {
        finest *= 2;
    }
    Picture picture{.width = (m_width + finest - 1) / finest, .height = (m_height + finest - 1) / finest};
    picture.pixels.resize(size_t{4} * static_cast<size_t>(picture.width) * static_cast<size_t>(picture.height));
    std::vector<std::vector<int16_t>> values;
    for (const Channel& channel : m_channels)
    {
        values.push_back(channel.Finish(finest));
    }
    const auto toByte = [](int value) { return static_cast<uint8_t>(std::clamp(value, 0, 255)); };
    const auto round = [](int16_t value) { return std::clamp((value + 32) >> 6, -128, 127); };
    uint8_t* pixel = picture.pixels.data();
    for (int y = picture.height - 1; y >= 0; --y)
    {
        const size_t begin = static_cast<size_t>(y) * m_channels[0].Stride(finest);
        for (size_t x = 0; x < static_cast<size_t>(picture.width); ++x, pixel += 4)
        {
            const int light = round(values[0][begin + x]);
            pixel[3] = 255;
            if (values.size() < 3)
            {
                pixel[0] = pixel[1] = pixel[2] = toByte(127 - light);
                continue;
            }
            const int blue = round(values[1][begin + x]);
            const int red = round(values[2][begin + x]);
            pixel[0] = toByte(light + 128 + (7 * blue) / 4);
            pixel[1] = toByte(light + 128 - blue / 4 - (3 * red) / 4);
            pixel[2] = toByte(light + 128 + (3 * red) / 2);
        }
    }
    return picture;
}

} // namespace lc
