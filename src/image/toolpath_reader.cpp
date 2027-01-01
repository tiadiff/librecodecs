#include "pch.h"

#include "image/drawing.h"
#include "image/model_reader.h"
#include "image/toolpath_reader.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numbers>
#include <unordered_map>

#include <shlwapi.h>
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Place = Drawing::Place;

constexpr HRESULT kNothing = WINCODEC_ERR_BADIMAGE;

// --- Reading -------------------------------------------------------------------------------------------------------

bool IsDigit(char letter) noexcept
{
    return letter >= '0' && letter <= '9';
}

bool IsLetter(char letter) noexcept
{
    return (letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z');
}

bool HasWord(std::string_view text, std::string_view word) noexcept
{
    return std::ranges::search(text, word, [](char a, char b) { return (a | 0x20) == (b | 0x20); }).begin() !=
           text.end();
}

// An order consists of letters with a number each, such as G1 X10 Y20.
struct Order
{
    static constexpr size_t kMostCodes = 8;

    std::array<double, 26> numbers{};
    uint32_t letters = 0;                // a bit for each that is there
    std::array<double, kMostCodes> go{}; // the numbers of all G in it
    size_t goCount = 0;
    std::string_view remark;
    bool isOrder = false;

    bool Has(char letter) const noexcept { return (letters >> (letter - 'A') & 1) != 0; }
    double operator[](char letter) const noexcept { return numbers[letter - 'A']; }
};

// Leaves everything alone that is something else, such as messages for a display.
Order ReadOrder(std::string_view text) noexcept
{
    Order order;
    size_t i = 0;
    const auto skipSpaces = [&] {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r'))
        {
            ++i;
        }
    };
    for (skipSpaces(); i < text.size(); skipSpaces())
    {
        const char letter = text[i];
        if (letter == ';')
        {
            order.remark = text.substr(i + 1);
            break;
        }
        if (letter == '(')
        {
            const size_t end = std::min(text.find(')', i), text.size());
            order.remark = text.substr(i + 1, end - i - 1);
            i = end + 1;
            continue;
        }
        if (letter == '*') // A sum follows.
        {
            break;
        }
        ++i;
        if (!IsLetter(letter))
        {
            continue;
        }
        skipSpaces();
        const auto index = static_cast<size_t>((letter | 0x20) - 'a');
        if (i < text.size() && (text[i] == '#' || text[i] == '[') && order.isOrder)
        {
            // Somebody has to calculate this. How deep it is does not matter that much, but where it is does.
            constexpr std::string_view kNeeded = "XYIJRG";
            if (kNeeded.find(static_cast<char>('A' + index)) != kNeeded.npos)
            {
                return {};
            }
            i = std::min(text.find(' ', i), text.size());
            continue;
        }
        i += i < text.size() && text[i] == '+' ? 1 : 0;
        double number = 0;
        const char* const begin = text.data() + std::min(i, text.size());
        const auto [end, error] = std::from_chars(begin, text.data() + text.size(), number, std::chars_format::fixed);
        if (error != std::errc() || !std::isfinite(number))
        {
            return {};
        }
        i += static_cast<size_t>(end - begin);
        order.numbers[index] = number;
        order.letters |= 1u << index;
        order.isOrder = true;
        if (index == 'G' - 'A' && order.goCount < Order::kMostCodes)
        {
            order.go[order.goCount++] = number;
        }
    }
    return order;
}

// --- What the machine does -----------------------------------------------------------------------------------------

struct Point
{
    double x = 0;
    double y = 0;
    double z = 0;
};

// What a printer puts down
struct Bead
{
    enum class Kind : uint8_t
    {
        Outside,
        Inside, // Nobody sees it, or hardly.
        Support,
        Aside, // to clean the nozzle, and what is around the first layer
    };
    std::array<float, 2> from{};
    std::array<float, 2> to{};
    float top = 0;
    float height = 0;
    uint8_t tool = 0;
    Kind kind = Kind::Outside;
};

// Where another machine goes
struct Cut
{
    Point from;
    Point to;
    float power = 1; // of the laser
    enum class Kind : uint8_t
    {
        Working,
        Drilling, // at one place
        Off,
        Fast,
    };
    Kind kind = Kind::Working;
};

// Nothing if this is about something else
std::optional<Bead::Kind> KindOf(std::string_view name) noexcept
{
    using Kind = Bead::Kind;
    for (const std::string_view word : {"skirt"sv, "wipe"sv, "prime"sv, "custom"sv, "ooze"sv, "purge"sv, "shield"sv})
    {
        if (HasWord(name, word))
        {
            return Kind::Aside;
        }
    }
    if (HasWord(name, "support"sv))
    {
        return Kind::Support;
    }
    for (const std::string_view word : {"top"sv, "outer"sv, "external"sv, "overhang"sv, "skin"sv, "bridge"sv})
    {
        if (HasWord(name, word))
        {
            return Kind::Outside;
        }
    }
    for (const std::string_view word : {"fill"sv, "inner"sv, "internal"sv, "perimeter"sv, "sparse"sv})
    {
        if (HasWord(name, word))
        {
            return Kind::Inside;
        }
    }
    return std::nullopt;
}

class Machine
{
public:
    void Obey(std::string_view line)
    {
        const Order order = ReadOrder(line);
        if (!order.remark.empty())
        {
            ReadRemark(order);
        }
        if (!order.isOrder)
        {
            return;
        }
        if (order.Has('T') && order['T'] >= 0 && order['T'] < 256)
        {
            m_tool = static_cast<uint8_t>(order['T']);
        }
        const int number = order.Has('M') ? static_cast<int>(order['M']) : 0;
        ReadSwitch(number);
        if (order.Has('S') && number < 5)
        {
            m_power = order['S'];
            m_mostPower = std::max(m_mostPower, m_power);
        }
        bool isPlace = false; // The numbers do not say where to go.
        for (size_t i = 0; i < order.goCount; ++i)
        {
            isPlace |= ReadMode(static_cast<int>(std::lround(10 * order.go[i])), order);
        }
        const bool isMove =
            order.Has('X') || order.Has('Y') || order.Has('Z') || order.Has('E') || order.Has('I') || order.Has('J');
        constexpr int kSettings = 90; // Orders for a printer with such numbers have another use for the same letters.
        isPlace |= number >= kSettings && order.goCount == 0;
        if (isMove && !isPlace)
        {
            Go(order);
        }
    }

    std::vector<Bead> beads;
    std::vector<Cut> cuts;
    double mostPower() const noexcept { return m_mostPower; }
    bool isLathe() const noexcept { return m_isLathe && !m_hasY; }
    bool isLaser() const noexcept { return m_mostPower > 0 && !m_hasDepth; }
    bool hasKinds() const noexcept { return m_hasKinds; }

private:
    static constexpr size_t kMost = 6'000'000;

    // True if the order does not move anything, although it has numbers for the axes.
    bool ReadMode(int tenfold, const Order& order)
    {
        switch (tenfold)
        {
        case 0:
        case 10:
        case 20:
        case 30:
            m_motion = tenfold / 10;
            return false;
        case 170:
        case 180:
        case 190:
            m_plane = tenfold / 10;
            return false;
        case 200:
        case 210:
            m_unit = tenfold == 200 ? 25.4 : 1;
            return false;
        case 800:
            m_motion = 0;
            return false;
        case 900:
        case 910:
            m_isRelative = tenfold == 910;
            m_isFeedRelative = m_isRelative;
            return false;
        case 901:
        case 911:
            m_isMiddleFixed = tenfold == 901;
            return false;
        case 920:
            // From now on, this place is called like this.
            m_offset.x += order.Has('X') ? m_place.x - m_unit * order['X'] : 0;
            m_offset.y += order.Has('Y') ? m_place.y - m_unit * order['Y'] : 0;
            m_offset.z += order.Has('Z') ? m_place.z - m_unit * order['Z'] : 0;
            m_place = {order.Has('X') ? m_unit * order['X'] : m_place.x,
                       order.Has('Y') ? m_unit * order['Y'] : m_place.y,
                       order.Has('Z') ? m_unit * order['Z'] : m_place.z};
            m_feed = order.Has('E') ? m_unit * order['E'] : m_feed;
            return true;
        case 280:
            m_place = {};
            m_offset = {};
            return true;
        default:
            break;
        }
        constexpr int kFirstCycle = 810;
        constexpr int kLastCycle = 890;
        if (tenfold == 730 || (tenfold >= kFirstCycle && tenfold <= kLastCycle))
        {
            m_motion = kDrill;
            return false;
        }
        return tenfold == 40 || tenfold == 100 || tenfold == 530 || (tenfold >= 290 && tenfold < 400);
    }

    void ReadSwitch(int number) noexcept
    {
        switch (number)
        {
        case 3:
        case 4:
            m_isOn = true;
            break;
        case 5:
            m_isOn = false;
            m_hasSwitch = true;
            break;
        case 82:
        case 83:
            m_isFeedRelative = number == 83;
            break;
        default:
            break;
        }
    }

    void ReadRemark(const Order& order)
    {
        std::string_view text = order.remark;
        text.remove_prefix(std::min(text.find_first_not_of(' '), text.size()));
        const bool isKind = text.starts_with("TYPE:"sv) || text.starts_with("FEATURE:"sv) ||
                            text.starts_with("feature "sv) || (text.starts_with('\'') && HasWord(text, " path'"sv));
        const bool isLayer = text.starts_with("LAYER:"sv) || text.starts_with("LAYER_CHANGE"sv) ||
                             text.starts_with("BEGIN_LAYER"sv) ||
                             (text.starts_with("layer "sv) && text.size() > 6 && IsDigit(text[6]));
        if ((isKind || isLayer) && !m_hasBegun)
        {
            // Until then, the nozzle has been cleaned.
            m_hasBegun = true;
            std::ranges::for_each(beads, [](Bead& bead) { bead.kind = Bead::Kind::Aside; });
        }
        if (isKind)
        {
            m_kind = KindOf(text).value_or(Bead::Kind::Outside);
            m_hasKinds = true;
        }
        // Some programs say it behind every order.
        m_ownKind = order.isOrder && order.Has('E') ? KindOf(text) : std::nullopt;
    }

    void Go(const Order& order)
    {
        const Point before = m_place;
        const auto next = [&](char letter, double now) {
            const double number = m_unit * order[letter];
            return !order.Has(letter) ? now : m_isRelative ? now + number : number;
        };
        m_place = {next('X', before.x), next('Y', before.y), next('Z', before.z)};
        double fed = 0;
        if (order.Has('E'))
        {
            const double number = m_unit * order['E'];
            fed = m_isFeedRelative ? number : number - m_feed;
            m_feed = m_isFeedRelative ? m_feed + number : number;
        }
        m_hasY |= order.Has('Y');
        m_isLathe |= order.Has('X') && order.Has('Z');
        const bool isGoing = m_place.x != before.x || m_place.y != before.y;
        m_hasDepth |= m_place.z != before.z;
        const Point from = {before.x + m_offset.x, before.y + m_offset.y, before.z + m_offset.z};
        const Point to = {m_place.x + m_offset.x, m_place.y + m_offset.y, m_place.z + m_offset.z};
        if (m_motion == kDrill)
        {
            AddCut({.from = to, .to = to, .kind = Cut::Kind::Drilling});
            return;
        }
        const bool isArc =
            (m_motion == 2 || m_motion == 3) && m_plane == 17 && (order.Has('I') || order.Has('J') || order.Has('R'));
        if (isArc)
        {
            GoAround(order, from, to, fed);
        }
        else if (isGoing || m_place.z != before.z)
        {
            GoStraight(from, to, fed);
        }
    }

    void GoAround(const Order& order, const Point& from, const Point& to, double fed)
    {
        const bool isLeft = m_motion == 3;
        Point middle;
        if (order.Has('I') || order.Has('J'))
        {
            const double x = m_unit * (order.Has('I') ? order['I'] : 0);
            const double y = m_unit * (order.Has('J') ? order['J'] : 0);
            middle = m_isMiddleFixed ? Point{x + m_offset.x, y + m_offset.y} : Point{from.x + x, from.y + y};
        }
        else
        {
            // There are two circles with this radius. A negative one asks for the longer way around.
            const double radius = m_unit * order['R'];
            const double wide = to.x - from.x;
            const double high = to.y - from.y;
            const double length = std::hypot(wide, high);
            const double away = std::sqrt(std::max(radius * radius - length * length / 4, 0.0));
            const double side = (isLeft == (radius > 0) ? 1 : -1) * (length > 0 ? away / length : 0);
            middle = {(from.x + to.x) / 2 - side * high, (from.y + to.y) / 2 + side * wide};
        }
        constexpr double kTurn = 2 * std::numbers::pi;
        const double radius = std::hypot(from.x - middle.x, from.y - middle.y);
        const double begin = std::atan2(from.y - middle.y, from.x - middle.x);
        double turn = std::atan2(to.y - middle.y, to.x - middle.x) - begin;
        constexpr double kSame = 1e-6;
        if (isLeft)
        {
            turn += turn <= kSame ? kTurn : 0;
        }
        else
        {
            turn -= turn >= -kSame ? kTurn : 0;
        }
        constexpr double kStep = 0.12;
        const int steps = std::clamp(static_cast<int>(std::abs(turn) / kStep), 1, 60);
        Point last = from;
        for (int i = 1; i <= steps; ++i)
        {
            const double share = static_cast<double>(i) / steps;
            const double angle = begin + share * turn;
            const Point next = i == steps
                                   ? to
                                   : Point{middle.x + radius * std::cos(angle), middle.y + radius * std::sin(angle),
                                           from.z + share * (to.z - from.z)};
            GoStraight(last, next, fed / steps);
            last = next;
        }
    }

    void GoStraight(const Point& from, const Point& to, double fed)
    {
        constexpr double kLeast = 1e-6;
        if (fed > kLeast && m_motion != kDrill)
        {
            if (to.x != from.x || to.y != from.y)
            {
                AddBead(from, to);
            }
            return;
        }
        constexpr size_t kEnough = 50;
        if (beads.size() > kEnough)
        {
            cuts = {}; // This is a printer.
            return;
        }
        const bool isOff = (m_hasSwitch && !m_isOn) || (m_mostPower > 0 && m_power <= 0);
        AddCut({.from = from,
                .to = to,
                .power = static_cast<float>(m_power),
                .kind = m_motion == 0 ? Cut::Kind::Fast
                        : isOff       ? Cut::Kind::Off
                                      : Cut::Kind::Working});
    }

    void AddCut(const Cut& cut)
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), cuts.size() >= kMost);
        cuts.push_back(cut);
    }

    void AddBead(const Point& from, const Point& to)
    {
        // How high a layer is can be seen as soon as there is another one. A vase has only one, which goes up all the
        // time.
        constexpr double kLowest = 0.04;
        constexpr double kUsual = 0.2;
        const double rise = to.z - m_layer;
        if (m_lines == 0)
        {
            m_height = to.z > kLowest && to.z < 2 ? to.z : kUsual;
            m_layer = to.z;
        }
        else if (rise > kLowest)
        {
            m_height = rise < 40 * kLowest || rise < 1.5 * m_height ? rise : m_height;
            m_layer = to.z;
        }
        else if (rise < 0)
        {
            m_layer = to.z;
        }
        ++m_lines;
        constexpr double kFarAway = 1e7;
        if (!(std::max({std::abs(from.x), std::abs(from.y), std::abs(to.x), std::abs(to.y), std::abs(to.z)}) <
              kFarAway))
        {
            return;
        }
        const Bead bead{
            .from = {static_cast<float>(from.x), static_cast<float>(from.y)},
            .to = {static_cast<float>(to.x), static_cast<float>(to.y)},
            .top = static_cast<float>(to.z),
            .height = static_cast<float>(m_height),
            .tool = m_tool,
            .kind = m_ownKind.value_or(m_kind),
        };
        if (!beads.empty() && GoesOn(beads.back(), bead))
        {
            beads.back().to = bead.to;
            return;
        }
        m_error = 0;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), beads.size() >= kMost);
        beads.push_back(bead);
    }

    // Curves often consist of lines that are so short that nobody can see them.
    bool GoesOn(const Bead& last, const Bead& next) noexcept
    {
        if (last.to != next.from || last.top != next.top || last.tool != next.tool || last.kind != next.kind)
        {
            return false;
        }
        const double wide = next.to[0] - last.from[0];
        const double high = next.to[1] - last.from[1];
        const double x = last.to[0] - last.from[0];
        const double y = last.to[1] - last.from[1];
        const double length = std::hypot(wide, high);
        constexpr double kTolerance = 0.03;
        if (length <= 0 || x * wide + y * high < 0 || x * wide + y * high > length * length)
        {
            return false;
        }
        const double error = m_error + std::abs(x * high - y * wide) / length;
        if (error > kTolerance)
        {
            return false;
        }
        m_error = error;
        return true;
    }

    static constexpr int kDrill = 81;

    Point m_place;
    Point m_offset;
    double m_feed = 0;
    double m_unit = 1;
    double m_power = 0;
    double m_mostPower = 0;
    double m_layer = 0; // where the layer is that it prints
    double m_height = 0;
    double m_error = 0; // of the last bead, because lines have been left out
    size_t m_lines = 0;
    std::optional<Bead::Kind> m_ownKind;
    Bead::Kind m_kind = Bead::Kind::Outside;
    int m_motion = 0;
    int m_plane = 17;
    uint8_t m_tool = 0;
    bool m_isRelative = false;
    bool m_isFeedRelative = false;
    bool m_isMiddleFixed = false;
    bool m_isOn = false;
    bool m_hasSwitch = false;
    bool m_hasBegun = false;
    bool m_hasKinds = false;
    bool m_hasY = false;
    bool m_hasDepth = false;
    bool m_isLathe = false;
};

