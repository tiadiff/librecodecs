#include "pch.h"

#include "image/negative.h"
#include "image/color_matrix.h"
#include "image/light.h"
#include "image/picture.h"

#include <atomic>
#include <cmath>
#include <thread>

#include <wincodec.h>

namespace lc
{
namespace
{

enum Tag : uint16_t
{
    kImageWidth = 256,
    kImageLength = 257,
    kBitsPerSample = 258,
    kCompression = 259,
    kPhotometric = 262,
    kStripOffsets = 273,
    kSamplesPerPixel = 277,
    kRowsPerStrip = 278,
    kStripByteCounts = 279,
    kPlanarConfiguration = 284,
    kTileWidth = 322,
    kTileLength = 323,
    kTileOffsets = 324,
    kTileByteCounts = 325,
    kMosaicSize = 33421,
    kMosaic = 33422,
    kLinearizationTable = 50712,
    kBlackLevelRepeat = 50713,
    kBlackLevel = 50714,
    kWhiteLevel = 50717,
    kCropOrigin = 50719,
    kCropSize = 50720,
    kColorMatrix1 = 50721,
    kColorMatrix2 = 50722,
    kCalibration1 = 50723,
    kCalibration2 = 50724,
    kAnalogBalance = 50727,
    kNeutral = 50728,
    kWhitePlace = 50729,
    kBaselineExposure = 50730,
    kIlluminant1 = 50778,
    kIlluminant2 = 50779,
    kActiveArea = 50829,
    kToneCurve = 50940,
    kForwardMatrix1 = 50964,
    kForwardMatrix2 = 50965,
    kRowInterleave = 50975,
    kOpcodes2 = 51009,
    kExposureOffset = 51109,
    kLocalTones = 52525,
    kColumnInterleave = 52547,
};

constexpr int kColorFilterArray = 32803;
constexpr int kLinearRaw = 34892;

constexpr int kLargestSide = 65535;
constexpr int64_t kMostPixels = int64_t{1} << 29; // more than any camera puts together from several shots
constexpr size_t kMostPieces = 1 << 20;
constexpr size_t kMostGains = 16;
constexpr unsigned kMostThreads = 8;
constexpr float kBrightest = 65535; // of what is kept in 16 bits

constexpr Vector kDaylight = {0.9642, 1.0, 0.8249}; // of the white D50
constexpr size_t kCurvePoints = 4097;

void Require(bool isKnown)
{
    THROW_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, !isKnown);
}

// Reads the numbers of what TIFF does not know the structure of.
class NumberReader
{
public:
    NumberReader(std::span<const uint8_t> data, bool isLittleEndian) noexcept
        : m_data(data), m_isLittleEndian(isLittleEndian)
    {
    }

    uint32_t Whole() { return static_cast<uint32_t>(Bits(4)); }
    float Float() { return std::bit_cast<float>(static_cast<uint32_t>(Bits(4))); }
    double Double() { return std::bit_cast<double>(Bits(8)); }
    // A number that would make no sense if it was very high.
    int Count(int most = 65535)
    {
        const uint32_t number = Whole();
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, number > static_cast<uint32_t>(most));
        return static_cast<int>(number);
    }
    std::vector<float> Floats(size_t count)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, count > m_data.size() / 4);
        std::vector<float> numbers(count);
        std::ranges::generate(numbers, [&] {
            const float number = Float();
            return number >= 0 ? std::min(number, 1e6f) : 0; // what is not a number is nothing
        });
        return numbers;
    }
    std::span<const uint8_t> Bytes(size_t size)
    {
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, size > m_data.size());
        const auto bytes = m_data.first(size);
        m_data = m_data.subspan(size);
        return bytes;
    }

private:
    uint64_t Bits(size_t size)
    {
        uint64_t number = 0;
        const auto bytes = Bytes(size);
        for (size_t i = 0; i < size; ++i)
        {
            number = number << 8 | bytes[m_isLittleEndian ? size - 1 - i : i];
        }
        return number;
    }

    std::span<const uint8_t> m_data;
    const bool m_isLittleEndian;
};

// How warm the light is that Exif has a number for, in Kelvin.
double TemperatureOf(int light) noexcept
{
    switch (light)
    {
    case 3:  // bulbs
    case 17: // standard light A
        return 2850;
    case 24: // in a studio
        return 3200;
    case 23: // D50
        return 5000;
    case 1:  // the sun
    case 4:  // flash
    case 9:  // fine weather
    case 18: // standard light B
    case 20: // D55
        return 5500;
    case 10: // clouds
    case 19: // standard light C
    case 21: // D65
        return 6500;
    case 11: // shade
    case 22: // D75
        return 7500;
    case 12: // the rest are fluorescent lamps
        return 6400;
    case 13:
        return 5050;
    case 2:
    case 14:
        return 4150;
    case 15:
        return 3525;
    case 16:
        return 2925;
    default:
        return 0; // unknown
    }
}

// The same for a place in the diagram of all colours, with the formula of McCamy.
double TemperatureOf(double x, double y) noexcept
{
    const double n = (x - 0.3320) / (0.1858 - y);
    return ((449 * n + 3525) * n + 6823.3) * n + 5520.33;
}

float Mix(float first, float second, float shareOfSecond) noexcept
{
    return first + (second - first) * shareOfSecond;
}

Matrix Mix(const Matrix& first, const Matrix& second, double share) noexcept
{
    Matrix result{};
    for (size_t i = 0; i < result.size(); ++i)
    {
        result[i] = first[i] * share + second[i] * (1 - share);
    }
    return result;
}

std::array<float, 9> ToFloats(const Matrix& matrix) noexcept
{
    std::array<float, 9> result{};
    std::ranges::transform(matrix, result.begin(), [](double element) { return static_cast<float>(element); });
    return result;
}

// Between which two of several points a place is, and how close to the second one.
struct Between
{
    int first = 0;
    int second = 0;
    float share = 0;

    template <typename Number>
    Between(Number place, int points) noexcept
    {
        const Number inside = place > 0 ? std::min(place, static_cast<Number>(points - 1)) : 0;
        first = static_cast<int>(inside);
        second = std::min(first + 1, points - 1);
        share = static_cast<float>(inside - static_cast<Number>(first));
    }
};

// What photos usually look like when a file does not say it: brighter than the numbers, and with deep shadows.
std::vector<float> UsualCurve(size_t points)
{
    std::vector<float> curve(points);
    for (size_t i = 0; i < points; ++i)
    {
        constexpr float kBrightening = 2.6f;
        constexpr float kShadow = 0.004f;
        const float light = static_cast<float>(i) / static_cast<float>(points - 1);
        const float bright = light * kBrightening / (light * (kBrightening - 1) + 1);
        curve[i] = bright * light / (light + kShadow * (1 - light));
    }
    curve[0] = 0;
    return curve;
}

} // namespace

