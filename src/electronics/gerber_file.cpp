#include "pch.h"

#include "electronics/gerber_file.h"
#include "electronics/circuit.h"
#include "office/bytes.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>

#include <shlwapi.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr double kInch = 25.4;
constexpr uint32_t kPaper = 0xffffffff;

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

double ToNumber(std::string_view text, double usual = 0) noexcept
{
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    double number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : usual;
}

// Numbers are often written without a point, and without zeros at one of their ends.
struct NumberFormat
{
    int before = 3; // digits in front of the point, and behind it
    int behind = 5;
    bool isWithoutEnd = false; // The zeros at the end are left out.

    double Read(std::string_view text) const noexcept
    {
        if (text.find('.') != text.npos)
        {
            return ToNumber(text);
        }
        const bool hasSign = text.starts_with('-') || text.starts_with('+');
        const auto digits = static_cast<int>(text.size()) - (hasSign ? 1 : 0);
        const double number = ToNumber(text);
        return number * std::pow(10, isWithoutEnd ? before - digits : -behind);
    }
};

// --- Shapes ---------------------------------------------------------------------------------------------------------

// Some shapes are described by other ones, whose numbers can be calculated, such as "$1x2+0.5".
class Formula
{
public:
    Formula(std::string_view text, const std::map<int, double>& numbers) noexcept : m_rest(text), m_numbers(numbers) {}

    double Calculate()
    {
        const double result = ReadSum(0);
        return std::isfinite(result) ? result : 0;
    }

private:
    char Next() const noexcept { return m_rest.empty() ? '\0' : m_rest[0]; }
    void Skip() noexcept { m_rest.remove_prefix(1); }

    double ReadSum(int depth) // NOLINT(misc-no-recursion)
    {
        double sum = ReadProduct(depth);
        while (Next() == '+' || Next() == '-')
        {
            const bool isPlus = Next() == '+';
            Skip();
            const double next = ReadProduct(depth);
            sum += isPlus ? next : -next;
        }
        return sum;
    }

    double ReadProduct(int depth) // NOLINT(misc-no-recursion)
    {
        double product = ReadNumber(depth);
        while (Next() == 'x' || Next() == 'X' || Next() == '/')
        {
            const bool isTimes = Next() != '/';
            Skip();
            const double next = ReadNumber(depth);
            product = isTimes ? product * next : next != 0 ? product / next : 0;
        }
        return product;
    }

    double ReadNumber(int depth) // NOLINT(misc-no-recursion)
    {
        constexpr int kDeepest = 20;
        if (depth > kDeepest)
        {
            return 0;
        }
        if (Next() == '-' || Next() == '+')
        {
            const bool isMinus = Next() == '-';
            Skip();
            const double number = ReadNumber(depth + 1);
            return isMinus ? -number : number;
        }
        if (Next() == '(')
        {
            Skip();
            const double number = ReadSum(depth + 1);
            if (Next() == ')')
            {
                Skip();
            }
            return number;
        }
        if (Next() == '$')
        {
            Skip();
            int index = 0;
            m_rest.remove_prefix(static_cast<size_t>(
                std::from_chars(m_rest.data(), m_rest.data() + m_rest.size(), index).ptr - m_rest.data()));
            const auto found = m_numbers.find(index);
            return found != m_numbers.end() ? found->second : 0;
        }
        double number = 0;
        m_rest.remove_prefix(static_cast<size_t>(
            std::from_chars(m_rest.data(), m_rest.data() + m_rest.size(), number, std::chars_format::fixed).ptr -
            m_rest.data()));
        return number;
    }

    std::string_view m_rest;
    const std::map<int, double>& m_numbers;
};

struct ShapePart
{
    PlanPlaces places;
    double width = 0; // of a line, or 0 if it is an area
    bool isHole = false;
};
using Shape = std::vector<ShapePart>;

PlanPlaces MakePolygon(const PlanPlace& middle, double width, double corners, double angle)
{
    const int count = std::clamp(static_cast<int>(corners), 3, 12);
    PlanPlaces places;
    for (int i = 0; i < count; ++i)
    {
        const double turned = (angle + 360.0 * i / count) * std::numbers::pi / 180;
        places.push_back({middle.x + width / 2 * std::cos(turned), middle.y - width / 2 * std::sin(turned)});
    }
    return places;
}

