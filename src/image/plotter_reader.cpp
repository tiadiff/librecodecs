#include "pch.h"

#include "image/drawing.h"
#include "image/plotter_reader.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Place = Drawing::Place;

bool IsLetter(char letter) noexcept
{
    return (letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z');
}

// An order has two letters, and then numbers.
struct Order
{
    std::array<char, 2> name{};
    std::vector<double> numbers;
    std::string_view packed; // The newer version has an order for many lines, whose numbers are packed.

    bool Is(std::string_view other) const noexcept
    {
        return (name[0] & ~0x20) == other[0] && (name[1] & ~0x20) == other[1];
    }
};

// Leaves out what is for printers in general, and begins with a special letter.
void SkipToOrder(std::string_view& text) noexcept
{
    constexpr char kEscape = 0x1b;
    while (!text.empty() && !IsLetter(text[0]))
    {
        const bool isSpecial = text[0] == kEscape;
        text.remove_prefix(1);
        if (isSpecial)
        {
            // Either one letter, or signs and numbers with a letter or a colon at the end
            const bool isLong = !text.empty() && !IsLetter(text[0]);
            while (isLong && !text.empty() && !IsLetter(text[0]) && text[0] != ':' && text[0] != ';')
            {
                text.remove_prefix(1);
            }
            text.remove_prefix(std::min<size_t>(text.size(), 1));
        }
    }
}

// Moves the text behind it. False at the end.
bool TakeOrder(std::string_view& text, Order& order)
{
    SkipToOrder(text);
    if (text.size() < 2)
    {
        return false;
    }
    order.name = {text[0], text[1]};
    order.numbers.clear();
    text.remove_prefix(2);
    if (order.Is("LB"))
    {
        // A text to write, with a letter at the end that nobody can see
        constexpr char kEnd = 3;
        text.remove_prefix(std::min(text.find(kEnd), text.size()));
        return true;
    }
    if (order.Is("PE"))
    {
        order.packed = text.substr(0, text.find(';'));
        text.remove_prefix(order.packed.size());
        return true;
    }
    size_t i = 0;
    while (i < text.size() && text[i] != ';' && !IsLetter(text[i]) && text[i] != 0x1b)
    {
        double number = 0;
        i += text[i] == '+' ? 1 : 0;
        const auto [end, error] =
            std::from_chars(text.data() + i, text.data() + text.size(), number, std::chars_format::fixed);
        if (error == std::errc())
        {
            order.numbers.push_back(number);
            i = static_cast<size_t>(end - text.data());
        }
        else
        {
            ++i;
        }
    }
    text.remove_prefix(std::min(i, text.size()));
    return true;
}

class Plotter
{
public:
    void Obey(const Order& order)
    {
        const std::vector<double>& n = order.numbers;
        if (order.Is("SP"))
        {
            m_pen = n.empty() ? 0 : static_cast<int>(std::clamp(n[0], 0.0, 255.0));
            Lift();
        }
        else if (order.Is("PU") || order.Is("PD") || order.Is("PA") || order.Is("PR"))
        {
            if (order.Is("PU") || order.Is("PD"))
            {
                m_isDown = order.Is("PD");
                Lift();
            }
            else
            {
                m_isRelative = order.Is("PR");
            }
            for (size_t i = 0; i + 2 <= n.size(); i += 2)
            {
                GoTo(m_isRelative ? Place{m_place.x + n[i], m_place.y + n[i + 1]} : Place{n[i], n[i + 1]});
            }
        }
        else if (order.Is("PE"))
        {
            GoPacked(order.packed);
        }
        else if ((order.Is("AA") || order.Is("AR")) && n.size() >= 3)
        {
            const Place middle = order.Is("AR") ? Place{m_place.x + n[0], m_place.y + n[1]} : Place{n[0], n[1]};
            GoAround(middle, n[2]);
        }
        else if (order.Is("CI") && !n.empty())
        {
            const Place middle = m_place;
            const bool wasDown = std::exchange(m_isDown, false);
            GoTo({middle.x + n[0], middle.y});
            m_isDown = true;
            GoAround(middle, 360);
            m_isDown = false;
            GoTo(middle);
            m_isDown = wasDown;
        }
        else if ((order.Is("EA") || order.Is("ER") || order.Is("RA") || order.Is("RR")) && n.size() >= 2)
        {
            const bool isRelative = order.Is("ER") || order.Is("RR");
            const Place other = isRelative ? Place{m_place.x + n[0], m_place.y + n[1]} : Place{n[0], n[1]};
            const Place begin = m_place;
            strokes.push_back({.places = {begin, {other.x, begin.y}, other, {begin.x, other.y}, begin},
                               .color = ColorOfPen(),
                               .isArea = order.Is("RA") || order.Is("RR")});
            Lift();
        }
        else if (order.Is("RO"))
        {
            m_turn = n.empty() ? 0 : static_cast<int>(n[0]) / 90 & 3;
        }
        else if (order.Is("PM"))
        {
            // The lines of an area. They are drawn or filled afterwards.
            m_isArea = n.empty() || n[0] == 0 || n[0] == 1;
            m_areaBegin = n.empty() || n[0] == 0 ? strokes.size() : m_areaBegin;
            m_isDown = m_isArea;
            Lift();
        }
        else if (order.Is("FP"))
        {
            Fill();
        }
    }

    // How the paper lies
    std::vector<Drawing::Stroke> Finish() &&
    {
        for (Drawing::Stroke& stroke : strokes)
        {
            for (Place& place : stroke.places)
            {
                place = m_turn == 1   ? Place{-place.y, place.x}
                        : m_turn == 2 ? Place{-place.x, -place.y}
                        : m_turn == 3 ? Place{place.y, -place.x}
                                      : place;
            }
        }
        return std::move(strokes);
    }

    std::vector<Drawing::Stroke> strokes;

private:
    Drawing::Color ColorOfPen() const noexcept
    {
        constexpr std::array<Drawing::Color, 8> kPens = {{{20, 20, 20},
                                                          {205, 30, 30},
                                                          {20, 140, 50},
                                                          {190, 150, 0},
                                                          {25, 60, 190},
                                                          {180, 30, 160},
                                                          {0, 140, 160},
                                                          {235, 120, 20}}};
        return kPens[static_cast<size_t>(std::max(m_pen, 1) - 1) % kPens.size()];
    }

    void Lift() noexcept { m_isDrawing = false; }

    void GoTo(const Place& place)
    {
        constexpr double kFarAway = 1e9;
        constexpr size_t kMost = 8'000'000;
        const Place from = std::exchange(m_place, place);
        if (!m_isDown || !(std::abs(place.x) < kFarAway && std::abs(place.y) < kFarAway))
        {
            Lift();
            return;
        }
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_count > kMost);
        if (!m_isDrawing)
        {
            strokes.push_back({.places = {from}, .color = ColorOfPen()});
            m_isDrawing = true;
        }
        strokes.back().places.push_back(place);
    }

    // Every letter has six bits of a number, or five, and one bit says whether it is the last one. The lowest bit of a
    // number is its sign. Some letters mean something for what comes next.
    void GoPacked(std::string_view text)
    {
        constexpr int kSeven = '7';
        int bits = 6;
        double unit = 1;
        std::array<double, 2> way{};
        size_t count = 0;
        bool isUp = false;
        bool isPlace = false;
        for (size_t i = 0; i < text.size();)
        {
            const auto takeNumber = [&] {
                uint64_t number = 0;
                for (int shift = 0; i < text.size(); shift += bits)
                {
                    const int letter = static_cast<uint8_t>(text[i++]);
                    const int last = bits == 6 ? 191 : 95;
                    const int digit = letter >= last ? letter - last : letter - 63;
                    number |= shift < 60 && digit >= 0 ? static_cast<uint64_t>(digit) << shift : 0;
                    if (letter >= last)
                    {
                        break;
                    }
                }
                const auto whole = static_cast<double>(number >> 1);
                return (number & 1) != 0 ? -whole : whole;
            };
            const char sign = text[i];
            if (sign == kSeven || sign == '<' || sign == '=')
            {
                bits = sign == kSeven ? 5 : bits;
                isUp |= sign == '<';
                isPlace |= sign == '=';
                ++i;
            }
            else if (sign == ':')
            {
                ++i;
                m_pen = static_cast<int>(std::clamp(takeNumber(), 0.0, 255.0));
                Lift();
            }
            else if (sign == '>')
            {
                ++i;
                unit = std::exp2(-std::clamp(takeNumber(), -30.0, 30.0));
            }
            else if (static_cast<uint8_t>(sign) < 63)
            {
                ++i; // a space, or the end of a line
            }
            else
            {
                way[count++] = unit * takeNumber();
                if (count == way.size())
                {
                    m_isDown = !isUp;
                    GoTo(isPlace ? Place{way[0], way[1]} : Place{m_place.x + way[0], m_place.y + way[1]});
                    count = 0;
                    isUp = false;
                    isPlace = false;
                }
            }
        }
    }

    void GoAround(const Place& middle, double degrees)
    {
        const double radius = std::hypot(m_place.x - middle.x, m_place.y - middle.y);
        const double begin = std::atan2(m_place.y - middle.y, m_place.x - middle.x);
        const double turn = std::clamp(degrees, -360.0, 360.0) * std::numbers::pi / 180;
        const int steps = std::clamp(static_cast<int>(std::abs(turn) / 0.1), 1, 64);
        for (int i = 1; i <= steps; ++i)
        {
            const double angle = begin + turn * i / steps;
            GoTo({middle.x + radius * std::cos(angle), middle.y + radius * std::sin(angle)});
        }
    }

    void Fill()
    {
        Drawing::Stroke area{.color = ColorOfPen(), .isArea = true};
        for (size_t i = std::min(m_areaBegin, strokes.size()); i < strokes.size(); ++i)
        {
            area.places.insert(area.places.end(), strokes[i].places.begin(), strokes[i].places.end());
            area.ends.push_back(area.places.size());
        }
        if (!area.places.empty())
        {
            strokes.push_back(std::move(area));
        }
        Lift();
    }

    Place m_place;
    int m_pen = 1;
    int m_turn = 0; // in quarters
    size_t m_areaBegin = 0;
    size_t m_count = 0;
    bool m_isDown = false;
    bool m_isRelative = false;
    bool m_isDrawing = false;
    bool m_isArea = false;
};