Negative::Negative(AVIOContext* file, const TiffFile& tiff, const TiffDirectory& photo, const TiffDirectory& picture)
    : m_file(file), m_toScreen(ToFloats(WideToScreen()))
{
    const int photometric = tiff.ReadWholeNumber(picture, kPhotometric);
    Require(photometric == kColorFilterArray || photometric == kLinearRaw);
    m_width = tiff.ReadWholeNumber(picture, kImageWidth);
    m_height = tiff.ReadWholeNumber(picture, kImageLength);
    Require(m_width > 0 && m_height > 0 && m_width <= kLargestSide && m_height <= kLargestSide &&
            int64_t{1} * m_width * m_height <= kMostPixels);
    m_format.channels = tiff.ReadWholeNumber(picture, kSamplesPerPixel, 1);
    Require(m_format.channels == (photometric == kLinearRaw ? 3 : 1));
    Require(m_format.channels == 1 || tiff.ReadWholeNumber(picture, kPlanarConfiguration, 1) == 1);
    if (IsMosaic())
    {
        // Green is there twice, because the eye sees it best.
        constexpr int kUsual[][4] = {{0, 1, 1, 2}, {2, 1, 1, 0}, {1, 0, 2, 1}, {1, 2, 0, 1}};
        const std::vector<uint32_t> size = tiff.ReadWholeNumbers(picture, kMosaicSize);
        const std::vector<uint32_t> colors = tiff.ReadWholeNumbers(picture, kMosaic);
        const auto found = std::ranges::find_if(kUsual, [&](const auto& usual) {
            return std::equal(colors.begin(), colors.end(), std::begin(usual), std::end(usual));
        });
        Require(size == std::vector<uint32_t>{2, 2} && found != std::end(kUsual));
        std::ranges::copy(*found, m_mosaic.colors.begin());
        std::ranges::copy(*found, m_format.mosaic.begin());
    }

    m_active = {.width = m_width, .height = m_height};
    const auto between = [](uint32_t number, int least, int most) {
        return static_cast<int>(std::clamp<int64_t>(number, least, most));
    };
    if (const std::vector<uint32_t> area = tiff.ReadWholeNumbers(picture, kActiveArea); area.size() == 4)
    {
        const int top = between(area[0], 0, m_height - 1);
        const int left = between(area[1], 0, m_width - 1);
        const int bottom = between(area[2], top + 1, m_height);
        const int right = between(area[3], left + 1, m_width);
        m_active = {.left = left, .top = top, .width = right - left, .height = bottom - top};
    }
    m_visible = {.width = m_active.width, .height = m_active.height};
    const std::vector<uint32_t> origin = tiff.ReadWholeNumbers(picture, kCropOrigin);
    const std::vector<uint32_t> size = tiff.ReadWholeNumbers(picture, kCropSize);
    if (origin.size() == 2 && size.size() == 2)
    {
        const int left = between(origin[0], 0, m_active.width - 1);
        const int top = between(origin[1], 0, m_active.height - 1);
        m_visible = {
            .left = left,
            .top = top,
            .width = between(size[0], 1, m_active.width - left),
            .height = between(size[1], 1, m_active.height - top),
        };
    }
    ReadTiles(tiff, picture);
    ReadLevels(tiff, picture);
    ReadColors(tiff, photo);
    ReadTones(tiff, photo, picture);
    try
    {
        ReadGains(tiff, picture);
    }
    CATCH_LOG(); // dark corners are better than no photo
}

Negative::Negative(SensorPicture picture)
    : m_width(picture.width), m_height(picture.height), m_active{.width = picture.width, .height = picture.height},
      m_visible(m_active), m_mosaic(picture.mosaic), m_neutral(picture.neutral),
      m_toWide(ToFloats(Multiply(*Invert(WideToScreen()), picture.toScreen))), m_toScreen(ToFloats(WideToScreen())),
      m_curve(UsualCurve(kCurvePoints)), m_samples{.width = picture.width, .height = picture.height},
      m_isBalanced(picture.isBalanced)
{
    m_format.channels = picture.isMosaic ? 1 : 3;
    THROW_HR_IF(E_INVALIDARG, m_width < 2 || m_height < 2 ||
                                  picture.values.size() != size_t{1} * m_width * m_height * m_format.channels);
    m_samples.values = std::move(picture.values);
}

void Negative::ReadTiles(const TiffFile& tiff, const TiffDirectory& picture)
{
    const auto number = [&](uint16_t tag, int otherwise) {
        return std::min(tiff.ReadWholeNumber(picture, tag, otherwise), kLargestSide);
    };
    m_format.compression = number(kCompression, 1);
    m_format.bits = number(kBitsPerSample, 0);
    m_format.isLittleEndian = tiff.IsLittleEndian();
    m_isTiled = picture.Find(kTileOffsets) != nullptr;
    m_format.width = m_isTiled ? number(kTileWidth, 0) : m_width;
    m_format.height = m_isTiled ? number(kTileLength, 0) : std::min(number(kRowsPerStrip, m_height), m_height);
    Require(m_format.IsKnown());
    constexpr int kMostFields = 8;
    m_rowFields = std::max(1, number(kRowInterleave, 1));
    m_columnFields = std::max(1, number(kColumnInterleave, 1));
    Require(m_rowFields <= kMostFields && m_columnFields <= kMostFields);

    const std::vector<uint32_t> places = tiff.ReadWholeNumbers(picture, m_isTiled ? kTileOffsets : kStripOffsets);
    const std::vector<uint32_t> sizes = tiff.ReadWholeNumbers(picture, m_isTiled ? kTileByteCounts : kStripByteCounts);
    m_piecesInRow = (m_width + m_format.width - 1) / m_format.width;
    const int rows = (m_height + m_format.height - 1) / m_format.height;
    Require(places.size() == sizes.size() && places.size() <= kMostPieces &&
            places.size() >= size_t{1} * m_piecesInRow * rows);
    m_pieces.resize(size_t{1} * m_piecesInRow * rows);
    for (size_t i = 0; i < m_pieces.size(); ++i)
    {
        m_pieces[i] = {.place = places[i], .size = sizes[i]};
    }
}

void Negative::ReadLevels(const TiffFile& tiff, const TiffDirectory& picture)
{
    for (const double value : tiff.ReadNumbers(picture, kLinearizationTable))
    {
        m_linear.push_back(static_cast<float>(value));
    }
    const std::vector<uint32_t> repeat = tiff.ReadWholeNumbers(picture, kBlackLevelRepeat);
    if (repeat.size() == 2 && repeat[0] >= 1 && repeat[1] >= 1 && repeat[0] <= 64 && repeat[1] <= 64)
    {
        m_blackRows = static_cast<int>(repeat[0]);
        m_blackColumns = static_cast<int>(repeat[1]);
    }
    for (const double value : tiff.ReadNumbers(picture, kBlackLevel))
    {
        m_black.push_back(static_cast<float>(value));
    }
    m_black.resize(size_t{1} * m_blackRows * m_blackColumns * m_format.channels, m_black.empty() ? 0 : m_black.back());
    const std::vector<double> white = tiff.ReadNumbers(picture, kWhiteLevel);
    const double highest = m_linear.empty() ? (1 << m_format.bits) - 1 : m_linear.back();
    for (size_t i = 0; i < m_white.size(); ++i)
    {
        m_white[i] = static_cast<float>(white.empty() ? highest : white[std::min(i, white.size() - 1)]);
    }
    if (m_format.DependsOnWhite())
    {
        m_format.bits = std::bit_width(static_cast<unsigned>(std::clamp(m_white[0], 255.0f, 65535.0f)));
    }
}

