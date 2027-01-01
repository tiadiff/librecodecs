#include "pch.h"

#include "image/vc5.h"
#include "image/picture.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

#include <wincodec.h>

namespace lc
{
namespace
{

// The average of both greens, how red and blue differ from it, and how the greens differ from each other.
constexpr size_t kChannels = 4;
// Each of them is there in a quarter of its size, and with every level, three bands say what is missing for the next
// size: what changes from left to right, from top to bottom, and in both directions.
constexpr size_t kLevels = 3;
constexpr size_t kBands = 1 + 3 * kLevels;

constexpr int kLogarithmBits = 12; // for a channel
constexpr int kMiddle = 1 << (kLogarithmBits - 1);

using Row = const int16_t*;

int16_t ToPixel(int number) noexcept
{
    return static_cast<int16_t>(
        std::clamp<int>(number, std::numeric_limits<int16_t>::min(), std::numeric_limits<int16_t>::max()));
}

// --- The bands -----------------------------------------------------------------------------------------------------

class BitReader
{
public:
    explicit BitReader(std::span<const uint8_t> data) noexcept : m_data(data) {}

    // The next bits, up to 32, which are not used up by this. After the end, there are zeros.
    uint32_t Peek(int count) noexcept
    {
        while (m_count < count)
        {
            const bool isMissing = m_place == m_data.size();
            m_bits |= isMissing ? 0 : uint64_t{m_data[m_place++]} << (56 - m_count);
            m_missing += isMissing ? 1 : 0;
            m_count += 8;
        }
        return static_cast<uint32_t>(m_bits >> (64 - count));
    }

    void Skip(int count) noexcept
    {
        m_bits <<= count;
        m_count -= count;
    }

