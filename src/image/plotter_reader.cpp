#include "pch.h"

#include "image/drawing.h"
#include "image/plotter_reader.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numbers>
#include <optional>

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
    static constexpr char kUsualEnd = 3;

    std::array<char, 2> name{};
    std::vector<double> numbers;
    std::string_view packed;  // The newer version has an order for many lines, whose numbers are packed.
    char textEnd = kUsualEnd; // Behind a text to write is a letter that nobody can see, unless the file has chosen one.

    bool Is(std::string_view other) const noexcept
    {
        return (name[0] & ~0x20) == other[0] && (name[1] & ~0x20) == other[1];
    }
};

// Large printers can do more than plotters. A special letter, "%", a number and "B" tell them that something for a
// plotter comes next, and what follows. npos if nothing does.
size_t FindPartForPlotter(std::string_view text) noexcept
{
    constexpr std::string_view kMode = "\x1b%"sv;
    for (size_t place = text.find(kMode); place != text.npos; place = text.find(kMode, place + 1))
    {
        const size_t letter = text.find_first_not_of("-0123456789"sv, place + kMode.size());
        if (letter != text.npos && text[letter] == 'B')
        {
            return letter + 1;
        }
    }
    return text.npos;
}

// Where it begins if they are told in words: "@PJL ENTER LANGUAGE = HPGL2"
size_t FindLanguage(std::string_view text) noexcept
{
    const size_t place = text.find("ENTER LANGUAGE"sv);
    const size_t end = text.find('\n', place);
    const bool isForPlotter = end != text.npos && text.substr(place, end - place).find("HPGL"sv) != text.npos;
    return isForPlotter ? end : text.npos;
}

// Leaves out what is for the printer, for example its photos.
std::string FindOrders(std::string_view text)
{
    std::string orders;
    for (size_t begin = FindPartForPlotter(text); begin != text.npos; begin = FindPartForPlotter(text))
    {
        text.remove_prefix(begin);
        const size_t end = std::min({text.find("\x1b%"sv), text.find("\x1b\x45"sv), text.size()});
        orders += text.substr(0, end);
        orders += ';';
        text.remove_prefix(end);
    }
    const size_t language = FindLanguage(text);
    return !orders.empty() ? orders : std::string(text.substr(language != text.npos ? language : 0));
}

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