// The way from the colours of the camera to those the eye sees, as chapter 6 of the specification describes it.
void Negative::ReadColors(const TiffFile& tiff, const TiffDirectory& photo)
{
    const auto matrix = [&](uint16_t tag) -> std::optional<Matrix> {
        const std::vector<double> numbers = tiff.ReadNumbers(photo, tag);
        if (numbers.size() != 9)
        {
            return std::nullopt;
        }
        Matrix result{};
        std::ranges::copy(numbers, result.begin());
        return result;
    };
    const auto vector = [&](uint16_t tag, const Vector& otherwise) {
        const std::vector<double> numbers = tiff.ReadNumbers(photo, tag);
        const bool isValid =
            numbers.size() == 3 && std::ranges::all_of(numbers, [](double number) { return number > 0; });
        return isValid ? Vector{numbers[0], numbers[1], numbers[2]} : otherwise;
    };
    constexpr Matrix kSame = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const auto color1 = matrix(kColorMatrix1);
    Require(color1.has_value());
    const Matrix color2 = matrix(kColorMatrix2).value_or(*color1);
    const Matrix calibration1 = matrix(kCalibration1).value_or(kSame);
    const Matrix calibration2 = matrix(kCalibration2).value_or(calibration1);
    const auto forward1 = matrix(kForwardMatrix1);
    const auto forward2 = matrix(kForwardMatrix2);
    const Matrix balance = Diagonal(vector(kAnalogBalance, {1, 1, 1}));

    // There are two sets of matrices, for warm and for cold light. The scene was somewhere in between.
    const double temperature1 = TemperatureOf(tiff.ReadWholeNumber(photo, kIlluminant1));
    const double temperature2 = TemperatureOf(tiff.ReadWholeNumber(photo, kIlluminant2));
    const auto shareOfFirst = [&](double x, double y) {
        if (temperature1 <= 0 || temperature2 <= 0 || temperature1 == temperature2)
        {
            return 1.0;
        }
        const double temperature = std::clamp(TemperatureOf(x, y), 1500.0, 50000.0);
        const double share = (1 / temperature - 1 / temperature2) / (1 / temperature1 - 1 / temperature2);
        return std::clamp(share, 0.0, 1.0);
    };
    const auto toCamera = [&](double share) {
        return Multiply(balance, Multiply(Mix(calibration1, calibration2, share), Mix(*color1, color2, share)));
    };

    // What is white in the scene is known as the camera sees it, and that depends on the matrix.
    double x = 0.3457;
    double y = 0.3585;
    Vector neutral = vector(kNeutral, {0, 0, 0});
    if (const std::vector<double> place = tiff.ReadNumbers(photo, kWhitePlace);
        neutral[1] == 0 && place.size() == 2 && place[0] > 0 && place[1] > 0)
    {
        x = place[0];
        y = place[1];
        neutral = Multiply(toCamera(shareOfFirst(x, y)), Vector{x / y, 1, (1 - x - y) / y});
    }
    else
    {
        if (neutral[1] == 0)
        {
            neutral = Multiply(toCamera(shareOfFirst(x, y)), kDaylight);
        }
        constexpr int kSteps = 20;
        for (int i = 0; i < kSteps; ++i)
        {
            const auto fromCamera = Invert(toCamera(shareOfFirst(x, y)));
            Require(fromCamera.has_value());
            const Vector white = Multiply(*fromCamera, neutral);
            const double sum = white[0] + white[1] + white[2];
            Require(sum > 0 && white[0] > 0 && white[1] > 0);
            x = white[0] / sum;
            y = white[1] / sum;
        }
    }
    const double brightest = std::ranges::max(neutral);
    Require(std::ranges::min(neutral) > 0);
    for (size_t i = 0; i < neutral.size(); ++i)
    {
        neutral[i] /= brightest;
        m_neutral[i] = static_cast<float>(neutral[i]);
    }

    // From here on, white is 1 in all channels.
    const double share = shareOfFirst(x, y);
    Matrix toEye{};
    if (forward1 || forward2)
    {
        const auto individual = Invert(Multiply(balance, Mix(calibration1, calibration2, share)));
        Require(individual.has_value());
        const Vector reference = Multiply(*individual, neutral);
        Require(reference[0] > 0 && reference[1] > 0 && reference[2] > 0);
        const Matrix forward = Mix(forward1.value_or(*forward2), forward2.value_or(*forward1), share);
        const Matrix scaling = Diagonal({1 / reference[0], 1 / reference[1], 1 / reference[2]});
        toEye = Multiply(forward, Multiply(scaling, Multiply(*individual, Diagonal(neutral))));
    }
    else
    {
        const auto fromCamera = Invert(toCamera(share));
        Require(fromCamera.has_value());
        const Matrix balanced = Multiply(*fromCamera, Diagonal(neutral));
        const Vector white = Multiply(balanced, Vector{1, 1, 1});
        Require(white[1] > 0);
        const Vector same = {white[0] / white[1], 1, white[2] / white[1]};
        toEye = Multiply(AdaptWhite(same, kDaylight), balanced);
        for (double& element : toEye)
        {
            element /= white[1];
        }
    }
    const Matrix wide = Multiply(*Invert(*ToXyz(kWideColors)), toEye);
    Require(std::ranges::all_of(wide, [](double element) { return std::abs(element) < 100; }));
    m_toWide = ToFloats(wide);
}

void Negative::ReadTones(const TiffFile& tiff, const TiffDirectory& photo, const TiffDirectory& picture)
{
    const double exposure =
        tiff.ReadNumber(photo, kBaselineExposure).value_or(0) + tiff.ReadNumber(photo, kExposureOffset).value_or(0);
    m_exposure = static_cast<float>(std::exp2(std::clamp(exposure, -10.0, 10.0)));

    const std::vector<double> points = tiff.ReadNumbers(photo, kToneCurve);
    const bool isValid =
        points.size() >= 4 && points.size() % 2 == 0 && points[0] <= 0 && points[points.size() - 2] >= 1;
    if (!isValid)
    {
        m_curve = UsualCurve(kCurvePoints);
    }
    else
    {
        m_curve.resize(kCurvePoints);
        size_t next = 1;
        for (size_t i = 0; i < kCurvePoints; ++i)
        {
            const double light = static_cast<double>(i) / (kCurvePoints - 1);
            while (next + 1 < points.size() / 2 && points[2 * next] < light)
            {
                ++next;
            }
            const double begin = points[2 * next - 2];
            const double width = points[2 * next] - begin;
            const double share = width > 0 ? std::clamp((light - begin) / width, 0.0, 1.0) : 1;
            const double value = points[2 * next - 1] * (1 - share) + points[2 * next + 1] * share;
            m_curve[i] = static_cast<float>(value > 0 ? std::min(value, 1.0) : 0);
        }
    }

    for (const TiffDirectory* directory : {&picture, &photo})
    {
        const TiffEntry* entry = directory->Find(kLocalTones);
        if (!entry || !m_localTones.values.empty())
        {
            continue;
        }
        const std::vector<uint8_t> data = tiff.ReadBytes(*entry);
        NumberReader reader(data, tiff.IsLittleEndian());
        LocalTones tones;
        tones.rows = reader.Count();
        tones.columns = reader.Count();
        tones.rowSpacing = reader.Double();
        tones.columnSpacing = reader.Double();
        tones.rowOrigin = reader.Double();
        tones.columnOrigin = reader.Double();
        tones.steps = reader.Count();
        std::ranges::generate(tones.weights, [&] { return reader.Float(); });
        const uint64_t size = uint64_t{1} * tones.rows * tones.columns * tones.steps;
        if (size > 0 && size < data.size() && tones.rowSpacing > 0 && tones.columnSpacing > 0)
        {
            tones.values = reader.Floats(static_cast<size_t>(size));
            m_localTones = std::move(tones);
        }
    }
}