// --- Lasers ---------------------------------------------------------------------------------------------------------

// The bits of every byte are exchanged, so that nobody can read them.
constexpr uint8_t ToPlain(uint8_t byte) noexcept
{
    byte = static_cast<uint8_t>((byte - 1) ^ 0x88);
    return static_cast<uint8_t>((byte & 0x7e) | (byte & 1) << 7 | byte >> 7);
}

// Only an order has its highest bit set, and numbers follow it, in which seven bits of each byte are used.
class LaserJob
{
public:
    void Obey(uint8_t order, std::span<const uint8_t> numbers)
    {
        constexpr size_t kLong = 5;
        constexpr size_t kShort = 2;
        const bool isOn = order >= 0xa0;
        Drawing::Place target = m_place;
        switch (order)
        {
        case 0x88: // to a place
        case 0xa8:
            if (numbers.size() < 2 * kLong)
            {
                return;
            }
            target = {static_cast<double>(ToNumber(numbers.first(kLong))),
                      static_cast<double>(ToNumber(numbers.subspan(kLong, kLong)))};
            break;
        case 0x89: // across and down
        case 0xa9:
            if (numbers.size() < 2 * kShort)
            {
                return;
            }
            target.x += static_cast<double>(ToNumber(numbers.first(kShort)));
            target.y += static_cast<double>(ToNumber(numbers.subspan(kShort, kShort)));
            break;
        case 0x8a: // only across
        case 0xaa:
            target.x += static_cast<double>(ToNumber(numbers.first(std::min(kShort, numbers.size()))));
            break;
        case 0x8b: // only down
        case 0xab:
            target.y += static_cast<double>(ToNumber(numbers.first(std::min(kShort, numbers.size()))));
            break;
        case 0xca:
            ChangeLayer(numbers);
            return;
        default:
            return;
        }
        if (isOn)
        {
            AddLine(target);
        }
        m_place = target;
        m_isOn = isOn;
    }