    bool IsAtEnd() const noexcept { return m_missing > 8; }

private:
    const std::span<const uint8_t> m_data;
    size_t m_place = 0;
    uint64_t m_bits = 0; // the next one is the highest
    int m_count = 0;
    int m_missing = 0;
};

// What some bits stand for: one number, which is followed by its sign, or some zeros. If it is neither, this is the
// end.
struct Code
{
    uint8_t length = 0;
    int16_t number = 0;
    uint16_t zeros = 0;
};

// All of them in the order of their bits, so that these do not have to be written down. The numbers come from the
// decoder of GoPro (https://github.com/gopro/gpr).
constexpr Code kCodes[] = {
    {1, 0, 1},   {2, 1},     {6, 4},     {10, 14},     {12, 23},  {15, 41},  {17, 54},  {19, 69},     {20, 77},
    {21, 85},    {24, 108},  {25, 237},  {25, 238},    {23, 101}, {25, 172}, {25, 173}, {25, 170},    {25, 171},
    {25, 227},   {25, 162},  {25, 156},  {25, 157},    {25, 243}, {25, 134}, {25, 135}, {25, 136},    {25, 128},
    {25, 129},   {25, 247},  {25, 127},  {25, 178},    {25, 179}, {25, 214}, {25, 118}, {25, 204},    {25, 205},
    {25, 198},   {25, 199},  {25, 245},  {25, 246},    {25, 242}, {25, 244}, {25, 230}, {25, 119},    {25, 193},
    {25, 194},   {25, 186},  {25, 187},  {25, 211},    {25, 190}, {25, 163}, {25, 164}, {25, 220},    {25, 221},
    {25, 216},   {25, 217},  {25, 212},  {25, 213},    {25, 206}, {25, 208}, {25, 209}, {25, 210},    {25, 122},
    {25, 248},   {25, 235},  {25, 148},  {25, 253},    {25, 254}, {25, 123}, {25, 124}, {25, 215},    {25, 117},
    {25, 234},   {25, 236},  {25, 142},  {25, 143},    {25, 153}, {25, 154}, {25, 176}, {25, 177},    {25, 174},
    {25, 175},   {25, 184},  {25, 185},  {25, 240},    {25, 241}, {25, 239}, {25, 141}, {25, 139},    {25, 140},
    {25, 125},   {25, 126},  {25, 130},  {25, 131},    {25, 228}, {25, 229}, {25, 232}, {25, 233},    {25, 132},
    {25, 133},   {25, 137},  {25, 138},  {25, 255},    {26, 116}, {26},      {25, 249}, {25, 250},    {25, 251},
    {25, 252},   {25, 120},  {25, 121},  {25, 222},    {25, 224}, {25, 218}, {25, 219}, {25, 200},    {25, 201},
    {25, 191},   {25, 192},  {25, 149},  {25, 150},    {25, 151}, {25, 152}, {25, 146}, {25, 147},    {25, 144},
    {25, 145},   {25, 165},  {25, 166},  {25, 167},    {25, 168}, {25, 158}, {25, 159}, {25, 223},    {25, 169},
    {25, 207},   {25, 197},  {25, 202},  {25, 203},    {25, 188}, {25, 189}, {25, 225}, {25, 226},    {25, 195},
    {25, 196},   {25, 182},  {25, 183},  {25, 231},    {25, 155}, {25, 160}, {25, 161}, {16, 48},     {14, 36},
    {13, 30},    {11, 19},   {9, 11},    {9, 0, 32},   {10, 15},  {12, 24},  {15, 42},  {18, 62},     {19, 70},
    {22, 94},    {25, 180},  {25, 181},  {24, 109},    {23, 102}, {21, 86},  {20, 78},  {17, 55},     {16, 49},
    {14, 37},    {13, 31},   {12, 25},   {15, 43},     {18, 63},  {19, 71},  {20, 79},  {21, 87},     {21, 88},
    {17, 56},    {16, 50},   {14, 38},   {13, 0, 180}, {7, 6},    {5, 3},    {9, 12},   {11, 20},     {11, 0, 100},
    {10, 0, 60}, {8, 0, 20}, {7, 0, 12}, {8, 9},       {10, 16},  {13, 32},  {15, 44},  {18, 64},     {19, 72},
    {20, 80},    {22, 95},   {22, 96},   {24, 110},    {24, 111}, {23, 103}, {23, 104}, {23, 105},    {17, 57},
    {18, 65},    {19, 73},   {20, 81},   {21, 89},     {22, 97},  {22, 98},  {17, 58},  {14, 39},     {12, 26},
    {11, 21},    {9, 13},    {7, 7},     {6, 5},       {8, 10},   {13, 33},  {16, 51},  {18, 66},     {19, 74},
    {20, 82},    {21, 90},   {21, 91},   {17, 59},     {15, 45},  {16, 52},  {18, 67},  {19, 75},     {20, 83},
    {24, 112},   {24, 113},  {23, 106},  {22, 99},     {21, 92},  {18, 68},  {19, 76},  {20, 84},     {23, 107},
    {24, 114},   {24, 115},  {22, 100},  {21, 93},     {15, 46},  {12, 27},  {13, 34},  {13, 0, 320}, {12, 28},
    {10, 17},    {11, 22},   {14, 40},   {16, 53},     {17, 60},  {17, 61},  {15, 47},  {13, 35},     {12, 29},
    {10, 18},    {7, 8},     {3, 2},
};

class CodeBook
{
public:
    static constexpr int kLongest = 26;

    CodeBook() noexcept
    {
        uint32_t next = 0;
        for (size_t i = 0; i < m_codes.size(); ++i)
        {
            Code code = kCodes[i];
            // High numbers are further apart.
            const double number = code.number;
            code.number = static_cast<int16_t>(number + std::floor(number * number * number * 768 / (255 * 255 * 255)));
            m_codes[i] = code;
            m_starts[i] = next;
            const uint32_t end = next + (1u << (kLongest - code.length));
            if (code.length <= kShort)
            {
                std::fill(m_short.begin() + (next >> (kLongest - kShort)),
                          m_short.begin() + (end >> (kLongest - kShort)), code);
            }
            next = end;
        }
    }

    // Any bits stand for something.
    const Code& Find(uint32_t bits) const noexcept
    {
        const Code& code = m_short[bits >> (kLongest - kShort)];
        if (code.length != 0)
        {
            return code;
        }
        const auto after = std::ranges::upper_bound(m_starts, bits);
        return m_codes[static_cast<size_t>(after - m_starts.begin()) - 1];
    }

private:
    static constexpr int kShort = 12;