// Instructions for what has to be done with the picture. Only the one that matters most is followed.
void Negative::ReadGains(const TiffFile& tiff, const TiffDirectory& picture)
{
    constexpr uint32_t kGainMap = 9;
    const TiffEntry* entry = picture.Find(kOpcodes2);
    if (!entry)
    {
        return;
    }
    const std::vector<uint8_t> data = tiff.ReadBytes(*entry);
    NumberReader list(data, false); // whatever the rest of the file does
    for (uint32_t left = list.Whole(); left > 0 && m_gains.size() < kMostGains; --left)
    {
        const uint32_t name = list.Whole();
        list.Bytes(8); // the version, and whether it may be left out
        const uint32_t size = list.Whole();
        NumberReader reader(list.Bytes(size), false);
        if (name != kGainMap)
        {
            continue;
        }
        Gains gains;
        gains.area.top = reader.Count();
        gains.area.left = reader.Count();
        gains.area.height = std::max(0, reader.Count() - gains.area.top);
        gains.area.width = std::max(0, reader.Count() - gains.area.left);
        gains.plane = reader.Count();
        gains.planes = reader.Count();
        gains.rowStep = std::max(1, reader.Count());
        gains.columnStep = std::max(1, reader.Count());
        gains.rows = reader.Count();
        gains.columns = reader.Count();
        gains.rowSpacing = reader.Double();
        gains.columnSpacing = reader.Double();
        gains.rowOrigin = reader.Double();
        gains.columnOrigin = reader.Double();
        gains.mapPlanes = reader.Count();
        const uint64_t count = uint64_t{1} * gains.rows * gains.columns * gains.mapPlanes;
        if (count > 0 && count < data.size() && gains.rowSpacing > 0 && gains.columnSpacing > 0)
        {
            gains.values = reader.Floats(static_cast<size_t>(count));
            m_gains.push_back(std::move(gains));
        }
    }
}

// Puts the numbers of a tile where they belong, with black at 0 and white at the highest one.
void Negative::StoreTile(Samples& samples, size_t index, std::span<const float> tile) const noexcept
{
    const int channels = m_format.channels;
    const int firstRow = static_cast<int>(index / static_cast<size_t>(m_piecesInRow)) * m_format.height;
    const int firstColumn = static_cast<int>(index % static_cast<size_t>(m_piecesInRow)) * m_format.width;
    // With fields, the first rows of the file are those that are the first ones of a field.
    const auto place = [](int stored, int size, int fields) {
        for (int field = 0; field < fields; ++field)
        {
            const int length = (size + fields - 1 - field) / fields;
            if (stored < length)
            {
                return field + stored * fields;
            }
            stored -= length;
        }
        return size; // outside
    };
    for (int y = 0; y < m_format.height && firstRow + y < m_height; ++y)
    {
        const int row = place(firstRow + y, m_height, m_rowFields) - m_active.top;
        const int storedRow = row / samples.step - samples.firstRow;
        if (row < 0 || row % samples.step != 0 || storedRow < 0 || storedRow >= samples.height)
        {
            continue;
        }
        const float* source = tile.data() + size_t{1} * y * m_format.width * channels;
        uint16_t* target = samples.values.data() + size_t{1} * storedRow * samples.width * channels;
        for (int x = 0; x < m_format.width && firstColumn + x < m_width; ++x)
        {
            const int stored = firstColumn + x;
            const int column = (m_columnFields == 1 ? stored : place(stored, m_width, m_columnFields)) - m_active.left;
            if (column < 0 || column >= m_active.width || column % samples.step != 0)
            {
                continue;
            }
            const size_t black = size_t{1} * (row % m_blackRows * m_blackColumns + column % m_blackColumns) * channels;
            for (int i = 0; i < channels; ++i)
            {
                float value = source[size_t{1} * x * channels + i];
                if (!m_linear.empty())
                {
                    const Between step(value, static_cast<int>(m_linear.size()));
                    const float low = m_linear[static_cast<size_t>(step.first)];
                    value = low + (m_linear[static_cast<size_t>(step.second)] - low) * step.share;
                }
                const float level = m_black[black + i];
                const float light = (value - level) / (m_white[static_cast<size_t>(i)] - level);
                target[size_t{1} * (column / samples.step) * channels + i] =
                    static_cast<uint16_t>(light > 0 ? std::min(light, 1.0f) * kBrightest + 0.5f : 0);
            }
        }
    }
}

// Reads some rows of tiles or strips.
Negative::Samples Negative::ReadSamples(int step, int firstPieces, int lastPieces, std::atomic<int>& missing) const
{
    Samples samples{.step = step};
    const auto indexOf = [&](int row) {
        return (std::clamp(row - m_active.top, 0, m_active.height) + step - 1) / step;
    };
    samples.firstRow = indexOf(firstPieces * m_format.height);
    samples.height = indexOf(lastPieces * m_format.height) - samples.firstRow;
    samples.width = (m_active.width + step - 1) / step;
    if (samples.height <= 0)
    {
        return samples;
    }
    samples.values.resize(size_t{1} * samples.width * samples.height * m_format.channels);

    // Only this thread may read. The file can belong to another process, as in Explorer, and then Windows does not let
    // others use it.
    const size_t first = size_t{1} * firstPieces * m_piecesInRow;
    std::vector<std::vector<uint8_t>> pieces(size_t{1} * (lastPieces - firstPieces) * m_piecesInRow);
    for (size_t i = 0; i < pieces.size(); ++i)
    {
        pieces[i] = ReadPiece(first + i);
    }
    const size_t processors = std::clamp(std::thread::hardware_concurrency(), 1u, kMostThreads);
    const size_t workers = std::min(pieces.size(), processors);
    std::atomic<size_t> next{0};
    const auto work = [&]() noexcept {
        for (size_t i = next++; i < pieces.size(); i = next++)
        {
            try
            {
                const size_t index = first + i;
                RawTileFormat format = m_format;
                if (!m_isTiled)
                {
                    // The last strip is as short as the picture needs it.
                    format.height = std::min(m_format.height, m_height - static_cast<int>(index) * m_format.height);
                }
                std::vector<float> tile = ReadRawTile(format, pieces[i], static_cast<int>(processors / workers));
                tile.resize(size_t{1} * m_format.width * m_format.height * m_format.channels);
                StoreTile(samples, index, tile);
                pieces[i] = {};
            }
            catch (...)
            {
                LOG_CAUGHT_EXCEPTION(); // the others may be fine
                ++missing;
            }
        }
    };
    std::vector<std::jthread> threads;
    for (size_t i = 1; i < workers; ++i)
    {
        threads.emplace_back(work);
    }
    work();
    threads.clear();
    if (!m_gains.empty())
    {
        ApplyGains(samples);
    }
    return samples;
}

// Returns nothing when it is beyond the end of the file.
std::vector<uint8_t> Negative::ReadPiece(size_t index) const
{
    const Piece& piece = m_pieces[index];
    const int64_t left = avio_size(m_file) - piece.place;
    if (piece.size <= 0 || piece.size > INT_MAX || left <= 0 || avio_seek(m_file, piece.place, SEEK_SET) < 0)
    {
        return {};
    }
    std::vector<uint8_t> data(static_cast<size_t>(std::min(piece.size, left)));
    const int read = avio_read(m_file, data.data(), static_cast<int>(data.size()));
    data.resize(static_cast<size_t>(std::max(read, 0)));
    return data;
}