    Drawing Finish() &&
    {
        // Lines that are close to each other become a photo, and a single one is seen as well.
        Drawing::Place least{INFINITY, INFINITY};
        Drawing::Place most{-INFINITY, -INFINITY};
        for (const Line& line : m_lines)
        {
            for (const Drawing::Place& place : line.places)
            {
                least = {std::min(least.x, place.x), std::min(least.y, place.y)};
                most = {std::max(most.x, place.x), std::max(most.y, place.y)};
            }
        }
        constexpr double kBeam = 100; // micrometres
        const double seen = std::max(std::max(most.x - least.x, most.y - least.y) / 170, kBeam);
        const auto isPhoto = [](const Layer& layer) { return layer.across > 50 && layer.across > layer.lines / 2; };
        Drawing drawing{.isToScale = std::ranges::any_of(m_layers, isPhoto)};
        for (Line& line : m_lines)
        {
            const Layer& layer = m_layers[line.layer];
            for (Drawing::Place& place : line.places)
            {
                place.y = -place.y;
            }
            drawing.strokes.push_back({.places = std::move(line.places),
                                       .color = layer.color,
                                       .width = !drawing.isToScale ? 0
                                                : isPhoto(layer)   ? kBeam
                                                                   : seen});
        }
        return drawing;
    }

private:
    struct Layer
    {
        Drawing::Color color{};
        size_t lines = 0;
        size_t across = 0; // of them
    };
    struct Line
    {
        std::vector<Drawing::Place> places;
        size_t layer = 0;
    };