    std::array<Code, std::size(kCodes)> m_codes{};
    std::array<uint32_t, std::size(kCodes)> m_starts{};
    std::array<Code, 1 << kShort> m_short{}; // a length of 0 means that there are more bits
};

struct Band
{
    std::span<const uint8_t> data;
    int factor = 0;
    int bits = 16; // for each number of the smallest picture
};

void ReadDifferences(const Band& band, std::span<int16_t> numbers) noexcept
{
    static const CodeBook book;
    BitReader bits(band.data);
    for (size_t i = 0; i < numbers.size() && !bits.IsAtEnd();)
    {
        const Code& code = book.Find(bits.Peek(CodeBook::kLongest));
        bits.Skip(code.length);
        if (code.number == 0)
        {
            if (code.zeros == 0)
            {
                break;
            }
            i += code.zeros;
            continue;
        }
        const int number = code.number * band.factor;
        numbers[i++] = ToPixel(bits.Peek(1) != 0 ? -number : number);
        bits.Skip(1);
    }
}

void ReadSmallest(const Band& band, std::span<int16_t> numbers) noexcept
{
    BitReader bits(band.data);
    for (int16_t& number : numbers)
    {
        number = static_cast<int16_t>(std::min<uint32_t>(bits.Peek(band.bits), std::numeric_limits<int16_t>::max()));
        bits.Skip(band.bits);
    }
}

// --- From one size to the next -------------------------------------------------------------------------------------

// Every number of a smaller picture becomes two. Their average is known, and so is how far they are apart, compared
// with what the numbers next to it would make one expect. How much three of these count for the first and the second
// one:
struct Weights
{
    std::array<int, 3> first;
    std::array<int, 3> second;
};
constexpr Weights kBegin = {{11, -4, 1}, {5, 4, -1}};
constexpr Weights kInside = {{1, 8, -1}, {-1, 8, 1}};
constexpr Weights kEnd = {{-1, 4, 5}, {1, -4, 11}};

const Weights& WeightsAt(int place, int size) noexcept
{
    return place == 0 ? kBegin : place == size - 1 ? kEnd : kInside;
}

int Average(const std::array<int, 3>& weights, int first, int second, int third) noexcept
{
    return (weights[0] * first + weights[1] * second + weights[2] * third + 4) >> 3;
}

void UniteRows(const std::array<Row, 3>& averages, Row differences, const Weights& weights, int16_t* first,
               int16_t* second, int width) noexcept
{
    const Weights fixed = weights;
    for (int x = 0; x < width; ++x)
    {
        const int above = averages[0][x];
        const int middle = averages[1][x];
        const int below = averages[2][x];
        const int difference = differences[x];
        first[x] = ToPixel((Average(fixed.first, above, middle, below) + difference) >> 1);
        second[x] = ToPixel((Average(fixed.second, above, middle, below) - difference) >> 1);
    }
}

void UniteColumns(Row averages, Row differences, int width, bool isReduced, std::span<int16_t> row) noexcept
{
    // To fit into 16 bits, the smaller pictures were made darker.
    const auto finish = [&](int number) {
        constexpr int kHighest = (1 << 14) - 1;
        return isReduced ? ToPixel(number * 2) : static_cast<int16_t>(std::clamp(number >> 1, 0, kHighest));
    };
    for (int x = 0; x < width; ++x)
    {
        const Weights& weights = WeightsAt(x, width);
        const Row three = averages + std::clamp(x - 1, 0, width - 3);
        const size_t place = size_t{2} * x;
        if (place < row.size())
        {
            row[place] = finish(Average(weights.first, three[0], three[1], three[2]) + differences[x]);
        }
        if (place + 1 < row.size())
        {
            row[place + 1] = finish(Average(weights.second, three[0], three[1], three[2]) - differences[x]);
        }
    }
}

struct Plane
{
    int width = 0;
    int height = 0;
    std::vector<int16_t> numbers;