void Negative::ApplyGains(Samples& samples) const
{
    const int channels = m_format.channels;
    WorkOnRows(samples.height, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            const int row = (samples.firstRow + y) * samples.step;
            for (const Gains& gains : m_gains)
            {
                const int inside = row - gains.area.top;
                if (inside < 0 || inside >= gains.area.height || inside % gains.rowStep != 0)
                {
                    continue;
                }
                const double v = (row + 0.5) / m_active.height;
                const Between rows((v - gains.rowOrigin) / gains.rowSpacing, gains.rows);
                uint16_t* target = samples.values.data() + size_t{1} * y * samples.width * channels;
                for (int x = 0; x < samples.width; ++x)
                {
                    const int column = x * samples.step - gains.area.left;
                    if (column < 0 || column >= gains.area.width || column % gains.columnStep != 0)
                    {
                        continue;
                    }
                    const double u = (x * samples.step + 0.5) / m_active.width;
                    const Between columns((u - gains.columnOrigin) / gains.columnSpacing, gains.columns);
                    const int end = std::min(channels, gains.plane + gains.planes);
                    for (int i = gains.plane; i < end; ++i)
                    {
                        const int plane = std::min(i - gains.plane, gains.mapPlanes - 1);
                        const auto value = [&](int mapRow, int mapColumn) {
                            const size_t place = size_t{1} * (mapRow * gains.columns + mapColumn) * gains.mapPlanes;
                            return gains.values[place + plane];
                        };
                        const float above =
                            Mix(value(rows.first, columns.first), value(rows.first, columns.second), columns.share);
                        const float below =
                            Mix(value(rows.second, columns.first), value(rows.second, columns.second), columns.share);
                        uint16_t& sample = target[size_t{1} * x * channels + i];
                        const float light = static_cast<float>(sample) * Mix(above, below, rows.share);
                        sample = static_cast<uint16_t>(std::min(light, kBrightest));
                    }
                }
            }
        }
    });
}

// The average of small squares, so that noise and the pattern of a mosaic do not matter.
LightPicture Negative::Shrink(int maxSize) const
{
    THROW_HR_IF(E_UNEXPECTED, !IsRead() || maxSize <= 0);
    const int longer = std::max(m_width, m_height);
    const int pattern = IsMosaic() ? m_mosaic.size : 1;
    const int step =
        std::max(pattern, std::min({(longer + maxSize - 1) / maxSize, m_width, m_height}) / pattern * pattern);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, step > m_width || step > m_height);
    LightPicture result{.width = m_width / step, .height = m_height / step};
    result.values.resize(size_t{3} * result.width * result.height);
    std::array<float, 3> scale{};
    std::ranges::transform(m_neutral, scale.begin(), [](float white) { return 1 / (kBrightest * white); });
    WorkOnRows(result.height, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            for (int x = 0; x < result.width; ++x)
            {
                std::array<float, 3> sums{};
                std::array<int, 3> counts{};
                const auto add = [&](size_t color, uint16_t value) {
                    sums[color] += static_cast<float>(value) * scale[color];
                    ++counts[color];
                };
                for (int row = y * step; row < (y + 1) * step; ++row)
                {
                    const uint16_t* source = m_samples.values.data() +
                                             (size_t{1} * row * m_width + size_t{1} * x * step) * m_format.channels;
                    for (int column = 0; column < step; ++column)
                    {
                        if (IsMosaic())
                        {
                            add(static_cast<size_t>(m_mosaic.At(row, x * step + column)), source[column]);
                            continue;
                        }
                        for (size_t color = 0; color < 3; ++color)
                        {
                            add(color, source[size_t{3} * column + color]);
                        }
                    }
                }
                float* target = result.values.data() + (size_t{1} * y * result.width + x) * 3;
                for (size_t color = 0; color < 3; ++color)
                {
                    target[color] = sums[color] / static_cast<float>(std::max(counts[color], 1));
                }
            }
        }
    });
    return result;
}

SensorColors Negative::Colors() const noexcept
{
    SensorColors colors{.isBalanced = m_isBalanced};
    std::ranges::copy(m_toWide, colors.toWide.begin());
    std::ranges::transform(m_neutral, colors.brightest.begin(), [](float white) { return 1 / white; });
    return colors;
}

void Negative::SetLook(const CameraLook& look)
{
    THROW_HR_IF(E_UNEXPECTED, !IsRead() || look.curve.size() < 2);
    // What was too bright for the sensor has to stay white, also when white is something else now.
    std::array<float, 3> brightest{};
    for (size_t i = 0; i < brightest.size(); ++i)
    {
        brightest[i] = look.balance[i] / m_neutral[i];
    }
    const float white = std::ranges::min(brightest);
    std::ranges::transform(brightest, m_neutral.begin(), [&](float light) { return white / light; });
    m_curve.resize(look.curve.size());
    const auto last = static_cast<float>(look.curve.size() - 1);
    for (size_t i = 0; i < m_curve.size(); ++i)
    {
        const float light = static_cast<float>(i) / last;
        const float place = std::min(light * white, 1.0f) * last;
        const size_t index = std::min(static_cast<size_t>(place), look.curve.size() - 2);
        m_curve[i] = Mix(look.curve[index], look.curve[index + 1], place - static_cast<float>(index));
    }
    constexpr float kNearlyWhite = 0.9f;
    const float missing = 1 - m_curve.back();
    for (size_t i = 0; i < m_curve.size(); ++i)
    {
        const float share = (static_cast<float>(i) / last - kNearlyWhite) / (1 - kNearlyWhite);
        m_curve[i] += share > 0 ? missing * share * share : 0;
    }
    m_toScreen = ToFloats(Multiply(look.colors, WideToScreen()));

    // The corners
    if (look.shading == decltype(look.shading){})
    {
        return;
    }
    constexpr size_t kSteps = 1024;
    std::vector<float> gains(kSteps + 1);
    for (size_t i = 0; i < gains.size(); ++i)
    {
        gains[i] = static_cast<float>(look.GainAt(std::sqrt(static_cast<double>(i) / kSteps)));
    }
    const float half = std::hypot(static_cast<float>(m_width), static_cast<float>(m_height)) / 2;
    WorkOnRows(m_height, [&](int first, int end) noexcept {
        for (int y = first; y < end; ++y)
        {
            uint16_t* sample = m_samples.values.data() + size_t{1} * y * m_width * m_format.channels;
            const float down = (static_cast<float>(y) + 0.5f - static_cast<float>(m_height) / 2) / half;
            for (int x = 0; x < m_width; ++x)
            {
                const float right = (static_cast<float>(x) + 0.5f - static_cast<float>(m_width) / 2) / half;
                const float gain = gains[static_cast<size_t>(std::min(down * down + right * right, 1.0f) * kSteps)];
                for (int channel = 0; channel < m_format.channels; ++channel, ++sample)
                {
                    *sample = static_cast<uint16_t>(std::min(static_cast<float>(*sample) * gain + 0.5f, kBrightest));
                }
            }
        }
    });
}

FramePtr Negative::Develop(int maxSize, bool isPartEnough) const
{
    // For a small picture, it is enough to look at some of the pixels. Twice as many as necessary, so that lines stay
    // smooth. In a mosaic, four neighbours make one pixel.
    const int longer = std::max(m_visible.width, m_visible.height);
    int step = maxSize > 0 ? std::max(1, longer / (2 * maxSize)) : 1;
    if (IsMosaic() && step > 1)
    {
        step = m_mosaic.size > 2 ? (step > 2 ? step : 1) : step & ~1;
    }
    FramePtr target = AllocateFrame();
    target->format = AV_PIX_FMT_BGR0;
    target->width = std::max(1, m_visible.width / step);
    target->height = std::max(1, m_visible.height / step);
    target->colorspace = AVCOL_SPC_RGB;
    target->color_range = AVCOL_RANGE_JPEG;
    ThrowIfAvFailed(av_frame_get_buffer(target.get(), 0));

    // The pixels of a mosaic depend on their neighbours. Everything else is developed as soon as it has been read, or a
    // photo with 48 megapixels would need a lot of memory.
    const int pieces = IsRead() ? 1 : static_cast<int>(m_pieces.size()) / m_piecesInRow;
    const int together = IsMosaic() || m_rowFields > 1 ? pieces : 1;
    const int offset = m_visible.top / step;
    std::atomic<HRESULT> failure{S_OK};
    std::atomic<int> missing{0};
    for (int piece = 0; piece < pieces; piece += together)
    {
        Samples part;
        if (!IsRead())
        {
            part = ReadSamples(IsMosaic() ? 1 : step, piece, piece + together, missing);
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, missing > (isPartEnough ? static_cast<int>(m_pieces.size()) - 1 : 0));
        }
        const Samples& samples = IsRead() ? m_samples : part;
        const int scale = step / samples.step;
        const int begin = std::max(0, samples.firstRow / scale - offset);
        const int end = std::min(target->height, (samples.firstRow + samples.height + scale - 1) / scale - offset);
        if (begin >= end)
        {
            continue;
        }
        WorkOnRows(end - begin, [&](int first, int last) noexcept {
            try
            {
                DevelopRows(samples, step, begin + first, begin + last, *target);
            }
            catch (...)
            {
                failure = wil::ResultFromCaughtException();
            }
        });
        THROW_IF_FAILED(failure.load());
    }
    return target;
}