// --- Printers ------------------------------------------------------------------------------------------------------

// The colours of the filaments, if somebody has told them to the program. Black would hide the shape.
std::vector<Model::Color> FindColors(std::string_view text)
{
    std::vector<Model::Color> colors;
    size_t place = std::min(text.find("; filament_colour = "sv), text.find("; extruder_colour = "sv));
    if (place == text.npos)
    {
        return colors;
    }
    const std::string_view line = text.substr(place, text.find('\n', place) - place);
    for (place = line.find('#'); place != line.npos; place = line.find('#', place + 1))
    {
        uint32_t number = 0;
        const std::string_view digits = line.substr(place + 1, 6);
        std::from_chars(digits.data(), digits.data() + digits.size(), number, 16);
        const auto lighter = [&](int shift) {
            constexpr int kDarkest = 45;
            return static_cast<uint8_t>(kDarkest + static_cast<int>(number >> shift & 0xff) * (255 - kDarkest) / 255);
        };
        colors.push_back({lighter(16), lighter(8), lighter(0)});
    }
    return colors;
}

// How much of the bed is covered, in squares of a few millimetres
class Bed
{
public:
    void Cover(const Bead& bead)
    {
        ForAll(bead, [&](uint64_t square, float length) { m_lengths[square] += length; });
    }
    // Only a line, with nothing beside it
    bool IsThin(std::span<const Bead> beads) const
    {
        constexpr float kWidth = 0.45f;
        constexpr float kHalf = 0.5f * kSquare * kSquare / kWidth;
        float thin = 0;
        float all = 0;
        for (const Bead& bead : beads)
        {
            ForAll(bead, [&](uint64_t square, float length) {
                all += length;
                thin += m_lengths.at(square) < kHalf ? length : 0;
            });
        }
        return 2 * thin > all;
    }

private:
    static constexpr float kSquare = 4;