    static int64_t ToNumber(std::span<const uint8_t> bytes) noexcept
    {
        int64_t number = 0;
        for (const uint8_t byte : bytes)
        {
            number = number << 7 | byte;
        }
        const int bits = bytes.size() > 2 ? 32 : 14;
        const int64_t half = int64_t{1} << (bits - 1);
        return number >= half ? number - 2 * half : number;
    }

    void ChangeLayer(std::span<const uint8_t> numbers)
    {
        constexpr uint8_t kUse = 2;
        constexpr uint8_t kColor = 6;
        if (numbers.size() == 2 && numbers[0] == kUse)
        {
            m_layer = numbers[1];
        }
        if (numbers.size() == 7 && numbers[0] == kColor)
        {
            const auto color = static_cast<uint32_t>(ToNumber(numbers.subspan(2)));
            m_layers[numbers[1]].color = {static_cast<uint8_t>(color), static_cast<uint8_t>(color >> 8),
                                          static_cast<uint8_t>(color >> 16)};
        }
        m_isOn = false;
    }

    void AddLine(const Drawing::Place& target)
    {
        constexpr size_t kMost = 5'000'000;
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, ++m_count > kMost);
        Layer& layer = m_layers[m_layer];
        if (!m_isOn || m_lines.empty())
        {
            m_lines.push_back({.places = {m_place}, .layer = m_layer});
        }
        m_lines.back().places.push_back(target);
        ++layer.lines;
        layer.across += target.y == m_place.y ? 1 : 0;
    }

    std::vector<Line> m_lines;
    std::array<Layer, 128> m_layers{};
    size_t m_layer = 0;
    size_t m_count = 0;
    Drawing::Place m_place;
    bool m_isOn = false;
};

} // namespace

bool IsLaserJob(std::span<const uint8_t> beginning) noexcept
{
    constexpr std::array<uint8_t, 6> kFirst = {0xd8, 0x12, 0xf0, 0xf1, 0x02, 0x00};
    return beginning.size() > kFirst.size() && std::ranges::equal(beginning.first(kFirst.size()), kFirst, {}, ToPlain);
}

std::unique_ptr<PictureReader> OpenLaserJob(std::span<const uint8_t> file)
{
    constexpr uint8_t kIsOrder = 0x80;
    LaserJob job;
    std::vector<uint8_t> numbers;
    for (size_t place = 0; place < file.size();)
    {
        const uint8_t order = ToPlain(file[place++]);
        numbers.clear();
        for (; place < file.size() && ToPlain(file[place]) < kIsOrder; ++place)
        {
            numbers.push_back(ToPlain(file[place]));
        }
        job.Obey(order, numbers);
    }
    return std::make_unique<DrawingReader>(std::move(job).Finish());
}

bool IsPlot(std::span<const uint8_t> beginning) noexcept
{
    std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    constexpr char kEscape = 0x1b;
    text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
    if (text.empty() || (text[0] != kEscape && !IsLetter(text[0])) || text.find('\0') != text.npos)
    {
        return false;
    }
    SkipToOrder(text);
    constexpr std::array kFirst = {"IN"sv, "DF"sv, "PU"sv, "PD"sv, "PA"sv, "PR"sv, "SP"sv, "PS"sv, "IP"sv,
                                   "SC"sv, "BP"sv, "OP"sv, "CO"sv, "PG"sv, "VS"sv, "RO"sv, "LT"sv, "PW"sv};
    const auto isKnown = [&](std::string_view order) {
        return std::ranges::any_of(kFirst, [&](std::string_view each) { return order.starts_with(each); });
    };
    const bool isOrder = isKnown(text) && text.size() > 2 && (!IsLetter(text[2]) || isKnown(text.substr(2)));
    // It has to go somewhere.
    return isOrder &&
           (text.find("PU"sv) != text.npos || text.find("PD"sv) != text.npos || text.find("PE"sv) != text.npos);
}

std::unique_ptr<PictureReader> OpenPlot(std::span<const uint8_t> file)
{
    std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    Plotter plotter;
    for (Order order; TakeOrder(text, order);)
    {
        plotter.Obey(order);
    }
    return std::make_unique<DrawingReader>(Drawing{.strokes = std::move(plotter).Finish()});
}

} // namespace lc