namespace
{

// Makes three channels of a mosaic, in which every pixel only has one. Green is there most often, so it is guessed
// first: along edges and not across them, and from how the colour that is there changes. Then it is known how much the
// other colours differ from it, and that changes slowly.
class Mosaic
{
public:
    Mosaic(std::span<const uint16_t> samples, int width, int height, const MosaicPattern& pattern,
           const std::array<float, 3>& neutral)
        : m_samples(samples), m_width(width), m_height(height)
    {
        const size_t size = static_cast<size_t>(width) + 2 * kBorder;
        for (size_t i = 0; i < m_scale.size(); ++i)
        {
            const size_t color = pattern.colors[i];
            m_scale[i] = 1 / (kBrightest * neutral[color]);
            if (color != 1)
            {
                m_colors[i / 2] = color;
            }
            std::vector<float>& isGreen = m_isGreen[i / 2];
            isGreen.resize(size);
            for (size_t column = i % 2; column < size; column += 2)
            {
                isGreen[column] = color == 1 ? 1.0f : 0.0f; // the border is even
            }
        }
        std::ranges::for_each(m_lights, [&](Light& row) { row.values.resize(size); });
        std::ranges::for_each(m_greens, [&](Green& row) {
            row.values.resize(size);
            row.differences.resize(size);
        });
        m_own.resize(static_cast<size_t>(width));
        m_other.resize(static_cast<size_t>(width));
    }

    // The rows have to be asked for in order.
    void MoveTo(int row) noexcept
    {
        for (int i = m_row == row - 1 ? 1 : -1; i <= 1; ++i)
        {
            FindGreen(row + i);
        }
        m_row = row;
        const float* const isGreen = m_isGreen[static_cast<size_t>(row & 1)].data() + kBorder;
        const float* const green = GreenAt(row).values.data() + kBorder;
        const float* const greenAbove = GreenAt(row - 1).values.data() + kBorder;
        const float* const greenBelow = GreenAt(row + 1).values.data() + kBorder;
        const float* const here = GreenAt(row).differences.data() + kBorder;
        const float* const above = GreenAt(row - 1).differences.data() + kBorder;
        const float* const below = GreenAt(row + 1).differences.data() + kBorder;
        float* const own = m_own.data();
        float* const other = m_other.data();
        for (int x = 0; x < m_width; ++x)
        {
            const float tolerance = Tolerance(green[x]);
            const float falling = std::abs(above[x - 1] - below[x + 1]) + std::abs(greenAbove[x - 1] - green[x]) +
                                  std::abs(greenBelow[x + 1] - green[x]);
            const float rising = std::abs(below[x - 1] - above[x + 1]) + std::abs(greenBelow[x - 1] - green[x]) +
                                 std::abs(greenAbove[x + 1] - green[x]);
            const float corners = Choose((above[x - 1] + below[x + 1]) / 2, falling, (below[x - 1] + above[x + 1]) / 2,
                                         rising, tolerance);
            own[x] = green[x] + Mix(here[x], (here[x - 1] + here[x + 1]) / 2, isGreen[x]);
            other[x] = green[x] + Mix(corners, (above[x] + below[x]) / 2, isGreen[x]);
        }
    }

    std::array<float, 3> At(int column) const noexcept
    {
        const auto x = static_cast<size_t>(column);
        const size_t color = m_colors[static_cast<size_t>(m_row & 1)];
        std::array<float, 3> result{};
        result[1] = GreenAt(m_row).values[x + kBorder];
        result[color] = std::max(m_own[x], 0.0f);
        result[2 - color] = std::max(m_other[x], 0.0f);
        return result;
    }

private:
    static constexpr int kBorder = 4;

    struct Light
    {
        int number = INT_MIN;
        std::vector<float> values;
    };
    struct Green
    {
        std::vector<float> values;
        std::vector<float> differences; // of the colour that is there
    };

    // What is less than that does not tell where an edge is. It may be noise.
    static float Tolerance(float light) noexcept { return 0.01f + 0.1f * light; }

    // Something between two guesses, closer to the one for whose direction less changes.
    static float Choose(float first, float firstChange, float second, float secondChange, float tolerance) noexcept
    {
        const float firstDoubt = tolerance * tolerance + firstChange * firstChange;
        const float secondDoubt = tolerance * tolerance + secondChange * secondChange;
        return (first * secondDoubt + second * firstDoubt) / (firstDoubt + secondDoubt);
    }

    // Beyond the edges, everything is repeated the other way round, which keeps the pattern.
    static int Mirror(int place, int size) noexcept
    {
        const int last = 2 * (size - 1);
        const int inside = place < 0 ? -place : place >= size ? last - place : place;
        return std::clamp(inside, 0, size - 1);
    }

    const Green& GreenAt(int row) const noexcept { return m_greens[static_cast<size_t>(row + kGreens) % kGreens]; }

    const float* LightAt(int row) noexcept
    {
        Light& light = m_lights[static_cast<size_t>(row + kLights) % kLights];
        if (light.number != row)
        {
            light.number = row;
            const int stored = Mirror(row, m_height);
            const uint16_t* source = m_samples.data() + size_t{1} * stored * m_width;
            for (int column = -kBorder; column < m_width + kBorder; ++column)
            {
                const int place = Mirror(column, m_width);
                const float value = static_cast<float>(source[place]) * m_scale[size_t{2} * (stored & 1) + (place & 1)];
                // Around something that is too bright for one of the colours, everything would get the others.
                light.values[static_cast<size_t>(column + kBorder)] = std::min(value, 1.0f);
            }
        }
        return light.values.data() + kBorder;
    }

    void FindGreen(int row) noexcept
    {
        const float* const here = LightAt(row);
        const float* const above = LightAt(row - 1);
        const float* const below = LightAt(row + 1);
        const float* const farAbove = LightAt(row - 2);
        const float* const farBelow = LightAt(row + 2);
        const float* const isGreen = m_isGreen[static_cast<size_t>(row & 1)].data() + kBorder;
        Green& target = m_greens[static_cast<size_t>(row + kGreens) % kGreens];
        float* const greens = target.values.data() + kBorder;
        float* const differences = target.differences.data() + kBorder;
        for (int x = -1; x <= m_width; ++x)
        {
            const float across = 2 * here[x] - here[x - 2] - here[x + 2];
            const float down = 2 * here[x] - farAbove[x] - farBelow[x];
            const float besides = here[x - 1] + here[x + 1];
            const float others = above[x] + below[x];
            const float guess = Choose(besides / 2 + across / 4, std::abs(here[x - 1] - here[x + 1]) + std::abs(across),
                                       others / 2 + down / 4, std::abs(above[x] - below[x]) + std::abs(down),
                                       Tolerance((besides + others) / 4));
            const float green = std::max(Mix(guess, here[x], isGreen[x]), 0.0f);
            greens[x] = green;
            differences[x] = here[x] - green;
        }
    }