    template <typename F>
    static void ForAll(const Bead& bead, F call)
    {
        constexpr int kMostSteps = 2000;
        const float x = bead.to[0] - bead.from[0];
        const float y = bead.to[1] - bead.from[1];
        const float length = std::hypot(x, y);
        const int steps = std::clamp(static_cast<int>(length), 1, kMostSteps);
        const auto toNumber = [](float place) {
            return static_cast<uint32_t>(static_cast<int>(std::clamp(place / kSquare, -1e6f, 1e6f)));
        };
        for (int i = 0; i < steps; ++i)
        {
            const float share = (static_cast<float>(i) + 0.5f) / static_cast<float>(steps);
            const uint64_t column = toNumber(bead.from[0] + share * x);
            call(column << 32 | toNumber(bead.from[1] + share * y), length / static_cast<float>(steps));
        }
    }

    std::unordered_map<uint64_t, float> m_lengths;
};

// Around the first layer there often is a line, and at the edge of the bed some plastic that has cleaned the nozzle. If
// no remark says so, it is a line on which nothing stands, and which has nothing beside it.
void FindWhatIsAside(std::vector<Bead>& beads)
{
    std::vector<float> heights(beads.size());
    std::ranges::transform(beads, heights.begin(), &Bead::top);
    std::ranges::sort(heights);
    const auto [last, end] = std::ranges::unique(heights);
    heights.erase(last, end);
    constexpr size_t kFewest = 5;
    if (heights.size() < kFewest)
    {
        return;
    }
    // Printers clean the nozzle a bit above the first layer.
    constexpr float kLow = 1;
    const float third = std::max(heights[2], std::min(kLow, heights.back() / 5));
    Bed bed;
    std::array<float, 2> least = {INFINITY, INFINITY};
    std::array<float, 2> most = {-INFINITY, -INFINITY};
    for (const Bead& bead : beads)
    {
        if (bead.top < third)
        {
            bed.Cover(bead);
            continue;
        }
        for (size_t axis = 0; axis < 2; ++axis)
        {
            least[axis] = std::min({least[axis], bead.from[axis], bead.to[axis]});
            most[axis] = std::max({most[axis], bead.from[axis], bead.to[axis]});
        }
    }
    constexpr float kBeside = 1.5f;
    const auto isOutside = [&](const std::array<float, 2>& place) {
        return place[0] < least[0] - kBeside || place[0] > most[0] + kBeside || place[1] < least[1] - kBeside ||
               place[1] > most[1] + kBeside;
    };
    for (size_t begin = 0; begin < beads.size();)
    {
        size_t next = begin + 1;
        while (next < beads.size() && beads[next].from == beads[next - 1].to && beads[next].top == beads[begin].top)
        {
            ++next;
        }
        const std::span line(&beads[begin], next - begin);
        const auto isBeside = [&](const Bead& bead) { return isOutside(bead.from) || isOutside(bead.to); };
        if (line.front().top < third && std::ranges::any_of(line, isBeside) && bed.IsThin(line))
        {
            std::ranges::for_each(line, [](Bead& bead) { bead.kind = Bead::Kind::Aside; });
        }
        begin = next;
    }
}