std::vector<std::string_view> Split(std::string_view text, char mark)
{
    std::vector<std::string_view> parts;
    while (true)
    {
        const size_t end = text.find(mark);
        parts.push_back(text.substr(0, end));
        if (end == text.npos)
        {
            return parts;
        }
        text.remove_prefix(end + 1);
    }
}

// One that somebody has described himself, line by line. y goes up in it.
Shape MakeOwnShape(std::string_view description, std::map<int, double> numbers, double scale)
{
    Shape shape;
    for (std::string_view line : Split(description, '*'))
    {
        line.remove_prefix(std::min(line.find_first_not_of(" \t\r\n"), line.size()));
        const size_t equals = line.find('=');
        if (line.starts_with('$') && equals != line.npos)
        {
            const int index = static_cast<int>(ToNumber(line.substr(1, equals - 1)));
            numbers[index] = Formula(line.substr(equals + 1), numbers).Calculate();
            continue;
        }
        std::vector<double> values;
        for (const std::string_view part : Split(line, ','))
        {
            const size_t begin = std::min(part.find_first_not_of(" \t\r\n"), part.size());
            values.push_back(Formula(part.substr(begin), numbers).Calculate());
        }
        const auto at = [&](size_t index) { return index < values.size() ? values[index] : 0; };
        const int kind = static_cast<int>(at(0));
        const bool isHole = at(1) == 0 && kind != 6 && kind != 7;
        const auto turned = [&](double angle, PlanPlaces places) {
            places = PlanTurn::By(angle)(std::move(places));
            std::ranges::for_each(places, [&](PlanPlace& place) { place = {place.x * scale, place.y * scale}; });
            return places;
        };
        switch (kind)
        {
        case 1:
            shape.push_back({turned(at(5), {{at(3), -at(4)}}), at(2) * scale, isHole});
            break;
        case 2:
        case 20:
        {
            // A line with two corners at each end
            const PlanPlace from = {at(3), -at(4)};
            const PlanPlace to = {at(5), -at(6)};
            const double length = std::hypot(to.x - from.x, to.y - from.y);
            const double half = length > 0 ? at(2) / 2 / length : 0;
            const double x = -(to.y - from.y) * half;
            const double y = (to.x - from.x) * half;
            shape.push_back(
                {turned(
                     at(7),
                     {{from.x + x, from.y + y}, {to.x + x, to.y + y}, {to.x - x, to.y - y}, {from.x - x, from.y - y}}),
                 0, isHole});
            break;
        }
        case 21:
        case 22:
        {
            const double left = kind == 21 ? at(4) - at(2) / 2 : at(4);
            const double top = kind == 21 ? -at(5) - at(3) / 2 : -at(5) - at(3);
            shape.push_back(
                {turned(at(6), {{left, top}, {left + at(2), top}, {left + at(2), top + at(3)}, {left, top + at(3)}}), 0,
                 isHole});
            break;
        }
        case 4:
        {
            const size_t count = static_cast<size_t>(std::clamp(at(2), 0.0, 20'000.0)) + 1;
            PlanPlaces places;
            for (size_t i = 0; i < count && 4 + 2 * i < values.size(); ++i)
            {
                places.push_back({at(3 + 2 * i), -at(4 + 2 * i)});
            }
            shape.push_back({turned(at(3 + 2 * count), std::move(places)), 0, isHole});
            break;
        }
        case 5:
            shape.push_back({turned(at(6), MakePolygon({at(3), -at(4)}, at(5), at(2), 0)), 0, isHole});
            break;
        case 7:
        {
            // A ring with four gaps
            const PlanPlace middle = {at(1), -at(2)};
            const double width = (at(3) - at(4)) / 2;
            const double radius = (at(3) + at(4)) / 4;
            const double gap =
                radius > 0 ? std::asin(std::clamp(at(5) / 2 / radius, 0.0, 0.7)) * 180 / std::numbers::pi : 0;
            for (int i = 0; i < 4; ++i)
            {
                shape.push_back(
                    {turned(at(6), MakeArc(middle, radius, 90 * i + gap, 90 * (i + 1) - gap)), width * scale});
            }
            break;
        }
        default:
            break;
        }
    }
    return shape;
}

// --- Layers ---------------------------------------------------------------------------------------------------------

class LayerReader
{
public:
    explicit LayerReader(uint32_t ink) noexcept : m_ink(ink) {}

    std::unique_ptr<PictureReader> Read(std::string_view text)
    {
        while (!text.empty())
        {
            text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
            if (text.starts_with('%'))
            {
                const size_t end = std::min(text.find('%', 1), text.size());
                ReadSettings(text.substr(1, end - 1));
                text.remove_prefix(std::min(end + 1, text.size()));
                continue;
            }
            // Some programs forget the end of an order in front of the next settings.
            const size_t end = std::min(text.find_first_of("*%"), text.size());
            ReadOrder(text.substr(0, end));
            text.remove_prefix(std::min(end + (end < text.size() && text[end] == '*' ? 1 : 0), text.size()));
        }
        EndRepeating();
        constexpr float kThinnest = 0.5f;
        return m_drawing.Finish(kThinnest);
    }

private:
    struct Tool
    {
        Shape shape;
        double width = 0; // of the lines that it draws
    };

    void ReadSettings(std::string_view text)
    {
        const std::string_view name = text.substr(0, 2);
        const size_t end = text.find('*');
        const std::string_view first = text.substr(0, end);
        if (name == "FS"sv)
        {
            const size_t x = first.find('X');
            m_format.isWithoutEnd = first.find('T') < x;
            if (x != first.npos && x + 2 < first.size())
            {
                m_format.before = std::clamp(first[x + 1] - '0', 0, 9);
                m_format.behind = std::clamp(first[x + 2] - '0', 0, 9);
            }
        }
        else if (name == "MO"sv)
        {
            m_scale = first.find("IN"sv) != first.npos ? kInch : 1;
        }
        else if (name == "AM"sv && end != text.npos)
        {
            m_descriptions[std::string(first.substr(2))] = text.substr(end + 1);
        }
        else if (name == "AD"sv)
        {
            AddTool(first.substr(2));
        }
        else if (name == "LP"sv && first.size() > 2)
        {
            m_isClear = first[2] == 'C';
        }
        else if (name == "SR"sv)
        {
            EndRepeating();
            const auto valueOf = [&](char mark) {
                const size_t place = first.find(mark, 2);
                return place == first.npos ? 0 : ToNumber(first.substr(place + 1));
            };
            m_first = m_drawing.Count();
            constexpr double kMost = 200;
            const int across = static_cast<int>(std::clamp(valueOf('X'), 1.0, kMost));
            const int down = static_cast<int>(std::clamp(valueOf('Y'), 1.0, kMost));
            for (int i = 1; i < across * down; ++i)
            {
                m_repeated.push_back({i % across * valueOf('I') * m_scale, -(i / across) * valueOf('J') * m_scale});
            }
        }
    }

    void EndRepeating()
    {
        if (!m_repeated.empty())
        {
            m_drawing.Repeat(m_first, m_repeated);
            m_repeated.clear();
        }
    }

    // Such as "D10C,0.5": its number, its kind, and how large it is
    void AddTool(std::string_view text)
    {
        int number = 0;
        const char* const begin = text.data() + (text.starts_with('D') ? 1 : 0);
        const char* const behind = std::from_chars(begin, text.data() + text.size(), number).ptr;
        text.remove_prefix(static_cast<size_t>(behind - text.data()));
        const size_t comma = std::min(text.find(','), text.size());
        const std::string kind(text.substr(0, comma));
        std::map<int, double> numbers;
        for (const std::string_view part : Split(text.substr(std::min(comma + 1, text.size())), 'X'))
        {
            numbers[static_cast<int>(numbers.size()) + 1] = ToNumber(part);
        }
        const double width = numbers[1] * m_scale;
        const double height = numbers[2] * m_scale;
        Tool& tool = m_tools[number];
        tool = {.width = width};
        if (const auto found = m_descriptions.find(kind); found != m_descriptions.end())
        {
            tool.shape = MakeOwnShape(found->second, numbers, m_scale);
        }
        else if (kind == "R")
        {
            tool.shape = {{{{-width / 2, -height / 2},
                            {width / 2, -height / 2},
                            {width / 2, height / 2},
                            {-width / 2, height / 2}}}};
            tool.width = std::min(width, height);
        }
        else if (kind == "O")
        {
            const double thinner = std::min(width, height);
            const PlanPlace half = {(width - thinner) / 2, (height - thinner) / 2};
            tool.shape = {{{{-half.x, -half.y}, half}, thinner}};
            tool.width = thinner;
        }
        else if (kind == "P")
        {
            tool.shape = {{MakePolygon({}, width, numbers[2], numbers[3])}};
        }
        else
        {
            tool.shape = {{{{}}, width}};
        }
    }

    uint32_t Ink(bool isHole = false) const noexcept { return m_isClear != isHole ? kPaper : m_ink; }

    void ReadOrder(std::string_view text)
    {
        std::optional<double> x;
        std::optional<double> y;
        double i = 0;
        double j = 0;
        std::optional<int> order;
        while (!text.empty())
        {
            const char letter = text[0];
            text.remove_prefix(1);
            const std::string_view number =
                text.substr(0, std::min(text.find_first_not_of("+-.0123456789"), text.size()));
            switch (letter)
            {
            case 'G':
                if (!ObeyG(static_cast<int>(ToNumber(number))))
                {
                    return;
                }
                break;
            case 'X':
                x = m_format.Read(number) * m_scale;
                break;
            case 'Y':
                y = -m_format.Read(number) * m_scale;
                break;
            case 'I':
                i = m_format.Read(number) * m_scale;
                break;
            case 'J':
                j = -m_format.Read(number) * m_scale;
                break;
            case 'D':
                order = static_cast<int>(ToNumber(number));
                break;
            default:
                break;
            }
            text.remove_prefix(number.size());
        }
        constexpr int kFirstTool = 10;
        if (order >= kFirstTool)
        {
            m_tool = &m_tools[*order]; // What it does is still the same.
            return;
        }
        m_order = order.value_or(m_order);
        if (!x && !y && i == 0 && j == 0 && order != 3)
        {
            return;
        }
        Go({x.value_or(m_place.x), y.value_or(m_place.y)}, i, j);
    }

    // False if the rest is only a remark
    bool ObeyG(int number)
    {
        switch (number)
        {
        case 1:
        case 2:
        case 3:
            m_way = number;
            return true;
        case 4:
            return false;
        case 36:
            m_isRegion = true;
            m_region.clear();
            return true;
        case 37:
            FinishRegion();
            m_isRegion = false;
            return true;
        case 70:
        case 71:
            m_scale = number == 70 ? kInch : 1;
            return true;
        case 74:
        case 75:
            m_isQuarter = number == 74;
            return true;
        default:
            return true;
        }
    }

    void FinishRegion()
    {
        if (m_region.size() > 2)
        {
            m_drawing.AddArea(std::move(m_region), Ink());
        }
        m_region.clear();
    }

    void Go(const PlanPlace& target, double i, double j)
    {
        constexpr int kDraw = 1;
        constexpr int kMove = 2;
        constexpr int kFlash = 3;
        if (m_order == kMove)
        {
            if (m_isRegion)
            {
                FinishRegion();
            }
        }
        else if (m_order == kFlash && m_tool)
        {
            for (const ShapePart& part : m_tool->shape)
            {
                PlanPlaces places = PlanTurn{.middle = target}(part.places);
                if (part.width > 0)
                {
                    m_drawing.AddLine(std::move(places), Ink(part.isHole), part.width);
                }
                else
                {
                    m_drawing.AddArea(std::move(places), Ink(part.isHole));
                }
            }
        }
        else if (m_order == kDraw)
        {
            PlanPlaces line = m_way == 1 ? PlanPlaces{m_place, target} : MakeWay(target, i, j);
            if (m_isRegion)
            {
                m_region.insert(m_region.end(), line.begin(), line.end());
            }
            else if (m_tool)
            {
                m_drawing.AddLine(std::move(line), Ink(), m_tool->width);
            }
        }
        m_place = target;
    }

    // Around a middle that is so far away from where it begins
    PlanPlaces MakeWay(const PlanPlace& target, double i, double j) const
    {
        const bool isClockwise = m_way == 2;
        PlanPlace best = {m_place.x + i, m_place.y + j};
        if (m_isQuarter)
        {
            // Older files leave the signs out. The right ones are those with which both ends have the same distance.
            double least = INFINITY;
            for (const auto& [across, down] : {std::pair{1, 1}, std::pair{1, -1}, std::pair{-1, 1}, std::pair{-1, -1}})
            {
                const PlanPlace middle = {m_place.x + across * std::abs(i), m_place.y + down * std::abs(j)};
                const double difference =
                    std::abs(std::hypot(i, j) - std::hypot(target.x - middle.x, target.y - middle.y));
                const double turn = AngleBetween(middle, target, isClockwise);
                if (difference < least - 1e-6 && std::abs(turn) <= 91)
                {
                    least = difference;
                    best = middle;
                }
            }
        }
        const double radius = std::hypot(m_place.x - best.x, m_place.y - best.y);
        const double begin = std::atan2(best.y - m_place.y, m_place.x - best.x) * 180 / std::numbers::pi;
        double turn = AngleBetween(best, target, isClockwise);
        const bool isSame = std::hypot(target.x - m_place.x, target.y - m_place.y) < 1e-6;
        turn = isSame && !m_isQuarter ? (isClockwise ? -360 : 360) : turn;
        PlanPlaces places = MakeArc(best, radius, begin, begin + turn);
        places.front() = m_place;
        places.back() = target;
        return places;
    }

    double AngleBetween(const PlanPlace& middle, const PlanPlace& target, bool isClockwise) const noexcept
    {
        const double begin = std::atan2(middle.y - m_place.y, m_place.x - middle.x);
        const double end = std::atan2(middle.y - target.y, target.x - middle.x);
        double turn = (end - begin) * 180 / std::numbers::pi;
        turn += isClockwise && turn > 0 ? -360 : !isClockwise && turn < 0 ? 360 : 0;
        return turn;
    }

    const uint32_t m_ink;
    Circuit m_drawing;
    NumberFormat m_format;
    double m_scale = 1; // millimetres
    std::map<std::string, std::string_view> m_descriptions;
    std::map<int, Tool> m_tools;
    const Tool* m_tool = nullptr;
    PlanPlace m_place;
    int m_way = 1; // straight, clockwise, or the other way round
    int m_order = 2;
    bool m_isQuarter = false;
    bool m_isRegion = false;
    bool m_isClear = false; // What is drawn is taken away.
    PlanPlaces m_region;
    size_t m_first = 0;
    PlanPlaces m_repeated;
};

// Allegro sometimes puts the whole tool table in comments instead of an M48 header.
struct DrillTool
{
    int number;
    double diameter; // millimetres
    bool metric;
};

std::optional<DrillTool> ToolFromNote(std::string_view line) noexcept
{
    if (!line.starts_with(";T"sv))
    {
        return std::nullopt;
    }
    int number = 0;
    const auto [next, error] = std::from_chars(line.data() + 2, line.data() + line.size(), number);
    if (error != std::errc() || number <= 0 || !line.substr(next - line.data()).starts_with(" Holesize "sv))
    {
        return std::nullopt;
    }
    const size_t equals = line.find(" = "sv);
    const bool metric = line.find(" MM Quantity"sv) != line.npos;
    if (equals == line.npos || (!metric && line.find(" MILS Quantity"sv) == line.npos))
    {
        return std::nullopt;
    }
    const double diameter = ToNumber(line.substr(equals + 3)) * (metric ? 1.0 : kInch / 1000);
    if (!(diameter > 0) || !std::isfinite(diameter))
    {
        return std::nullopt;
    }
    return DrillTool{number, diameter, metric};
}

// Newer files say themselves what they are. Otherwise, the ending of the name is the only thing that tells it.
uint32_t InkOf(std::string_view text, const wchar_t* name) noexcept
{
    constexpr uint32_t kCopper = 0xffb5713a;
    constexpr uint32_t kMask = 0xff1f7a45;
    constexpr uint32_t kPrint = 0xff2b2b2b;
    constexpr uint32_t kPaste = 0xff8c8c94;
    constexpr uint32_t kEdge = 0xff000000;
    constexpr std::pair<std::string_view, uint32_t> kFunctions[] = {{"FileFunction,Copper", kCopper},
                                                                    {"FileFunction,Soldermask", kMask},
                                                                    {"FileFunction,Legend", kPrint},
                                                                    {"FileFunction,Paste", kPaste},
                                                                    {"FileFunction,Profile", kEdge}};
    const std::string_view head = text.substr(0, 3000);
    for (const auto& [function, ink] : kFunctions)
    {
        if (head.find(function) != head.npos)
        {
            return ink;
        }
    }
    const std::wstring_view ending = name ? PathFindExtensionW(name) : L"";
    const wchar_t last = ending.empty() ? L'\0' : static_cast<wchar_t>(towlower(ending.back()));
    const bool isKnown = ending.size() == 4 && towlower(ending[1]) == L'g';
    return !isKnown                                      ? kEdge
           : last == L'l'                                ? kCopper
           : last == L's'                                ? kMask
           : last == L'o' && towlower(ending[2]) != L'k' ? kPrint
           : last == L'p'                                ? kPaste
                                                         : kEdge;
}

} // namespace

bool IsGerber(std::span<const uint8_t> beginning) noexcept
{
    std::string_view text = ToText(beginning);
    text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n*\xef\xbb\xbf"), text.size()));
    return (text.starts_with('%') || text.starts_with('G')) &&
           (text.find("%FS"sv) != text.npos || text.starts_with("%TF."sv) || text.starts_with("G04 #@! TF."sv));
}

std::unique_ptr<PictureReader> OpenGerber(const std::vector<uint8_t>& file, const wchar_t* name)
{
    const std::string_view text = ToText(file);
    return LayerReader(InkOf(text, name)).Read(text);
}

bool IsDrillFile(std::span<const uint8_t> beginning) noexcept
{
    std::string_view text = ToText(beginning);
    // Remarks can be in front, or that this is no milling.
    constexpr std::array kBefore = {";"sv, "%"sv, "\r"sv, "\n"sv, "G05"sv, "G90"sv};
    const auto isBefore = [&](std::string_view word) { return text.starts_with(word); };
    const bool allegro = text.starts_with(";LEADER:"sv);
    while (std::ranges::any_of(kBefore, isBefore))
    {
        const auto line = text.substr(0, text.find('\n'));
        if (allegro && ToolFromNote(line))
        {
            return true;
        }
        text.remove_prefix(std::min(line.size() + 1, text.size()));
    }
    return text.starts_with("M48"sv);
}

std::unique_ptr<PictureReader> OpenDrillFile(const std::vector<uint8_t>& file)
{
    constexpr uint32_t kHole = 0xff303030;
    std::string_view text = ToText(file);
    std::map<int, double> tools;
    Circuit drawing;
    NumberFormat format{.before = 3, .behind = 3};
    double scale = kInch;
    bool isHead = true;
    bool isRouting = false;
    bool hasHole = false;
    bool hasUnits = false;
    bool hasFormat = false;
    bool allegro = false;
    size_t repeatsLeft = 100'000;
    double width = 1;
    PlanPlace place;
    PlanPlaces way;
    while (!text.empty())
    {
        const std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        if (line.starts_with(';'))
        {
            if (isHead && line.starts_with(";LEADER:"sv))
            {
                allegro = true;
            }
            if (isHead && allegro)
            {
                if (const auto tool = ToolFromNote(line))
                {
                    tools.try_emplace(tool->number, tool->diameter);
                    if (!hasUnits)
                    {
                        scale = tool->metric ? 1 : kInch;
                        if (!hasFormat)
                        {
                            format.behind = tool->metric ? 3 : 4;
                        }
                    }
                }
            }
            // Altium says there how the numbers are written.
            const size_t own = line.find("FILE_FORMAT="sv);
            if (own != line.npos && own + 14 < line.size())
            {
                hasFormat = true;
                format.before = std::clamp(line[own + 12] - '0', 1, 6);
                format.behind = std::clamp(line[own + 14] - '0', 1, 6);
            }
            continue;
        }
        if (line.starts_with("METRIC"sv) || line.starts_with("INCH"sv) || line.starts_with("M71"sv) ||
            line.starts_with("M72"sv))
        {
            hasUnits = true;
            const bool isMetric = line.starts_with("METRIC"sv) || line.starts_with("M71"sv);
            scale = isMetric ? 1 : kInch;
            format = isMetric ? NumberFormat{.before = 3, .behind = 3} : NumberFormat{.before = 2, .behind = 4};
            format.isWithoutEnd = line.find("LZ"sv) != line.npos;
            const size_t digits = line.find(",0"sv); // Some programs show it with zeros, such as 000.000.
            const size_t point = digits == line.npos ? digits : line.find('.', digits);
            if (point != line.npos)
            {
                hasFormat = true;
                format.before = static_cast<int>(point - digits - 1);
                format.behind = static_cast<int>(line.find_last_of('0') - point);
            }
            continue;
        }
        if (line.starts_with('%') || line.starts_with("M95"sv))
        {
            isHead = false;
            continue;
        }
        if (line.starts_with('T'))
        {
            int number = 0;
            const char* const end = line.data() + line.size();
            std::from_chars(line.data() + 1, end, number);
            const size_t size = line.find('C');
            if (size != line.npos)
            {
                tools[number] = ToNumber(line.substr(size + 1)) * scale;
            }
            if (!isHead || size == line.npos)
            {
                hasHole = false;
                width = tools[number] > 0 ? tools[number] : 1;
            }
            continue;
        }
        if (allegro && !isHead && !hasFormat && (line.starts_with('X') || line.starts_with('Y')))
        {
            // A visual estimate when there is no explicit point or format. The eight-digit samples use four decimal
            // places in millimetres, five in inches. This is not enough information for machining.
            const size_t first = line.find_first_not_of("+-", 1);
            if (first != line.npos && std::min(line.find_first_not_of("0123456789", first), line.size()) - first == 8)
            {
                format.behind = scale == kInch ? 5 : 4;
            }
            hasFormat = true;
        }
        const auto valueOf = [&](std::string_view part, char mark) -> std::optional<double> {
            const size_t begin = part.find(mark);
            if (begin == part.npos)
            {
                return std::nullopt;
            }
            const std::string_view rest = part.substr(begin + 1);
            return format.Read(rest.substr(0, std::min(rest.find_first_not_of("+-.0123456789"), rest.size()))) * scale;
        };
        if (line.starts_with('R'))
        {
            // R02X-000300 means two MORE holes, each offset from the last, even in absolute mode. It is not a move
            // to X-000300. Bound the expansion over the whole drawing, not just one line.
            size_t count = 0;
            const char* const end = line.data() + line.size();
            const auto [next, error] = std::from_chars(line.data() + 1, end, count);
            if (!hasHole || isRouting || error != std::errc() || next == end || (*next != 'X' && *next != 'Y'))
            {
                continue;
            }
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, count > repeatsLeft);
            repeatsLeft -= count;
            const double dx = valueOf(line, 'X').value_or(0);
            const double dy = valueOf(line, 'Y').value_or(0);
            for (size_t i = 0; i < count; ++i)
            {
                place = {place.x + dx, place.y - dy};
                drawing.AddLine({place}, kHole, width);
            }
            continue;
        }
        isRouting = line.starts_with("G00"sv) || line.starts_with("G01"sv) ? true
                    : line.starts_with("G05"sv)                            ? false
                                                                           : isRouting;
        const auto goTo = [&](std::string_view part) {
            const std::optional<double> x = valueOf(part, 'X');
            const std::optional<double> y = valueOf(part, 'Y');
            place = {x.value_or(place.x), y ? -*y : place.y};
            return x || y;
        };
        // A slot goes from one place to another.
        const size_t slot = line.find("G85"sv);
        const bool isPlace = goTo(line.substr(0, slot));
        if (isHead || !isPlace)
        {
            continue;
        }
        hasHole = !isRouting && slot == line.npos;
        const PlanPlace from = place;
        if (slot != line.npos)
        {
            goTo(line.substr(slot + 3));
            drawing.AddLine({from, place}, kHole, width);
        }
        else if (isRouting)
        {
            way = line.starts_with("G00"sv) || way.empty() ? PlanPlaces{place} : PlanPlaces{way.back(), place};
            if (way.size() > 1)
            {
                drawing.AddLine(way, kHole, width);
            }
        }
        else
        {
            drawing.AddLine({place}, kHole, width);
        }
    }
    // The smallest ones of a large board would not be seen.
    constexpr float kThinnest = 2.5f;
    return drawing.Finish(kThinnest);
}

} // namespace lc