    const std::span<const uint16_t> m_samples;
    const int m_width;
    const int m_height;
    std::array<float, 4> m_scale{};
    std::array<size_t, 2> m_colors{}; // besides green, for even and for odd rows
    std::array<std::vector<float>, 2> m_isGreen;
    static constexpr int kLights = 7;
    static constexpr int kGreens = 3;
    std::array<Light, kLights> m_lights;
    std::array<Green, kGreens> m_greens;
    std::vector<float> m_own; // of the colour that is in this row
    std::vector<float> m_other;
    int m_row = INT_MIN / 2;
};

// The same for the sensors of Fujifilm. Their pattern is larger, so that no row and no column is without one of the
// colours. Green is guessed along edges and not across them. Then it is known how much the other colours differ from
// it, and that changes slowly.
class LargeMosaic
{
public:
    LargeMosaic(std::span<const uint16_t> samples, int width, int height, const MosaicPattern& pattern,
                const std::array<float, 3>& neutral)
        : m_samples(samples), m_width(width), m_height(height), m_pattern(pattern), m_result(static_cast<size_t>(width))
    {
        for (int i = 0; i < 3; ++i)
        {
            m_scale[static_cast<size_t>(i)] = 1 / (kBrightest * neutral[static_cast<size_t>(i)]);
        }
        for (Row& row : m_rows)
        {
            row.light.resize(static_cast<size_t>(width) + 2 * kBorder);
            row.green.resize(static_cast<size_t>(width) + 2 * kBorder);
        }
        for (int row = 0; row < kSize; ++row)
        {
            for (int column = 0; column < kSize; ++column)
            {
                Neighbors& neighbors = m_neighbors[static_cast<size_t>(row * kSize + column)];
                const auto distance = [&](int down, int right) {
                    int i = 1;
                    while (i < kReach && ColorAt(row + i * down, column + i * right) != 1)
                    {
                        ++i;
                    }
                    return i;
                };
                neighbors.toGreen = {distance(0, -1), distance(0, 1), distance(-1, 0), distance(1, 0)};
                for (int down = -kReach; down <= kReach; ++down)
                {
                    for (int right = -kReach; right <= kReach; ++right)
                    {
                        const int color = ColorAt(row + down, column + right);
                        const auto square = static_cast<float>(down * down + right * right);
                        if (color != 1)
                        {
                            neighbors.others[color == 0 ? 0 : 1].push_back({down, right, 1 / (0.5f + square)});
                        }
                    }
                }
            }
        }
    }

    // The rows have to be asked for in order.
    void MoveTo(int row)
    {
        for (int i = m_row == row - 1 ? kReach : -kReach; i <= kReach; ++i)
        {
            FindGreen(row + i);
        }
        m_row = row;
        std::array<const Row*, 2 * kReach + 1> around{};
        for (int i = -kReach; i <= kReach; ++i)
        {
            around[static_cast<size_t>(i + kReach)] = &RowAt(row + i);
        }
        const Row& here = *around[kReach];
        for (int column = 0; column < m_width; ++column)
        {
            const Neighbors& neighbors = m_neighbors[PlaceOf(row, column)];
            const int color = m_pattern.At(row % kSize, column % kSize);
            const float green = here.green[static_cast<size_t>(column + kBorder)];
            const float strictness = 1 / (0.01f + 0.1f * green);
            std::array<float, 3>& result = m_result[static_cast<size_t>(column)];
            result[1] = green;
            for (size_t i = 0; i < 2; ++i)
            {
                if (color == static_cast<int>(2 * i))
                {
                    result[2 * i] = here.light[static_cast<size_t>(column + kBorder)];
                    continue;
                }
                float sum = 0;
                float weights = 0;
                for (const Neighbor& neighbor : neighbors.others[i])
                {
                    const Row& other = *around[static_cast<size_t>(neighbor.down + kReach)];
                    const auto place = static_cast<size_t>(column + neighbor.right + kBorder);
                    const float difference = (other.green[place] - green) * strictness;
                    const float weight = neighbor.weight / (1 + difference * difference);
                    sum += weight * (other.light[place] - other.green[place]);
                    weights += weight;
                }
                result[2 * i] = std::max(green + sum / weights, 0.0f);
            }
        }
    }

    const std::array<float, 3>& At(int column) const noexcept { return m_result[static_cast<size_t>(column)]; }

private:
    static constexpr int kSize = MosaicPattern::kLargest;
    static constexpr int kReach = 2;
    static constexpr int kBorder = 2 * kReach;
    static constexpr int kRows = 4 * kReach + 1;

    struct Neighbor
    {
        int down = 0;
        int right = 0;
        float weight = 0;
    };
    struct Neighbors
    {
        std::array<int, 4> toGreen{};                // on the left, on the right, above and below
        std::array<std::vector<Neighbor>, 2> others; // red and blue
    };
    struct Row
    {
        int number = INT_MIN;
        bool hasGreen = false;
        std::vector<float> light;
        std::vector<float> green;
    };

    int ColorAt(int row, int column) const noexcept
    {
        return m_pattern.At((row + kSize) % kSize, (column + kSize) % kSize);
    }
    static size_t PlaceOf(int row, int column) noexcept
    {
        return static_cast<size_t>((row + kSize) % kSize * kSize + (column + kSize) % kSize);
    }
    // Beyond the edges, the pattern just goes on.
    static int Inside(int place, int size) noexcept
    {
        return place < 0 ? place + kSize : place >= size ? place - kSize : place;
    }

    const Row& RowAt(int row) noexcept
    {
        Row& result = m_rows[static_cast<size_t>((row + kRows) % kRows)];
        if (result.number != row)
        {
            result.number = row;
            result.hasGreen = false;
            const uint16_t* source = m_samples.data() + size_t{1} * Inside(row, m_height) * m_width;
            for (int column = -kBorder; column < m_width + kBorder; ++column)
            {
                const float value =
                    static_cast<float>(source[Inside(column, m_width)]) *
                    m_scale[static_cast<size_t>(m_pattern.At((row + kSize) % kSize, (column + kSize) % kSize))];
                result.light[static_cast<size_t>(column + kBorder)] = std::min(value, 1.0f);
            }
        }
        return result;
    }

    void FindGreen(int row) noexcept
    {
        std::array<const float*, 2 * kReach + 1> around{};
        for (int i = -kReach; i <= kReach; ++i)
        {
            around[static_cast<size_t>(i + kReach)] = RowAt(row + i).light.data() + kBorder;
        }
        Row& target = m_rows[static_cast<size_t>((row + kRows) % kRows)];
        if (target.hasGreen)
        {
            return;
        }
        target.hasGreen = true;
        const float* here = around[kReach];
        for (int column = -kReach; column < m_width + kReach; ++column)
        {
            float& green = target.green[static_cast<size_t>(column + kBorder)];
            if (ColorAt(row, column) == 1)
            {
                green = here[column];
                continue;
            }
            const auto& [left, right, up, down] = m_neighbors[PlaceOf(row, column)].toGreen;
            const auto guess = [&](float before, float after, int beforeDistance, int afterDistance) {
                const auto distance = static_cast<float>(beforeDistance + afterDistance);
                const float value =
                    (before * static_cast<float>(afterDistance) + after * static_cast<float>(beforeDistance)) /
                    distance;
                const float slope = std::abs(before - after) / distance + 0.002f + 0.01f * value;
                return std::pair(value, 1 / (slope * slope));
            };
            const auto [across, acrossWeight] = guess(here[column - left], here[column + right], left, right);
            const auto [along, alongWeight] = guess(around[static_cast<size_t>(kReach - up)][column],
                                                    around[static_cast<size_t>(kReach + down)][column], up, down);
            green = (across * acrossWeight + along * alongWeight) / (acrossWeight + alongWeight);
        }
    }