// Every line of plastic becomes a box, of which only the top and the side in front are there.
Model BuildPrint(std::vector<Bead> beads, const std::vector<Model::Color>& colors, bool hasKinds)
{
    if (!hasKinds)
    {
        FindWhatIsAside(beads);
    }
    const auto isAside = [](const Bead& bead) { return bead.kind == Bead::Kind::Aside; };
    if (!std::ranges::all_of(beads, isAside))
    {
        std::erase_if(beads, isAside);
    }
    constexpr size_t kMostBeads = 1'000'000;
    if (beads.size() > kMostBeads)
    {
        std::erase_if(beads, [](const Bead& bead) { return bead.kind == Bead::Kind::Inside; });
    }
    if (beads.size() > kMostBeads)
    {
        // One of several layers becomes higher, and the others are left out.
        std::vector<float> heights(beads.size());
        std::ranges::transform(beads, heights.begin(), &Bead::top);
        std::ranges::sort(heights);
        const auto [last, end] = std::ranges::unique(heights);
        heights.erase(last, end);
        const size_t every = beads.size() / kMostBeads + 1;
        std::erase_if(beads, [&](const Bead& bead) {
            const auto layer = std::ranges::lower_bound(heights, bead.top) - heights.begin();
            return static_cast<size_t>(layer) % every != 0;
        });
        std::ranges::for_each(beads, [&](Bead& bead) { bead.height *= static_cast<float>(every); });
    }

    Model model;
    model.triangles.reserve(4 * beads.size());
    const Model::Point viewer = ModelReader::TowardsViewer();
    for (const Bead& bead : beads)
    {
        constexpr float kWidth = 0.45f;
        constexpr float kNozzle = 1.5f; // how much wider than high a line is, if the printer is very large
        const float width = std::max(kWidth, bead.height > 1 ? kNozzle * bead.height : 0);
        const float x = bead.to[0] - bead.from[0];
        const float y = bead.to[1] - bead.from[1];
        const float length = std::max(std::hypot(x, y), 1e-6f);
        std::array<float, 2> along = {x / length, y / length};
        std::array<float, 2> side = {-along[1], along[0]};
        if (side[0] * viewer[0] + side[1] * viewer[1] < 0)
        {
            side = {-side[0], -side[1]};
        }
        const float beyond = length > width ? 0.45f * width : 0; // so that there is no gap at a corner
        const auto corner = [&](const std::array<float, 2>& place, float further, float outside, float up) {
            return Model::Point{place[0] + further * along[0] + outside * side[0],
                                place[1] + further * along[1] + outside * side[1], up};
        };
        const float low = bead.top - bead.height;
        const Model::Point front1 = corner(bead.from, -beyond, width / 2, bead.top);
        const Model::Point front2 = corner(bead.to, beyond, width / 2, bead.top);
        const Model::Point back1 = corner(bead.from, -beyond, -width / 2, bead.top);
        const Model::Point back2 = corner(bead.to, beyond, -width / 2, bead.top);
        const Model::Point low1 = {front1[0], front1[1], low};
        const Model::Point low2 = {front2[0], front2[1], low};
        constexpr Model::Color kSupport = {196, 196, 196};
        const Model::Color color = bead.kind == Bead::Kind::Support ? kSupport
                                   : colors.empty()                 ? Model::kPlastic
                                                                    : colors[bead.tool % colors.size()];
        model.triangles.push_back({{front1, front2, back2}, color});
        model.triangles.push_back({{front1, back2, back1}, color});
        model.triangles.push_back({{low1, low2, front2}, color});
        model.triangles.push_back({{low1, front2, front1}, color});
    }
    return model;
}