    Plane(int planeWidth, int planeHeight)
        : width(planeWidth), height(planeHeight), numbers(size_t{1} * planeWidth * planeHeight)
    {
    }
    const int16_t* At(int y) const noexcept { return numbers.data() + size_t{1} * y * width; }
};

Plane Enlarge(const Plane& picture, const std::array<Plane, 3>& bands, bool isReduced, int width, int height)
{
    const auto& [across, down, both] = bands;
    Plane result(width, height);
    std::array<std::vector<int16_t>, 4> halves;
    std::ranges::for_each(halves, [&](std::vector<int16_t>& half) { half.resize(static_cast<size_t>(picture.width)); });
    for (int y = 0; y < picture.height; ++y)
    {
        const Weights& weights = WeightsAt(y, picture.height);
        const int top = std::clamp(y - 1, 0, picture.height - 3);
        const auto rowsOf = [&](const Plane& plane) {
            return std::array{plane.At(top), plane.At(top + 1), plane.At(top + 2)};
        };
        UniteRows(rowsOf(picture), down.At(y), weights, halves[0].data(), halves[1].data(), picture.width);
        UniteRows(rowsOf(across), both.At(y), weights, halves[2].data(), halves[3].data(), picture.width);
        for (int i = 0; i < 2 && 2 * y + i < height; ++i)
        {
            const std::span<int16_t> row(result.numbers.data() + size_t{1} * (2 * y + i) * width,
                                         static_cast<size_t>(width));
            UniteColumns(halves[static_cast<size_t>(i)].data(), halves[static_cast<size_t>(2 + i)].data(),
                         picture.width, isReduced, row);
        }
    }
    return result;
}

// --- The file ------------------------------------------------------------------------------------------------------

struct Content
{
    std::array<std::array<Band, kBands>, kChannels> bands;
    std::array<bool, kLevels> isReduced{}; // from the largest to the smallest one
};

// Everything has a number that says what it is, and one that says how much. Those that nobody has to know are negative.
Content FindBands(const Vc5Format& format, std::span<const uint8_t> data)
{
    enum Tag : int
    {
        kChannelCount = 12,
        kBandCount = 14,
        kWidth = 20,
        kHeight = 21,
        kSmallestBits = 35,
        kBand = 48,
        kFactor = 53,
        kChannel = 62,
        kImageFormat = 84,
        kMostBits = 102,
        kPatternWidth = 106,
        kPatternHeight = 107,
        kSamples = 108,
        kReduced = 109,
        kLarge = 0x2000,
        kSmall = 0x4000,
        kLargeBand = 0x6000,
    };
    const auto numberAt = [&](size_t place) { return data[place] << 8 | data[place + 1]; };
    const auto require = [](bool isKnown) { THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, !isKnown); };
    constexpr std::array<uint8_t, 4> kSignature = {'V', 'C', '-', '5'};
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                data.size() < kSignature.size() || !std::ranges::equal(kSignature, data.first(kSignature.size())));

    Content content;
    size_t channel = 0;
    size_t band = 0;
    Band next;
    for (size_t place = kSignature.size(); place + 4 <= data.size();)
    {
        const int tag = std::abs(static_cast<int16_t>(numberAt(place)));
        const bool isOptional = data[place] >= 0x80;
        const int value = numberAt(place + 2);
        place += 4;
        switch (tag)
        {
        case kChannelCount:
            require(value == kChannels);
            break;
        case kBandCount:
            require(value == kBands);
            break;
        case kWidth:
            require(value == format.width);
            break;
        case kHeight:
            require(value == format.height);
            break;
        case kImageFormat:
            require(value == 4); // a mosaic
            break;
        case kPatternWidth:
        case kPatternHeight:
            require(value == 2);
            break;
        case kSamples:
            require(value == 1);
            break;
        case kMostBits:
            require(value == kLogarithmBits);
            break;
        case kChannel:
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, value >= static_cast<int>(kChannels));
            channel = static_cast<size_t>(value);
            break;
        case kBand:
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, value >= static_cast<int>(kBands));
            band = static_cast<size_t>(value);
            break;
        case kFactor:
            next.factor = value;
            break;
        case kSmallestBits:
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, value < 8 || value > 16);
            next.bits = value;
            break;
        case kReduced:
            for (size_t i = 0; i < kLevels; ++i)
            {
                const int shift = value >> (14 - 2 * i) & 3;
                require(shift == 0 || shift == 2);
                content.isReduced[i] = shift == 2;
            }
            break;
        default:
            if ((tag & kLargeBand) == kLargeBand)
            {
                THROW_HR_IF(WINCODEC_ERR_BADIMAGE, channel >= kChannels);
                const size_t size = (size_t{1} * (tag & 0xff) << 16 | static_cast<size_t>(value)) * 4;
                next.data = data.subspan(place, std::min(size, data.size() - place));
                content.bands[channel][band] = next;
                place += next.data.size();
                if (++band == kBands)
                {
                    band = 0;
                    ++channel;
                }
            }
            else if ((tag & kLarge) == 0)
            {
                require(isOptional);
                place += (tag & kSmall) != 0 ? size_t{4} * value : 0;
            }
            break; // the large ones just say that several things belong together
        }
    }
    return content;
}