    const std::span<const uint16_t> m_samples;
    const int m_width;
    const int m_height;
    const MosaicPattern m_pattern;
    std::array<float, 3> m_scale{};
    std::array<Neighbors, size_t{kSize} * kSize> m_neighbors;
    std::array<Row, kRows> m_rows;
    std::vector<std::array<float, 3>> m_result;
    int m_row = INT_MIN / 2;
};

} // namespace

void Negative::DevelopRows(const Samples& samples, int step, int first, int last, AVFrame& target) const
{
    const auto toScreen = [numbers = ScreenNumbers().data()](float light) {
        // What is no number is black.
        return numbers[light > 0 ? static_cast<size_t>(std::min(light, 1.0f) * (kScreenSteps - 1) + 0.5f) : 0];
    };

    std::optional<Mosaic> mosaic;
    std::optional<LargeMosaic> largeMosaic;
    if (IsMosaic() && step == 1)
    {
        m_mosaic.size == 2
            ? void(mosaic.emplace(samples.values, samples.width, samples.height, m_mosaic, m_neutral))
            : void(largeMosaic.emplace(samples.values, samples.width, samples.height, m_mosaic, m_neutral));
    }
    std::array<float, 3> scale{};
    std::ranges::transform(m_neutral, scale.begin(), [](float white) { return 1 / (kBrightest * white); });

    // The colours of the camera, with white at 1.
    const auto lightAt = [&](int row, int column) {
        std::array<float, 3> light{};
        if (mosaic)
        {
            light = mosaic->At(column);
        }
        else if (largeMosaic)
        {
            light = largeMosaic->At(column);
        }
        else if (IsMosaic())
        {
            // Two rows of two pixels have all colours, and in a larger pattern three rows of three.
            const int side = m_mosaic.size / 2 + (m_mosaic.size == 2 ? 1 : 0);
            std::array<int, 3> counts{};
            const int top = std::min(row, samples.height - side);
            const int left = std::min(column, samples.width - side);
            for (int i = 0; i < side * side; ++i)
            {
                const int y = top + i / side;
                const int x = left + i % side;
                const auto color = static_cast<size_t>(m_mosaic.At(y, x));
                light[color] += static_cast<float>(samples.values[size_t{1} * y * samples.width + x]) * scale[color];
                ++counts[color];
            }
            for (size_t i = 0; i < 3; ++i)
            {
                light[i] /= static_cast<float>(counts[i]);
            }
        }
        else
        {
            const size_t y = static_cast<size_t>(row / samples.step - samples.firstRow);
            const size_t x = static_cast<size_t>(column / samples.step);
            const uint16_t* source = samples.values.data() + (y * static_cast<size_t>(samples.width) + x) * 3;
            for (size_t i = 0; i < 3; ++i)
            {
                light[i] = static_cast<float>(source[i]) * scale[i];
            }
        }
        // Where a channel could not get any brighter, the others must not go on, or white would become pink.
        for (float& channel : light)
        {
            channel = std::min(channel, 1.0f);
        }
        return light;
    };

    const LocalTones& tones = m_localTones;
    std::vector<float> toneRow(size_t{1} * tones.columns * tones.steps); // between two rows of the map
    std::vector<Between> toneColumns;
    for (int x = 0; x < target.width && !tones.values.empty(); ++x)
    {
        const double u = ((m_visible.left / step + x) * step + 0.5) / m_active.width;
        toneColumns.emplace_back((u - tones.columnOrigin) / tones.columnSpacing, tones.columns);
    }
    const auto toned = [&](std::array<float, 3>& color, const Between& columns) {
        const float darkest = std::min({color[0], color[1], color[2]});
        const float brightest = std::max({color[0], color[1], color[2]});
        const float weight = tones.weights[0] * color[0] + tones.weights[1] * color[1] + tones.weights[2] * color[2] +
                             tones.weights[3] * darkest + tones.weights[4] * brightest;
        const Between steps(std::clamp(weight, 0.0f, 1.0f) * static_cast<float>(tones.steps), tones.steps);
        const float* left = toneRow.data() + size_t{1} * columns.first * tones.steps;
        const float* right = toneRow.data() + size_t{1} * columns.second * tones.steps;
        const float gain = Mix(Mix(left[steps.first], left[steps.second], steps.share),
                               Mix(right[steps.first], right[steps.second], steps.share), columns.share);
        for (float& channel : color)
        {
            channel *= gain;
        }
    };

    const auto onCurve = [&](float light) {
        const float place = std::clamp(light, 0.0f, 1.0f) * static_cast<float>(m_curve.size() - 1);
        const auto index = std::min(static_cast<size_t>(place), m_curve.size() - 2);
        return Mix(m_curve[index], m_curve[index + 1], place - static_cast<float>(index));
    };

    for (int y = first; y < last; ++y)
    {
        const int row = (m_visible.top / step + y) * step;
        if (mosaic)
        {
            mosaic->MoveTo(row);
        }
        if (largeMosaic)
        {
            largeMosaic->MoveTo(row);
        }
        if (!tones.values.empty())
        {
            const double v = (row + 0.5) / m_active.height;
            const Between rows((v - tones.rowOrigin) / tones.rowSpacing, tones.rows);
            const float* above = tones.values.data() + size_t{1} * rows.first * toneRow.size();
            const float* below = tones.values.data() + size_t{1} * rows.second * toneRow.size();
            for (size_t i = 0; i < toneRow.size(); ++i)
            {
                toneRow[i] = Mix(above[i], below[i], rows.share);
            }
        }
        uint8_t* pixel = target.data[0] + ptrdiff_t{target.linesize[0]} * y;
        for (int x = 0; x < target.width; ++x, pixel += 4)
        {
            const int column = (m_visible.left / step + x) * step;
            const std::array<float, 3> light = lightAt(row, column);
            std::array<float, 3> color{};
            for (size_t i = 0; i < 3; ++i)
            {
                const float sum =
                    m_toWide[3 * i] * light[0] + m_toWide[3 * i + 1] * light[1] + m_toWide[3 * i + 2] * light[2];
                color[i] = std::max(sum, 0.0f) * m_exposure;
            }
            if (!tones.values.empty())
            {
                toned(color, toneColumns[static_cast<size_t>(x)]);
            }

            // The curve is for the brightest and the darkest channel. The third one stays in proportion, so that the
            // hue does not change.
            const auto [darkest, brightest] = std::ranges::minmax(color);
            const float low = onCurve(darkest);
            const float high = onCurve(brightest);
            const float range = brightest - darkest;
            for (float& channel : color)
            {
                channel = range > 0 ? low + (high - low) * ((channel - darkest) / range) : low;
            }
            for (size_t i = 0; i < 3; ++i)
            {
                const float sum =
                    m_toScreen[3 * i] * color[0] + m_toScreen[3 * i + 1] * color[1] + m_toScreen[3 * i + 2] * color[2];
                pixel[2 - i] = toScreen(sum);
            }
            pixel[3] = 255;
        }
    }
}

} // namespace lc