// --- Other machines ------------------------------------------------------------------------------------------------

// Lines on paper, as somebody sees them who stands above the machine
Drawing DrawCuts(std::vector<Cut> cuts, const Machine& machine)
{
    // Between two places, a machine goes up. Not all programs say that this is a fast move.
    double highest = -INFINITY;
    double lowest = INFINITY;
    for (const Cut& cut : cuts)
    {
        highest = std::max({highest, cut.from.z, cut.to.z});
        lowest = std::min({lowest, cut.from.z, cut.to.z});
    }
    const bool isLathe = machine.isLathe();
    const bool isLaser = machine.isLaser();
    const double air = highest - 1e-6 * std::max(1.0, highest - lowest);
    const auto isInAir = [&](const Cut& cut) { return !isLathe && cut.from.z >= air && cut.to.z >= air; };
    // Some never switch anything on, or only know fast moves.
    Cut::Kind most = Cut::Kind::Fast;
    for (const Cut& cut : cuts)
    {
        const bool goes = cut.from.x != cut.to.x || cut.from.y != cut.to.y || cut.kind == Cut::Kind::Drilling;
        most = goes ? std::min(most, std::max(cut.kind, Cut::Kind::Drilling)) : most;
    }
    const auto isWorking = [&](const Cut& cut) { return cut.kind <= most; };
    const bool hasDepth = std::ranges::any_of(cuts, [&](const Cut& cut) { return isWorking(cut) && !isInAir(cut); });
    std::erase_if(cuts, [&](const Cut& cut) { return !isWorking(cut) || (hasDepth && isInAir(cut)); });

    // Many begin with a way to the first place where they work, from where the machine is when somebody switches it on.
    const auto begin =
        std::ranges::find_if(cuts, [](const Cut& cut) { return cut.from.x != cut.to.x || cut.from.y != cut.to.y; });
    const auto isStart = [](const Point& point) { return point.x == 0 && point.y == 0; };
    if (begin != cuts.end() && isStart(begin->from) &&
        std::none_of(begin + 1, cuts.end(), [&](const Cut& cut) { return isStart(cut.from) || isStart(cut.to); }))
    {
        cuts.erase(begin);
    }

    double top = -INFINITY;
    for (const Cut& cut : cuts)
    {
        top = std::max(top, std::min(cut.from.z, cut.to.z));
    }
    const double deep = std::max(top - lowest, 1e-9);
    const bool isFlat = top - lowest < 1e-6;
    const auto toPlace = [&](const Point& point) {
        return isLathe ? Place{point.z, point.x} : Place{point.x, point.y};
    };

    Drawing drawing;
    double all = 0;
    Place least = {INFINITY, INFINITY};
    Place greatest = {-INFINITY, -INFINITY};
    std::vector<Place> holes;
    bool isDeep = false; // It has just gone down here.
    const Cut* last = nullptr;
    int lastShade = -1;
    for (const Cut& cut : cuts)
    {
        const Place from = toPlace(cut.from);
        const Place to = toPlace(cut.to);
        for (const Place& place : {from, to})
        {
            least = {std::min(least.x, place.x), std::min(least.y, place.y)};
            greatest = {std::max(greatest.x, place.x), std::max(greatest.y, place.y)};
        }
        if (cut.kind == Cut::Kind::Drilling || (from.x == to.x && from.y == to.y))
        {
            isDeep = isDeep || cut.kind == Cut::Kind::Drilling || cut.to.z < cut.from.z;
            if (isDeep && (holes.empty() || holes.back().x != to.x || holes.back().y != to.y))
            {
                holes.push_back(to);
            }
            continue;
        }
        if (isDeep && !holes.empty() && holes.back().x == from.x && holes.back().y == from.y)
        {
            holes.pop_back(); // This is where a line begins.
        }
        isDeep = false;
        // The deeper, or the stronger the laser is, the darker.
        constexpr int kShades = 24;
        const double share = isLaser             ? cut.power / machine.mostPower()
                             : isLathe || isFlat ? 1
                                                 : (top - std::min(cut.from.z, cut.to.z)) / deep;
        const int shade = static_cast<int>(std::lround(kShades * std::clamp(share, 0.0, 1.0)));
        const bool goesOn = last && shade == lastShade && last->to.x == cut.from.x && last->to.y == cut.from.y &&
                            last->to.z == cut.from.z;
        if (!goesOn)
        {
            const double dark = static_cast<double>(shade) / kShades;
            const auto mix = [&](double bright, double darkest) {
                return static_cast<uint8_t>(bright + (darkest - bright) * dark);
            };
            const Drawing::Color color = isLaser ? Drawing::Color{mix(245, 40), mix(240, 24), mix(232, 16)}
                                                 : Drawing::Color{mix(96, 18), mix(150, 58), mix(204, 120)};
            drawing.strokes.push_back({.places = {from}, .color = color});
        }
        drawing.strokes.back().places.push_back(to);
        all += std::hypot(to.x - from.x, to.y - from.y);
        last = &cut;
        lastShade = shade;
    }

    const double longer = std::max(greatest.x - least.x, greatest.y - least.y);
    constexpr double kSmallest = 1e-6;
    THROW_HR_IF(kNothing, longer < kSmallest);
    const double area = std::max(greatest.x - least.x, longer / 50) * std::max(greatest.y - least.y, longer / 50);
    // Where lines are so close to each other that they would become a black square, they are as wide as their distance.
    constexpr double kPixels = 256;
    if (all * longer / kPixels > 0.7 * area)
    {
        drawing.isToScale = true;
        constexpr double kOverlap = 1.25; // so that no light comes through
        std::ranges::for_each(drawing.strokes, [&](Drawing::Stroke& stroke) { stroke.width = kOverlap * area / all; });
    }
    THROW_HR_IF(kNothing, drawing.strokes.empty() && holes.size() < 2);
    for (const Place& hole : holes)
    {
        constexpr double kRadius = 0.006;
        constexpr int kCorners = 12;
        Drawing::Stroke circle{.color = {18, 58, 120}, .width = longer * kRadius};
        for (int i = 0; i <= kCorners; ++i)
        {
            const double angle = 2 * std::numbers::pi * i / kCorners;
            circle.places.push_back(
                {hole.x + longer * kRadius * std::cos(angle), hole.y + longer * kRadius * std::sin(angle)});
        }
        drawing.strokes.push_back(std::move(circle));
    }
    return drawing;
}

} // namespace