// A text to write, and what ends it. Some programs forget that.
void SkipText(std::string_view& text, char end) noexcept
{
    constexpr size_t kLongest = 4096;
    const std::string_view words = text.substr(0, kLongest);
    const size_t place = words.find(end);
    text.remove_prefix(std::min(place != words.npos ? place + 1 : words.find_first_of("\r\n;"sv), text.size()));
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
        SkipText(text, order.textEnd);
        return true;
    }
    if (order.Is("PE"))
    {
        order.packed = text.substr(0, text.find(';'));
        text.remove_prefix(order.packed.size());
        return true;
    }
    if (order.Is("CO") && text.find('"') > text.find(';'))
    {
        text.remove_prefix(text.find(';')); // a remark
        return true;
    }
    if (order.Is("DT") || order.Is("IN") || order.Is("DF"))
    {
        const bool isChosen = order.Is("DT") && !text.empty() && text[0] != ';';
        order.textEnd = isChosen ? text[0] : Order::kUsualEnd;
        text.remove_prefix(isChosen ? 1 : 0);
    }
    size_t i = 0;
    while (i < text.size() && text[i] != ';' && !IsLetter(text[i]) && text[i] != 0x1b)
    {
        if (text[i] == '"')
        {
            i = std::min(text.find('"', i + 1), text.size() - 1) + 1; // a name
            continue;
        }
        double number = 0;
        i += text[i] == '+' ? 1 : 0;
        const auto [end, error] =
            std::from_chars(text.data() + i, text.data() + text.size(), number, std::chars_format::fixed);
        if (error == std::errc() && std::isfinite(number))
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
    // The first sheet is finished. What is on the others would be on top of it.
    bool IsDone() const noexcept { return m_isDone; }

    void Obey(const Order& order)
    {
        const std::vector<double>& n = order.numbers;
        if (order.Is("SP"))
        {
            m_pen = n.empty() ? 0 : ToPen(n[0]);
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
                GoTo(PlaceOf(n, i, m_isRelative));
            }
        }
        else if (order.Is("PE"))
        {
            GoPacked(order.packed);
        }
        else if ((order.Is("AA") || order.Is("AR")) && n.size() >= 3)
        {
            GoAround(PlaceOf(n, 0, order.Is("AR")), n[2]);
        }
        else if ((order.Is("AT") || order.Is("RT")) && n.size() >= 4)
        {
            GoThrough(PlaceOf(n, 0, order.Is("RT")), PlaceOf(n, 2, order.Is("RT")));
        }
        else if (order.Is("BZ") || order.Is("BR"))
        {
            const bool isRelative = order.Is("BR");
            for (size_t i = 0; i + 6 <= n.size(); i += 6)
            {
                GoCurved(PlaceOf(n, i, isRelative), PlaceOf(n, i + 2, isRelative), PlaceOf(n, i + 4, isRelative));
            }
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
            const Place other = PlaceOf(n, 0, order.Is("ER") || order.Is("RR"));
            const Place begin = m_place;
            const bool isArea = order.Is("RA") || order.Is("RR");
            strokes.push_back({.places = {ToPaper(begin), ToPaper({other.x, begin.y}), ToPaper(other),
                                          ToPaper({begin.x, other.y}), ToPaper(begin)},
                               .color = ColorOfPen(),
                               .opacity = isArea ? m_opacity : 1,
                               .isArea = isArea});
            Lift();
        }
        else if (order.Is("PM"))
        {
            // The lines of an area. They are drawn or filled afterwards.
            const double step = n.empty() ? 0 : n[0];
            if (step == 0)
            {
                m_area.clear();
            }
            else if (m_isArea && m_isDown && !m_area.empty())
            {
                // The way back to its beginning is a line like the others, unless the pen is up.
                std::vector<Place>& places = m_area.back().places;
                places.push_back(Place(places.front()));
            }
            m_isArea = step == 0 || step == 1;
            m_isDown = m_isArea;
            m_isNext = step == 1;
            Lift();
        }
        else if (order.Is("FP"))
        {
            Fill();
        }
        else if (order.Is("EP"))
        {
            DrawEdges();
        }
        else if (order.Is("FT"))
        {
            // Some areas are only a share of the colour, or lines beside each other, which look lighter as well.
            const double kind = n.empty() ? 1 : n[0];
            m_opacity = kind == 10 && n.size() > 1 ? std::clamp(n[1] / 100, 0.0, 1.0)
                        : kind == 3                ? 0.3
                        : kind == 4                ? 0.5
                                                   : 1;
        }
        else if (order.Is("PC"))
        {
            ChooseColor(n);
        }
        else if (order.Is("PG") || order.Is("AF") || order.Is("BP"))
        {
            m_isDone = !strokes.empty();
        }
        else
        {
            MeasurePaper(order);
        }
    }

    std::vector<Drawing::Stroke> strokes;