Plane ReadChannel(const Content& content, size_t channel, int width, int height)
{
    std::array<std::pair<int, int>, kLevels + 1> sizes{
        std::pair(width, height)}; // from the largest to the smallest one
    for (size_t i = 1; i < sizes.size(); ++i)
    {
        sizes[i] = {(sizes[i - 1].first + 1) / 2, (sizes[i - 1].second + 1) / 2};
    }
    const std::array<Band, kBands>& bands = content.bands[channel];
    Plane picture(sizes.back().first, sizes.back().second);
    ReadSmallest(bands[0], picture.numbers);
    size_t next = 1;
    for (size_t level = kLevels; level-- > 0;)
    {
        const Plane empty(picture.width, picture.height);
        std::array<Plane, 3> differences = {empty, empty, empty};
        for (Plane& plane : differences)
        {
            ReadDifferences(bands[next++], plane.numbers);
        }
        picture = Enlarge(picture, differences, content.isReduced[level], sizes[level].first, sizes[level].second);
    }
    return picture;
}

// How much light a number of a channel stands for. Shadows need more of them than bright places.
std::vector<float> LightOfNumbers(int bits)
{
    std::vector<float> light(size_t{1} << kLogarithmBits);
    const double highest = 65535 / std::exp2(16 - bits);
    for (size_t i = 0; i < light.size(); ++i)
    {
        const double share = static_cast<double>(i) / static_cast<double>(light.size() - 1);
        light[i] = static_cast<float>(highest * (std::pow(113, share) - 1) / 112);
    }
    return light;
}

} // namespace

std::vector<float> ReadVc5(const Vc5Format& format, std::span<const uint8_t> data, bool useThreads)
{
    const int width = format.width / 2;
    const int height = format.height / 2;
    constexpr int kSmallest = 3 << kLevels; // at the borders, three numbers are needed
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION,
                format.width % 2 != 0 || format.height % 2 != 0 || width < kSmallest || height < kSmallest);
    const Content content = FindBands(format, data);
    // Without one of them, the colours would be wrong.
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                std::ranges::any_of(content.bands, [](const auto& bands) { return bands.front().data.empty(); }));
    std::array<std::optional<Plane>, kChannels> channels;
    const auto readChannel = [&](int channel) noexcept {
        try
        {
            const auto i = static_cast<size_t>(channel);
            channels[i] = ReadChannel(content, i, width, height);
        }
        CATCH_LOG();
    };
    std::vector<float> numbers(size_t{1} * format.width * format.height);
    const std::vector<float> light = LightOfNumbers(format.bits);
    const auto placeOf = [&](auto color) { return static_cast<size_t>(color - format.mosaic.begin()); };
    const size_t red = placeOf(std::ranges::find(format.mosaic, 0));
    const size_t blue = placeOf(std::ranges::find(format.mosaic, 2));
    const auto firstGreen = std::ranges::find(format.mosaic, 1);
    const size_t secondGreen = placeOf(std::find(firstGreen + 1, format.mosaic.end(), 1));
    THROW_HR_IF(E_INVALIDARG, std::max({red, blue, secondGreen}) >= format.mosaic.size());
    const std::array<size_t, 4> places = {red, placeOf(firstGreen), secondGreen, blue};
    const auto combine = [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            float* target = numbers.data() + size_t{2} * y * format.width;
            std::array<Row, kChannels> rows;
            std::ranges::transform(channels, rows.begin(), [&](const auto& plane) { return plane->At(y); });
            for (int x = 0; x < width; ++x)
            {
                const int average = rows[0][x];
                const int greens = rows[3][x] - kMiddle;
                const std::array<int, 4> colors = {
                    average + 2 * (rows[1][x] - kMiddle),
                    average + greens,
                    average - greens,
                    average + 2 * (rows[2][x] - kMiddle),
                };
                for (size_t i = 0; i < colors.size(); ++i)
                {
                    const size_t place = places[i];
                    target[place / 2 * format.width + size_t{2} * x + place % 2] =
                        light[static_cast<size_t>(std::clamp(colors[i], 0, static_cast<int>(light.size()) - 1))];
                }
            }
        }
    };
    const auto isMissing = [&] {
        return std::ranges::any_of(channels, [](const auto& channel) { return !channel.has_value(); });
    };
    if (useThreads)
    {
        WorkOnParts(static_cast<int>(kChannels), readChannel);
        THROW_HR_IF(E_OUTOFMEMORY, isMissing());
        WorkOnRows(height, combine);
        return numbers;
    }
    for (int channel = 0; channel < static_cast<int>(kChannels); ++channel)
    {
        readChannel(channel);
    }
    THROW_HR_IF(E_OUTOFMEMORY, isMissing());
    combine(0, height);
    return numbers;
}

} // namespace lc