bool IsToolPath(std::span<const uint8_t> beginning, const wchar_t* name) noexcept
{
    if (beginning.empty() || std::ranges::find(beginning, uint8_t{0}) != beginning.end())
    {
        return false; // no text
    }
    const wchar_t* const extension = name ? PathFindExtensionW(name) : L"";
    for (const wchar_t* const known : {L".gcode", L".gco", L".g", L".gc", L".nc", L".ngc", L".tap", L".cnc"})
    {
        if (_wcsicmp(known, extension) == 0)
        {
            return true;
        }
    }
    return beginning.front() == ';';
}

std::unique_ptr<PictureReader> OpenToolPath(std::span<const uint8_t> file)
{
    std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    Machine machine;
    for (std::string_view rest = text; !rest.empty();)
    {
        const size_t end = std::min(rest.find_first_of("\r\n"), rest.size()); // also on old Macs
        machine.Obey(rest.substr(0, end));
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    constexpr size_t kFewest = 10;
    if (machine.beads.size() >= kFewest)
    {
        return std::make_unique<ModelReader>(
            BuildPrint(std::move(machine.beads), FindColors(text), machine.hasKinds()));
    }
    THROW_HR_IF(kNothing, machine.cuts.empty());
    return std::make_unique<DrawingReader>(DrawCuts(std::move(machine.cuts), machine));
}

} // namespace lc