private:
    static size_t ToPen(double number) noexcept { return static_cast<size_t>(std::clamp(number, 0.0, 255.0)); }

    Place PlaceOf(const std::vector<double>& numbers, size_t i, bool isRelative) const noexcept
    {
        return isRelative ? Place{m_place.x + numbers[i], m_place.y + numbers[i + 1]}
                          : Place{numbers[i], numbers[i + 1]};
    }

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
        return m_colors[m_pen].value_or(kPens[(std::max<size_t>(m_pen, 1) - 1) % kPens.size()]);
    }

    // Printers have no pens, so the file can say which colours they would have.
    void ChooseColor(const std::vector<double>& numbers)
    {
        if (numbers.empty())
        {
            m_colors.fill(std::nullopt);
        }
        else
        {
            const auto channel = [&](size_t i) { return static_cast<uint8_t>(std::clamp(numbers[i], 0.0, 255.0)); };
            m_colors[ToPen(numbers[0])] =
                numbers.size() >= 4 ? std::optional(Drawing::Color{channel(1), channel(2), channel(3)}) : std::nullopt;
        }
        Lift();
    }

    // A file can choose which numbers two points of the paper get. So its steps can have any length, be longer in one
    // direction than in the other, or go down instead of up.
    void MeasurePaper(const Order& order)
    {
        const std::vector<double>& n = order.numbers;
        const bool isShare = order.Is("IR");
        if (order.Is("PS") && n.size() >= 2)
        {
            m_paper = {n[0], n[1]};
        }
        else if (order.Is("RO"))
        {
            // The paper lies differently, so that the file can go on writing from left to right. This is how we show
            // it.
            const double turn = n.empty() ? 0 : n[0];
            m_isTurned = turn == 90 || turn == 270;
        }
        else if (order.Is("SC"))
        {
            m_range = n;
        }
        else if (order.Is("IN"))
        {
            m_range.clear();
            m_first = {};
            m_way.reset();
            m_isRelative = false;
        }
        else if (order.Is("IP") || (isShare && m_paper))
        {
            const Place paper = m_paper.value_or(Place{});
            const Place unit = !isShare     ? Place{1, 1}
                               : m_isTurned ? Place{paper.y / 100, paper.x / 100}
                                            : Place{paper.x / 100, paper.y / 100};
            const bool hasFirst = n.size() >= 2;
            m_first = hasFirst ? Place{n[0] * unit.x, n[1] * unit.y} : Place{};
            // The second point goes with the first.
            m_way = n.size() >= 4 ? Place{n[2] * unit.x - m_first.x, n[3] * unit.y - m_first.y}
                    : hasFirst    ? m_way
                                  : std::nullopt;
        }
        else
        {
            return;
        }
        // The pen stays where it is.
        const Place pen = ToPaper(m_place);
        FindSteps();
        m_place = {(pen.x - m_begin.x) / m_step.x, (pen.y - m_begin.y) / m_step.y};
        Lift();
    }

    void FindSteps() noexcept
    {
        m_begin = {};
        m_step = {1, 1};
        if (m_range.size() < 4)
        {
            return;
        }
        const double kind = m_range.size() > 4 ? m_range[4] : 0;
        const Place least = {m_range[0], m_range[2]};
        const Place range = {m_range[1] - least.x, m_range[3] - least.y};
        Place way = m_way.value_or(!m_paper ? Place{} : m_isTurned ? Place{m_paper->y, m_paper->x} : *m_paper);
        if (way.x == 0 || way.y == 0)
        {
            // Nobody says how large it is. So it is the usual size, and a step is as long up as it is to the right.
            const double longest = std::min(10000 / std::abs(range.x), 7200 / std::abs(range.y));
            way = {longest * std::abs(range.x), longest * std::abs(range.y)};
        }
        Place step = {way.x / range.x, way.y / range.y};
        if (kind == 1)
        {
            // It has to be, and what is left is on both sides.
            const double shorter = std::min(std::abs(step.x), std::abs(step.y));
            step = {std::copysign(shorter, step.x), std::copysign(shorter, step.y)};
        }
        if (kind == 2)
        {
            step = {m_range[1], m_range[3]};
            way = {};
        }
        const Place left = kind == 1 ? Place{way.x - step.x * range.x, way.y - step.y * range.y} : Place{};
        const Place begin = {m_first.x + left.x / 2 - step.x * least.x, m_first.y + left.y / 2 - step.y * least.y};
        if (std::isnormal(step.x) && std::isnormal(step.y) && std::isfinite(begin.x) && std::isfinite(begin.y))
        {
            m_begin = begin;
            m_step = step;
        }
    }

    Place ToPaper(const Place& place) const noexcept
    {
        return {m_begin.x + m_step.x * place.x, m_begin.y + m_step.y * place.y};
    }

    void Count(size_t places)
    {
        constexpr size_t kMost = 8'000'000;
        m_count += places;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_count > kMost);
    }

    void Lift() noexcept { m_isDrawing = false; }

    void GoTo(const Place& place)
    {
        constexpr double kFarAway = 1e9;
        const Place from = ToPaper(std::exchange(m_place, place));
        const Place to = ToPaper(place);
        const auto isNear = [](const Place& each) {
            return std::abs(each.x) < kFarAway && std::abs(each.y) < kFarAway;
        };
        if (std::exchange(m_isNext, false) || !m_isDown || !isNear(from) || !isNear(to))
        {
            Lift();
            return;
        }
        Count(1);
        std::vector<Drawing::Stroke>& lines = m_isArea ? m_area : strokes;
        if (!m_isDrawing)
        {
            lines.push_back({.places = {from}, .color = ColorOfPen()});
            m_isDrawing = true;
        }
        lines.back().places.push_back(to);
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
                m_pen = ToPen(takeNumber());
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

    // Around the point that is as far away from here as from the other two
    void GoThrough(const Place& between, const Place& end)
    {
        const Place a = {between.x - m_place.x, between.y - m_place.y};
        const Place b = {end.x - m_place.x, end.y - m_place.y};
        const double turn = a.x * b.y - a.y * b.x;
        const double most = std::hypot(a.x, a.y) * std::hypot(b.x, b.y);
        if (!(std::abs(turn) > 1e-9 * most))
        {
            GoTo(between);
            GoTo(end);
            return;
        }
        const double first = (a.x * a.x + a.y * a.y) / (2 * turn);
        const double second = (b.x * b.x + b.y * b.y) / (2 * turn);
        const Place middle = {m_place.x + b.y * first - a.y * second, m_place.y + a.x * second - b.x * first};
        const double from = std::atan2(m_place.y - middle.y, m_place.x - middle.x);
        const double to = std::atan2(end.y - middle.y, end.x - middle.x);
        constexpr double kWhole = 2 * std::numbers::pi;
        const double way = std::fmod(to - from + 2 * kWhole, kWhole);
        GoAround(middle, (turn > 0 ? way : way - kWhole) * 180 / std::numbers::pi);
    }

    void GoCurved(const Place& first, const Place& second, const Place& end)
    {
        constexpr int kSteps = 24;
        const Place begin = m_place;
        for (int i = 1; i <= kSteps; ++i)
        {
            const double there = static_cast<double>(i) / kSteps;
            const double here = 1 - there;
            const std::array<double, 4> shares = {here * here * here, 3 * here * here * there, 3 * here * there * there,
                                                  there * there * there};
            GoTo({shares[0] * begin.x + shares[1] * first.x + shares[2] * second.x + shares[3] * end.x,
                  shares[0] * begin.y + shares[1] * first.y + shares[2] * second.y + shares[3] * end.y});
        }
    }

    void Fill()
    {
        Drawing::Stroke area{.color = ColorOfPen(), .opacity = m_opacity, .isArea = true};
        for (const Drawing::Stroke& line : m_area)
        {
            Count(line.places.size());
            area.places.insert(area.places.end(), line.places.begin(), line.places.end());
            area.ends.push_back(area.places.size());
        }
        if (!area.places.empty())
        {
            strokes.push_back(std::move(area));
        }
        Lift();
    }

    void DrawEdges()
    {
        for (const Drawing::Stroke& line : m_area)
        {
            Count(line.places.size());
            strokes.emplace_back(line).color = ColorOfPen();
        }
        Lift();
    }

    Place m_place; // in the steps of the file
    size_t m_pen = 1;
    std::array<std::optional<Drawing::Color>, 256> m_colors;
    double m_opacity = 1; // of areas

    // Of the paper, in the steps of the plotter
    std::optional<Place> m_paper; // how large it is
    bool m_isTurned = false;
    Place m_first;               // where the first of the two points is
    std::optional<Place> m_way;  // from there to the second one
    std::vector<double> m_range; // which numbers they get
    Place m_begin;               // where that puts the beginning, and how long a step is
    Place m_step{1, 1};

    std::vector<Drawing::Stroke> m_area; // the lines around it
    size_t m_count = 0;
    bool m_isArea = false;
    bool m_isNext = false; // Another part of the area begins with the next place.
    bool m_isDown = false;
    bool m_isRelative = false;
    bool m_isDrawing = false;
    bool m_isDone = false;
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
    // Some begin with a letter that nobody can see, and others with a job for a printer.
    const auto isWord = [](char letter) { return letter == kEscape || !(letter > 0 && letter <= ' '); };
    text.remove_prefix(static_cast<size_t>(std::ranges::find_if(text, isWord) - text.begin()));
    if (text.starts_with(kEscape) && (FindPartForPlotter(text) != text.npos || FindLanguage(text) != text.npos))
    {
        return true;
    }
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
    const std::string orders = FindOrders({reinterpret_cast<const char*>(file.data()), file.size()});
    std::string_view text = orders;
    Plotter plotter;
    for (Order order; !plotter.IsDone() && TakeOrder(text, order);)
    {
        plotter.Obey(order);
    }
    // What is drawn later covers what was there before.
    return std::make_unique<DrawingReader>(Drawing{.strokes = std::move(plotter.strokes), .isInOrder = true});
}

} // namespace lc
