#include "pch.h"

#include "common/unpack.h"
#include "office/odf_chart.h"
#include "office/odf_painter.h"
#include "office/outlines.h"
#include "office/package.h"

#include <charconv>
#include <cmath>
#include <functional>
#include <numbers>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Point = D2D1_POINT_2F;
using Matrix = D2D1::Matrix3x2F;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr auto kGroup = "graphic-properties"sv;
// What LibreOffice takes if nobody says anything
constexpr uint32_t kUsualFill = 0xff729fcf;
constexpr uint32_t kUsualStroke = 0xff3465a4;

bool IsOneOf(std::string_view name, std::initializer_list<std::string_view> names) noexcept
{
    return std::ranges::find(names, name) != names.end();
}

// Letters and numbers one after the other, with spaces or commas between them
class Words
{
public:
    explicit Words(std::string_view text) noexcept : m_rest(text) {}

    // Empty at the end. A letter that says what follows is a word of its own, and so is a number.
    std::string_view Next() noexcept
    {
        m_rest.remove_prefix(std::min(m_rest.find_first_not_of(" ,\t\r\n"), m_rest.size()));
        if (m_rest.empty())
        {
            return {};
        }
        size_t length = 1;
        const char first = m_rest[0];
        if (first == '?' || first == '$')
        {
            length = std::min(m_rest.find_first_of(" ,\t\r\n", 1), m_rest.size());
        }
        else if (islower(static_cast<unsigned char>(first)) && first != 'z')
        {
            // A name such as "right". In a path, another letter can only follow a "z".
            length = std::min(m_rest.find_first_not_of("abcdefghijklmnopqrstuvwxyz", 1), m_rest.size());
        }
        else if (!isalpha(static_cast<unsigned char>(first)))
        {
            float number = 0;
            const char* const begin = m_rest.data() + (first == '+' ? 1 : 0);
            const auto [end, error] = std::from_chars(begin, m_rest.data() + m_rest.size(), number);
            length = error == std::errc() ? static_cast<size_t>(end - m_rest.data()) : 1;
        }
        const std::string_view word = m_rest.substr(0, length);
        m_rest.remove_prefix(length);
        return word;
    }

private:
    std::string_view m_rest;
};

struct Box
{
    float left = 0;
    float top = 0;
    float width = 0;
    float height = 0;
};

Box ReadBox(std::string_view text) noexcept
{
    Words words(text);
    std::array<float, 4> numbers{};
    std::ranges::generate(numbers, [&] { return ToNumber(words.Next()); });
    return {numbers[0], numbers[1], numbers[2], numbers[3]};
}

// "rotate (0.5) translate (2cm 3cm)", one after the other. Angles go the other way round than usual.
Matrix ReadTransform(std::string_view text)
{
    Matrix matrix = Matrix::Identity();
    while (!text.empty())
    {
        const size_t begin = std::min(text.find('('), text.size());
        const size_t end = std::min(text.find(')'), text.size());
        std::string_view name = text.substr(0, begin);
        name.remove_prefix(std::min(name.find_first_not_of(" ,"), name.size()));
        std::vector<std::string_view> parts;
        for (std::string_view rest = begin < end ? text.substr(begin + 1, end - begin - 1) : ""sv; !rest.empty();)
        {
            rest.remove_prefix(std::min(rest.find_first_not_of(" ,"), rest.size()));
            const std::string_view part = rest.substr(0, rest.find_first_of(" ,"));
            rest.remove_prefix(part.size());
            if (!part.empty())
            {
                parts.push_back(part);
            }
        }
        const auto lengthAt = [&](size_t index) { return index < parts.size() ? ToPoints(parts[index]) : 0; };
        const auto numberAt = [&](size_t index, float usual) {
            return index < parts.size() ? ToNumber(parts[index], usual) : usual;
        };
        if (name.starts_with("rotate"sv))
        {
            matrix = matrix * Matrix::Rotation(-numberAt(0, 0) * 180 / kPi);
        }
        else if (name.starts_with("translate"sv))
        {
            matrix = matrix * Matrix::Translation(lengthAt(0), lengthAt(1));
        }
        else if (name.starts_with("scale"sv))
        {
            matrix = matrix * Matrix::Scale(numberAt(0, 1), numberAt(1, numberAt(0, 1)));
        }
        else if (name.starts_with("skewX"sv))
        {
            matrix = matrix * Matrix::Skew(-numberAt(0, 0) * 180 / kPi, 0);
        }
        else if (name.starts_with("matrix"sv))
        {
            matrix = matrix *
                     Matrix(numberAt(0, 1), numberAt(1, 0), numberAt(2, 0), numberAt(3, 1), lengthAt(4), lengthAt(5));
        }
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return matrix;
}

// An arc of an ellipse, as SVG describes it: with both ends, and which of four possible ones it is
void AddArcTo(Outline& outline, Point from, float width, float height, float angle, bool isLarge, bool isClockwise,
              Point to)
{
    width = std::abs(width);
    height = std::abs(height);
    if (width < 1e-6f || height < 1e-6f || (from.x == to.x && from.y == to.y))
    {
        outline.LineTo(to.x, to.y);
        return;
    }
    const float cosine = std::cos(angle);
    const float sine = std::sin(angle);
    const float x = (cosine * (from.x - to.x) + sine * (from.y - to.y)) / 2;
    const float y = (cosine * (from.y - to.y) - sine * (from.x - to.x)) / 2;
    const float size = x * x / (width * width) + y * y / (height * height);
    if (size > 1)
    {
        width *= std::sqrt(size);
        height *= std::sqrt(size);
    }
    const float all = width * width * y * y + height * height * x * x;
    const float share = std::sqrt(std::max((width * width * height * height - all) / all, 0.0f)) *
                        (isLarge == isClockwise ? -1.0f : 1.0f);
    const Point middle = {share * width * y / height, -share * height * x / width};
    const Point center = {cosine * middle.x - sine * middle.y + (from.x + to.x) / 2,
                          sine * middle.x + cosine * middle.y + (from.y + to.y) / 2};
    const float begin = std::atan2((y - middle.y) / height, (x - middle.x) / width);
    float sweep = std::atan2((-y - middle.y) / height, (-x - middle.x) / width) - begin;
    sweep += isClockwise && sweep < 0 ? 2 * kPi : !isClockwise && sweep > 0 ? -2 * kPi : 0;
    const int steps = std::max(2, static_cast<int>(std::ceil(std::abs(sweep) / (kPi / 24))));
    for (int i = 1; i <= steps; ++i)
    {
        const float at = begin + sweep * static_cast<float>(i) / static_cast<float>(steps);
        const Point place = {width * std::cos(at), height * std::sin(at)};
        outline.LineTo(center.x + cosine * place.x - sine * place.y, center.y + sine * place.x + cosine * place.y);
    }
}

// What SVG calls a path, such as "M0 0 L10 10 z". Every place is given to a function that says where it really is.
Outline ReadPath(std::string_view text, const std::function<Point(Point place)>& toPage)
{
    constexpr size_t kMostSteps = 100'000;
    Outline outline;
    Words words(text);
    char command = 0;
    Point now{};
    Point first{};
    Point last{}; // what attracted the end of the last curve
    std::string_view word = words.Next();
    const auto take = [&] {
        const float number = ToNumber(word);
        word = words.Next();
        return number;
    };
    while (!word.empty() && outline.steps.size() < kMostSteps)
    {
        const bool isCommand = isalpha(static_cast<unsigned char>(word[0])) != 0;
        if (isCommand)
        {
            command = word[0];
            word = words.Next();
        }
        else if (command == 0 || command == 'z' || command == 'Z')
        {
            break;
        }
        const bool isRelative = islower(static_cast<unsigned char>(command)) != 0;
        const Point origin = isRelative ? now : Point{};
        const auto takePoint = [&] {
            const float x = take();
            const float y = take();
            return Point{origin.x + x, origin.y + y};
        };
        const auto lineTo = [&](Point place) {
            const Point there = toPage(place);
            outline.LineTo(there.x, there.y);
            now = last = place;
        };
        switch (toupper(static_cast<unsigned char>(command)))
        {
        case 'M':
        {
            now = first = last = takePoint();
            const Point there = toPage(now);
            outline.MoveTo(there.x, there.y);
            command = isRelative ? 'l' : 'L'; // Others behind it are lines.
            break;
        }
        case 'L':
            lineTo(takePoint());
            break;
        case 'H':
            lineTo({origin.x + take(), now.y});
            break;
        case 'V':
            lineTo({now.x, origin.y + take()});
            break;
        case 'C':
        case 'S':
        {
            const bool isShort = toupper(static_cast<unsigned char>(command)) == 'S';
            const Point one = isShort ? Point{2 * now.x - last.x, 2 * now.y - last.y} : takePoint();
            const Point other = takePoint();
            const Point end = takePoint();
            outline.CurveTo(toPage(one), toPage(other), toPage(end));
            last = other;
            now = end;
            break;
        }
        case 'Q':
        case 'T':
        {
            const bool isShort = toupper(static_cast<unsigned char>(command)) == 'T';
            const Point middle = isShort ? Point{2 * now.x - last.x, 2 * now.y - last.y} : takePoint();
            const Point end = takePoint();
            outline.CurveTo(toPage(middle), toPage(end));
            last = middle;
            now = end;
            break;
        }
        case 'A':
        {
            const float width = take();
            const float height = take();
            const float angle = take() * kPi / 180;
            const bool isLarge = take() != 0;
            const bool isClockwise = take() != 0;
            const Point end = takePoint();
            Outline arc;
            AddArcTo(arc, now, width, height, angle, isLarge, isClockwise, end);
            std::ranges::for_each(arc.places, lineTo);
            now = last = end;
            break;
        }
        case 'Z':
            outline.Close();
            now = last = first;
            break;
        default:
            return outline;
        }
    }
    return outline;
}

} // namespace

// --- Shapes that anybody can make up --------------------------------------------------------------------------------

// They say with formulas where everything is, such as "right-?f0". The numbers after a dollar sign are those that
// people can change with the mouse.
class OdfPainter::Formula
{
public:
    Formula(const Xml& geometry, const D2D1_SIZE_F& size) : m_box(ReadBox(geometry["viewBox"])), m_size(size)
    {
        Words modifiers(geometry["modifiers"]);
        for (std::string_view word = modifiers.Next(); !word.empty(); word = modifiers.Next())
        {
            m_modifiers.push_back(ToNumber(word));
        }
        for (const Xml& equation : geometry.Items())
        {
            if (equation.Name() == "equation"sv)
            {
                m_equations.try_emplace(equation["name"], equation["formula"]);
            }
        }
        // The usual box. If it is there without a size, it is as large as the shape.
        constexpr float kUsual = 21600;
        const bool isGiven = !geometry["viewBox"].empty();
        m_box.width = m_box.width > 0 ? m_box.width : isGiven ? ToHundredths(size.width) : kUsual;
        m_box.height = m_box.height > 0 ? m_box.height : isGiven ? ToHundredths(size.height) : kUsual;
    }

    // Of a single word of the path: a number, "?f0" or "$0"
    float Evaluate(std::string_view word)
    {
        m_rest = word;
        return ReadSum(0);
    }

    Point ToShape(float x, float y) const noexcept
    {
        return {(x - m_box.left) * m_size.width / m_box.width, (y - m_box.top) * m_size.height / m_box.height};
    }

private:
    static float ToHundredths(float points) noexcept { return std::max(points * 2540 / 72, 1.0f); }

    void SkipSpaces() noexcept { m_rest.remove_prefix(std::min(m_rest.find_first_not_of(" \t\r\n"), m_rest.size())); }

    bool Take(char letter) noexcept
    {
        SkipSpaces();
        const bool isThere = m_rest.starts_with(letter);
        m_rest.remove_prefix(isThere ? 1 : 0);
        return isThere;
    }

    float ReadSum(int depth)
    {
        float value = ReadProduct(depth);
        while (true)
        {
            if (Take('+'))
            {
                value += ReadProduct(depth);
            }
            else if (Take('-'))
            {
                value -= ReadProduct(depth);
            }
            else
            {
                return value;
            }
        }
    }

    float ReadProduct(int depth)
    {
        float value = ReadValue(depth);
        while (true)
        {
            if (Take('*'))
            {
                value *= ReadValue(depth);
            }
            else if (Take('/'))
            {
                const float other = ReadValue(depth);
                value = other != 0 ? value / other : 0;
            }
            else
            {
                return value;
            }
        }
    }

    float ReadValue(int depth)
    {
        constexpr int kMostInside = 100;
        constexpr int kMostSteps = 100'000; // Every formula can use others several times.
        if (depth > kMostInside || ++m_steps > kMostSteps)
        {
            m_rest = {};
            return 0;
        }
        if (Take('-'))
        {
            return -ReadValue(depth + 1);
        }
        if (Take('+'))
        {
            return ReadValue(depth + 1);
        }
        if (Take('('))
        {
            const float value = ReadSum(depth + 1);
            Take(')');
            return value;
        }
        if (Take('$'))
        {
            const auto index = static_cast<size_t>(std::max(ReadNumber(), 0.0f));
            return index < m_modifiers.size() ? m_modifiers[index] : 0;
        }
        const bool isReference = Take('?');
        SkipSpaces();
        if (!isReference && !m_rest.empty() && !isalpha(static_cast<unsigned char>(m_rest[0])))
        {
            const size_t before = m_rest.size();
            const float number = ReadNumber();
            m_rest.remove_prefix(m_rest.size() == before ? 1 : 0); // otherwise, this would never end
            return m_rest.size() == before ? 0 : number;
        }
        size_t length = 0;
        while (length < m_rest.size() && (isalnum(static_cast<unsigned char>(m_rest[length])) || m_rest[length] == '_'))
        {
            ++length;
        }
        const std::string_view name = m_rest.substr(0, length);
        m_rest.remove_prefix(length);
        return isReference ? ReadReference(name, depth) : Take('(') ? ReadFunction(name, depth) : ReadName(name);
    }

    float ReadNumber() noexcept
    {
        float number = 0;
        const auto [end, error] = std::from_chars(m_rest.data(), m_rest.data() + m_rest.size(), number);
        m_rest.remove_prefix(error == std::errc() ? static_cast<size_t>(end - m_rest.data()) : 0);
        return error == std::errc() && std::isfinite(number) ? number : 0;
    }

    float ReadReference(std::string_view name, int depth)
    {
        if (const auto known = m_known.find(name); known != m_known.end())
        {
            return known->second;
        }
        const auto found = m_equations.find(name);
        if (found == m_equations.end())
        {
            return 0;
        }
        const std::string_view rest = std::exchange(m_rest, found->second);
        const float value = ReadSum(depth + 1);
        m_rest = rest;
        m_known.emplace(name, value);
        return value;
    }

    float ReadFunction(std::string_view name, int depth)
    {
        std::array<float, 3> values{};
        size_t count = 0;
        do
        {
            const float value = ReadSum(depth + 1);
            values[std::min<size_t>(count++, 2)] = value;
        } while (Take(',') && count < 10);
        Take(')');
        const auto [one, two, three] = values;
        const float result = name == "abs"sv     ? std::abs(one)
                             : name == "sqrt"sv  ? std::sqrt(std::max(one, 0.0f))
                             : name == "sin"sv   ? std::sin(one)
                             : name == "cos"sv   ? std::cos(one)
                             : name == "tan"sv   ? std::tan(one)
                             : name == "atan"sv  ? std::atan(one)
                             : name == "atan2"sv ? std::atan2(one, two)
                             : name == "min"sv   ? std::min(one, two)
                             : name == "max"sv   ? std::max(one, two)
                             : name == "if"sv    ? (one > 0 ? two : three)
                                                 : 0;
        return std::isfinite(result) ? result : 0;
    }

    float ReadName(std::string_view name) const noexcept
    {
        return name == "pi"sv              ? kPi
               : name == "left"sv          ? m_box.left
               : name == "top"sv           ? m_box.top
               : name == "right"sv         ? m_box.left + m_box.width
               : name == "bottom"sv        ? m_box.top + m_box.height
               : name == "width"sv         ? m_box.width
               : name == "height"sv        ? m_box.height
               : name == "logwidth"sv      ? ToHundredths(m_size.width)
               : name == "logheight"sv     ? ToHundredths(m_size.height)
               : name.starts_with("has"sv) ? 1.0f
                                           : 0.0f;
    }

    Box m_box;
    D2D1_SIZE_F m_size;
    std::vector<float> m_modifiers;
    std::map<std::string_view, std::string_view> m_equations;
    std::map<std::string_view, float> m_known;
    std::string_view m_rest;
    int m_steps = 0;
};

namespace
{

// The part of an ellipse in a frame that begins in the direction of one place and ends in that of another one
void AddArcBetween(Outline& outline, const Frame& frame, Point from, Point to, bool isClockwise, bool isNew)
{
    const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
    const float width = std::max(std::abs(frame.Width()) / 2, 1e-3f);
    const float height = std::max(std::abs(frame.Height()) / 2, 1e-3f);
    const auto angleTo = [&](Point place) {
        return std::atan2((place.y - middle.y) / height, (place.x - middle.x) / width);
    };
    const float begin = angleTo(from);
    float sweep = angleTo(to) - begin;
    sweep += isClockwise && sweep <= 0 ? 2 * kPi : !isClockwise && sweep >= 0 ? -2 * kPi : 0;
    AddArc(outline, middle, width, height, begin, sweep, isNew);
}

} // namespace

OdfPainter::Area OdfPainter::ReadArea(const Xml& shape, const D2D1_SIZE_F& size) const
{
    const Frame whole = {0, 0, size.width, size.height};
    Area area{.outline = Outline::Around(whole), .text = whole};
    const std::string_view name = shape.Name();
    if (name == "ellipse"sv || name == "circle"sv)
    {
        const Point middle = {size.width / 2, size.height / 2};
        const std::string_view kind = shape["kind"];
        const bool isWhole = kind.empty() || kind == "full"sv;
        // Angles go the other way round.
        const float begin = isWhole ? 0 : -ToNumber(shape["start-angle"]) * kPi / 180;
        float sweep = isWhole ? 2 * kPi : -ToNumber(shape["end-angle"]) * kPi / 180 - begin;
        sweep += !isWhole && sweep >= 0 ? -2 * kPi : 0;
        area.outline = {};
        AddArc(area.outline, middle, size.width / 2, size.height / 2, begin, sweep, true);
        area.isOpen = kind == "arc"sv;
        if (kind == "section"sv)
        {
            area.outline.LineTo(middle.x, middle.y);
        }
        if (!area.isOpen)
        {
            area.outline.Close();
        }
        constexpr float kInside = 0.146f; // of a circle, for a square in it
        area.text = {size.width * kInside, size.height * kInside, size.width * (1 - kInside),
                     size.height * (1 - kInside)};
        return area;
    }
    if (name == "rect"sv || name == "caption"sv || name == "frame"sv)
    {
        const float radius = ToPoints(shape["corner-radius"]);
        const float shorter = std::min(size.width, size.height);
        if (radius > 0 && shorter > 0)
        {
            const float share = std::min(radius / shorter, 0.5f) * 100'000;
            area.outline = MakeNamedOutline("roundRect", whole, {{"adj", share}}).outline;
        }
        return area;
    }
    if (name == "polygon"sv || name == "polyline"sv || name == "path"sv)
    {
        const Box box = ReadBox(shape["viewBox"]);
        const auto toPage = [&](Point place) {
            const float width = box.width > 0 ? size.width / box.width : 0;
            const float height = box.height > 0 ? size.height / box.height : 0;
            return Point{(place.x - box.left) * width, (place.y - box.top) * height};
        };
        if (name == "path"sv)
        {
            area.outline = ReadPath(shape["d"], toPage);
            area.isOpen = area.outline.steps.empty() || area.outline.steps.back() != Outline::Step::Close;
            return area;
        }
        area.outline = {};
        Words words(shape["points"]);
        for (std::string_view x = words.Next(); !x.empty(); x = words.Next())
        {
            const Point place = toPage({ToNumber(x), ToNumber(words.Next())});
            area.outline.LineTo(place.x, place.y);
        }
        area.isOpen = name == "polyline"sv;
        if (!area.isOpen)
        {
            area.outline.Close();
        }
        return area;
    }
    if (name == "regular-polygon"sv)
    {
        const int corners = static_cast<int>(std::clamp(ToNumber(shape["corners"], 5), 3.0f, 100.0f));
        const float sharpness = ToShare(shape["sharpness"]).value_or(0.0f);
        const bool isStar = shape["concave"] == "true"sv;
        area.outline = {};
        for (int i = 0; i < corners * (isStar ? 2 : 1); ++i)
        {
            const float turn =
                2 * kPi * static_cast<float>(i) / static_cast<float>(corners * (isStar ? 2 : 1)) - kPi / 2;
            const float radius = isStar && i % 2 == 1 ? 1 - sharpness : 1;
            area.outline.LineTo(size.width / 2 * (1 + radius * std::cos(turn)),
                                size.height / 2 * (1 + radius * std::sin(turn)));
        }
        area.outline.Close();
        return area;
    }
    const Xml& geometry = shape.Find("enhanced-geometry");
    const std::string_view path = geometry["enhanced-path"];
    if (name != "custom-shape"sv || path.empty())
    {
        const std::string_view kind = geometry["type"];
        const std::string_view other = kind == "ellipse"sv           ? "ellipse"sv
                                       : kind == "round-rectangle"sv ? "roundRect"sv
                                                                     : "rect"sv;
        area.outline = MakeNamedOutline(other, whole, {}).outline;
        return area;
    }

    Formula formula(geometry, size);
    Words areas(geometry["text-areas"]);
    std::array<float, 4> text{};
    bool hasText = false;
    for (float& number : text)
    {
        const std::string_view word = areas.Next();
        hasText = !word.empty();
        number = formula.Evaluate(word);
    }
    if (hasText)
    {
        const Point first = formula.ToShape(text[0], text[1]);
        const Point last = formula.ToShape(text[2], text[3]);
        area.text = {first.x, first.y, std::max(last.x, first.x), std::max(last.y, first.y)};
    }

    constexpr size_t kMostSteps = 20'000;
    Outline outline;
    Words words(path);
    char command = 0;
    Point now{};
    bool isAcross = true;  // whether the next quarter of an ellipse begins beside its place, or below it
    bool isHollow = false; // This part is not filled, which is only said at its end.
    size_t part = 0;
    const auto finishPart = [&] {
        for (; part < outline.steps.size(); ++part)
        {
            const bool isBegin = outline.steps[part] == Outline::Step::Move;
            outline.steps[part] = isHollow && isBegin ? Outline::Step::Trace : outline.steps[part];
        }
        isHollow = false;
    };
    std::string_view word = words.Next();
    const auto take = [&] {
        const float number = formula.Evaluate(word);
        word = words.Next();
        return number;
    };
    const auto takePoint = [&] {
        const float x = take();
        const float y = take();
        return formula.ToShape(x, y);
    };
    while (!word.empty() && outline.steps.size() < kMostSteps)
    {
        const bool isCommand = isupper(static_cast<unsigned char>(word[0])) != 0; // Names have small letters.
        if (isCommand)
        {
            command = word[0];
            word = words.Next();
            isAcross = command == 'X' ? true : command == 'Y' ? false : isAcross;
        }
        else if (command == 0 || IsOneOf({&command, 1}, {"Z", "N", "F", "S"}))
        {
            break;
        }
        switch (command)
        {
        case 'M':
            now = takePoint();
            outline.MoveTo(now.x, now.y);
            command = 'L';
            break;
        case 'L':
            now = takePoint();
            outline.LineTo(now.x, now.y);
            break;
        case 'C':
        {
            const Point one = takePoint();
            const Point other = takePoint();
            now = takePoint();
            outline.CurveTo(one, other, now);
            break;
        }
        case 'Q':
        {
            const Point middle = takePoint();
            now = takePoint();
            outline.CurveTo(middle, now);
            break;
        }
        case 'T':
        case 'U':
        {
            const float x = take();
            const float y = take();
            const float width = take();
            const float height = take();
            const float begin = take() * kPi / 180;
            const float end = take() * kPi / 180;
            const Point middle = formula.ToShape(x, y);
            const Point edge = formula.ToShape(x + width, y + height);
            const float sweep = end - begin;
            AddArc(outline, middle, std::abs(edge.x - middle.x), std::abs(edge.y - middle.y), begin,
                   std::clamp(sweep, -2 * kPi, 2 * kPi), command == 'U');
            break;
        }
        case 'A':
        case 'B':
        case 'W':
        case 'V':
        {
            const Point first = takePoint();
            const Point last = takePoint();
            const Point from = takePoint();
            const Point to = takePoint();
            AddArcBetween(outline, {first.x, first.y, last.x, last.y}, from, to, command == 'W' || command == 'V',
                          command == 'B' || command == 'V');
            break;
        }
        case 'G':
        {
            const float width = take();
            const float height = take();
            const float from = take() * kPi / 180;
            const float turn = std::clamp(take() * kPi / 180, -2 * kPi, 2 * kPi);
            const Point zero = formula.ToShape(0, 0);
            const Point edge = formula.ToShape(width, height);
            const float across = std::abs(edge.x - zero.x);
            const float down = std::abs(edge.y - zero.y);
            const float begin = ToCircle(from, across, down);
            const float sweep = ToCircle(from + turn, across, down) - begin;
            AddArc(outline, {now.x - across * std::cos(begin), now.y - down * std::sin(begin)}, across, down, begin,
                   sweep, outline.steps.empty());
            break;
        }
        case 'X':
        case 'Y':
        {
            // A quarter of an ellipse, which begins in one direction and ends in the other one
            constexpr float kRound = 0.5523f;
            const Point end = takePoint();
            const Point corner = isAcross ? Point{end.x, now.y} : Point{now.x, end.y};
            const auto towards = [&](Point from) {
                return Point{from.x + (corner.x - from.x) * kRound, from.y + (corner.y - from.y) * kRound};
            };
            outline.CurveTo(towards(now), towards(end), end);
            now = end;
            isAcross = !isAcross;
            break;
        }
        case 'Z':
            outline.Close();
            break;
        case 'F':
            isHollow = true;
            break;
        case 'N':
            finishPart();
            break;
        case 'S':
            break;
        default:
            word = {};
            break;
        }
        now = outline.places.empty() ? now : outline.places.back();
    }
    finishPart();
    area.outline = std::move(outline);
    if (geometry["mirror-horizontal"] == "true"sv || geometry["mirror-vertical"] == "true"sv)
    {
        for (Point& place : area.outline.places)
        {
            place.x = geometry["mirror-horizontal"] == "true"sv ? size.width - place.x : place.x;
            place.y = geometry["mirror-vertical"] == "true"sv ? size.height - place.y : place.y;
        }
    }
    return area;
}

// --- Areas and lines ------------------------------------------------------------------------------------------------

std::optional<Paint> OdfPainter::ReadFill(const OdfStyle& style, std::string_view group, const OdfStyles& styles)
{
    const std::string_view kind = style.Get(group, "fill");
    const std::string_view color = style.Get(group, "fill-color");
    if (kind.empty() && color.empty())
    {
        return std::nullopt;
    }
    if (kind == "none"sv)
    {
        return Paint();
    }
    const float opacity = std::clamp(ToShare(style.Get(group, "opacity")).value_or(1.0f), 0.0f, 1.0f);
    const auto withOpacity = [&](uint32_t ink) {
        return ink == 0 ? 0 : (ink & 0xffffff) | static_cast<uint32_t>(std::lround(255 * opacity)) << 24;
    };
    const uint32_t ink = ToColor(color);
    const Paint solid{.color = withOpacity(ink != 0 ? ink : kUsualFill)};
    if (kind == "gradient"sv)
    {
        const Xml& gradient = styles.FindNamed("gradient", style.Get(group, "fill-gradient-name"));
        const uint32_t first = ToColor(gradient["start-color"]);
        const uint32_t last = ToColor(gradient["end-color"]);
        if (first == 0 || last == 0)
        {
            return solid;
        }
        const std::string_view way = gradient["style"];
        const std::string_view angle = gradient["angle"];
        // Older ones are in tenths of a degree. It goes down, and turns the other way round.
        const float turned = ToNumber(angle) / (angle.ends_with("deg"sv) || angle.ends_with("grad"sv) ? 1.0f : 10.0f);
        const float border = std::clamp(ToShare(gradient["border"]).value_or(0.0f), 0.0f, 0.99f);
        Paint paint{.angle = 90 - turned, .isRound = way != "linear"sv && way != "axial"sv && !way.empty()};
        if (way == "axial"sv)
        {
            paint.stops = {
                {border / 2, withOpacity(first)}, {0.5f, withOpacity(last)}, {1 - border / 2, withOpacity(first)}};
        }
        else if (paint.isRound)
        {
            paint.stops = {{0, withOpacity(last)}, {1 - border, withOpacity(first)}};
        }
        else
        {
            paint.stops = {{border, withOpacity(first)}, {1, withOpacity(last)}};
        }
        return paint;
    }
    if (kind == "bitmap"sv)
    {
        const Xml& image = styles.FindNamed("fill-image", style.Get(group, "fill-image-name"));
        constexpr D2D1_SIZE_F kLarge = {400, 400};
        const std::string_view repeat = style.Get(group, "repeat");
        const bool isTiled = repeat.empty() || repeat == "repeat"sv;
        return Paint{.picture = Load(image, kLarge), .tile = isTiled ? 0.75f : 0};
    }
    if (kind == "hatch"sv)
    {
        const uint32_t line = ToColor(styles.FindNamed("hatch", style.Get(group, "fill-hatch-name"))["color"]);
        const bool hasPaper = style.Get(group, "fill-hatch-solid") == "true"sv;
        return Paint{.color = MixInk(line != 0 ? line : 0xff000000, hasPaper ? solid.color : 0xffffffff, 0.15f)};
    }
    return solid;
}

Pen OdfPainter::ReadPen(const OdfStyle& style, const OdfStyles& styles, bool isFrame) const
{
    const std::string_view kind = style.Get(kGroup, "stroke");
    if (kind == "none"sv || (kind.empty() && isFrame))
    {
        return {};
    }
    const uint32_t color = ToColor(style.Get(kGroup, "stroke-color"));
    const float opacity = std::clamp(ToShare(style.Get(kGroup, "stroke-opacity")).value_or(1.0f), 0.0f, 1.0f);
    Pen pen{.color = ((color != 0 ? color : kUsualStroke) & 0xffffff) |
                     static_cast<uint32_t>(std::lround(255 * opacity)) << 24,
            .width = std::clamp(ToPoints(style.Get(kGroup, "stroke-width")), 0.4f, 200.0f),
            .hasFirstArrow = !style.Get(kGroup, "marker-start").empty(),
            .hasLastArrow = !style.Get(kGroup, "marker-end").empty()};
    if (kind == "dash"sv)
    {
        const Xml& dash = styles.FindNamed("stroke-dash", style.Get(kGroup, "stroke-dash"));
        const std::string_view length = dash["dots1-length"];
        const float dots = ToShare(length).value_or(ToPoints(length) / pen.width);
        pen.dashes = dots > 0 && dots < 2 ? Pen::Dashes::Dots : Pen::Dashes::Dashes;
    }
    return pen;
}

// The name of another file in the archive, which can be written in several ways
static std::string_view FileOf(const Xml& element) noexcept
{
    std::string_view name = element["href"];
    name.remove_prefix(name.starts_with('#') ? 1 : 0);
    name.remove_prefix(name.starts_with("./"sv) ? 2 : 0);
    return name;
}

std::shared_ptr<const Picture> OdfPainter::Load(const Xml& image, const D2D1_SIZE_F& size)
{
    const std::string_view letters = image.Find("binary-data").Text(); // if there is no archive
    const std::string_view name = letters.empty() ? FileOf(image) : letters;
    constexpr float kSharp = 4; // pixels for every point
    const int enough = static_cast<int>(std::clamp(kSharp * std::max(size.width, size.height), 64.0f, 1600.0f));
    const auto [loaded, isNew] = m_pictures.try_emplace({name, enough});
    if (isNew)
    {
        loaded->second = !letters.empty() ? LoadPicture(FromBase64(letters), enough)
                         : m_archive      ? LoadPicture(*m_archive, std::string(name), enough)
                                          : nullptr;
    }
    return loaded->second;
}

// --- All of them ----------------------------------------------------------------------------------------------------

OdfStyle OdfPainter::StyleOfShape(const Xml& shape, const OdfStyles& styles) const
{
    // Titles and other places of a presentation have styles of their own.
    const std::string_view name = shape["style-name"];
    const bool isPlace = !shape["class"].empty() || !shape["placeholder"].empty();
    OdfStyle style = styles.Find(isPlace ? "presentation" : "graphic", name);
    style = style.IsNothing() ? styles.Find(isPlace ? "graphic" : "presentation", name) : style;
    style.Add(styles.Usual("graphic"));
    return style;
}

// Where it is, and how large, as it says itself
Frame OdfPainter::MeasureShape(const Xml& shape, const OdfStyles& styles, float width)
{
    if (IsGroup(shape.Name()))
    {
        std::optional<Frame> all;
        for (const Xml& part : shape.Items())
        {
            if (part["width"].empty() && part["x1"].empty() && !IsGroup(part.Name()))
            {
                continue;
            }
            Frame one = MeasureShape(part, styles, width);
            if (!part["transform"].empty())
            {
                const Matrix matrix = ReadTransform(part["transform"]);
                const Frame old = one;
                bool isFirst = true;
                for (const Point corner :
                     {Point{0, 0}, Point{old.Width(), 0}, Point{old.Width(), old.Height()}, Point{0, old.Height()}})
                {
                    const Point place = matrix.TransformPoint(corner);
                    one = isFirst ? Frame{place.x, place.y, place.x, place.y}
                                  : Frame{std::min(one.left, place.x), std::min(one.top, place.y),
                                          std::max(one.right, place.x), std::max(one.bottom, place.y)};
                    isFirst = false;
                }
            }
            const Frame before = all.value_or(one);
            all = {std::min(before.left, one.left), std::min(before.top, one.top), std::max(before.right, one.right),
                   std::max(before.bottom, one.bottom)};
        }
        return all.value_or(Frame{});
    }
    const auto lengthOf = [&](std::string_view name) { return ToPoints(shape[name]); };
    if (!shape["x1"].empty() || !shape["x2"].empty())
    {
        return {std::min(lengthOf("x1"), lengthOf("x2")), std::min(lengthOf("y1"), lengthOf("y2")),
                std::max(lengthOf("x1"), lengthOf("x2")), std::max(lengthOf("y1"), lengthOf("y2"))};
    }
    const Xml& box = shape.Name() == "text-box"sv ? shape : shape.Find("text-box");
    const float share = ToShare(shape["rel-width"]).value_or(0.0f);
    const float radius = lengthOf("r");
    float wide = share > 0 ? width * share : lengthOf("width");
    float high = lengthOf("height");
    wide = wide > 0 ? wide : radius > 0 ? 2 * radius : ToPoints(box["min-width"], width);
    high = high > 0 ? high : radius > 0 ? 2 * radius : ToPoints(box["min-height"]);
    if (!box.IsNothing() && shape["height"].empty())
    {
        // It is as high as its letters are.
        const OdfStyle style = StyleOfShape(shape, styles);
        const float inside = MeasureText(box, shape, style, styles, wide);
        high = std::max(high, inside);
    }
    const float left = radius > 0 ? lengthOf("cx") - radius : lengthOf("x");
    const float top = radius > 0 ? lengthOf("cy") - radius : lengthOf("y");
    return {left, top, left + std::max(wide, 0.0f), top + std::max(high, 0.0f)};
}

void OdfPainter::DrawShape(PrintedPage& page, const Xml& shape, const OdfStyles& styles, int depth)
{
    if (depth > kDeepest || shape["display"] == "none"sv)
    {
        return;
    }
    constexpr float kUsualWidth = 400;
    const Frame frame = MeasureShape(shape, styles, kUsualWidth);
    const std::string_view transform = shape["transform"];
    const auto outside = page.Turned();
    const Matrix place = transform.empty() ? Matrix::Translation(frame.left, frame.top) : ReadTransform(transform);
    page.Turn(place * *Matrix::ReinterpretBaseType(&outside));
    DrawInside(page, shape, styles, {frame.Width(), frame.Height()}, depth);
    page.Turn(outside);
}

void OdfPainter::DrawShapeAt(PrintedPage& page, const Xml& shape, const OdfStyles& styles, D2D1_POINT_2F corner)
{
    constexpr float kUsualWidth = 400;
    const Frame frame = MeasureShape(shape, styles, kUsualWidth);
    const auto outside = page.Turned();
    page.Turn(Matrix::Translation(corner.x, corner.y) * *Matrix::ReinterpretBaseType(&outside));
    DrawInside(page, shape, styles, {frame.Width(), frame.Height()}, 0);
    page.Turn(outside);
}

// From its corner on
void OdfPainter::DrawInside(PrintedPage& page, const Xml& shape, const OdfStyles& styles, const D2D1_SIZE_F& size,
                            int depth)
{
    const std::string_view name = shape.Name();
    if (depth > kDeepest)
    {
        return;
    }
    if (IsGroup(name))
    {
        const Frame all = MeasureShape(shape, styles, size.width);
        const auto outside = page.Turned();
        page.Turn(Matrix::Translation(-all.left, -all.top) * *Matrix::ReinterpretBaseType(&outside));
        for (const Xml& part : shape.Items())
        {
            if (IsShape(part.Name()))
            {
                DrawShape(page, part, styles, depth + 1);
            }
        }
        page.Turn(outside);
        return;
    }
    const OdfStyle style = StyleOfShape(shape, styles);
    const Frame whole = {0, 0, size.width, size.height};
    if (name == "line"sv || name == "connector"sv || name == "measure"sv)
    {
        const Frame all = MeasureShape(shape, styles, size.width);
        const Point first = {ToPoints(shape["x1"]) - all.left, ToPoints(shape["y1"]) - all.top};
        const Point last = {ToPoints(shape["x2"]) - all.left, ToPoints(shape["y2"]) - all.top};
        Outline outline;
        if (name == "connector"sv && !shape["d"].empty())
        {
            // In hundredths of a millimetre, from where it begins
            constexpr float kUnit = 72.0f / 2540;
            std::optional<Point> begin;
            outline = ReadPath(shape["d"], [&](Point place) {
                begin = begin.value_or(place);
                return Point{first.x + (place.x - begin->x) * kUnit, first.y + (place.y - begin->y) * kUnit};
            });
        }
        else
        {
            outline.MoveTo(first.x, first.y);
            const std::string_view kind = shape["type"];
            if (name == "connector"sv && (kind.empty() || kind == "standard"sv))
            {
                // With two corners in the middle
                const bool isWide = std::abs(last.x - first.x) > std::abs(last.y - first.y);
                const Point middle = {(first.x + last.x) / 2, (first.y + last.y) / 2};
                outline.LineTo(isWide ? middle.x : first.x, isWide ? first.y : middle.y);
                outline.LineTo(isWide ? middle.x : last.x, isWide ? last.y : middle.y);
            }
            outline.LineTo(last.x, last.y);
        }
        page.Draw(std::move(outline), ReadPen(style, styles, false));
        DrawText(page, shape, shape, style, styles, whole, depth);
        return;
    }

    const bool isFrame = IsFrame(name);
    const Area area = ReadArea(shape, size);
    std::optional<Paint> paint = ReadFill(style, kGroup, styles);
    const uint32_t paper = ToColor(style.Get(kGroup, "background-color"));
    const bool isObject = name == "object"sv || !shape.Find("object").IsNothing();
    if (isFrame && (style.Get(kGroup, "fill").empty() || isObject))
    {
        paint = Paint{.color = paper};
    }
    if (!area.isOpen)
    {
        page.Fill(area.outline, paint.value_or(Paint{.color = isFrame ? 0 : kUsualFill}), whole);
    }
    if (isFrame)
    {
        DrawContent(page, shape, style, styles, whole, depth);
    }
    page.Draw(area.outline, ReadPen(style, styles, isFrame));
    constexpr std::array kSides = {"border-left"sv, "border-top"sv, "border-right"sv, "border-bottom"sv};
    const std::array corners = {Point{0, 0}, Point{size.width, 0}, Point{size.width, size.height},
                                Point{0, size.height}};
    for (size_t side = 0; side < 4 && isFrame; ++side)
    {
        const std::string_view own = style.Get(kGroup, kSides[side]);
        const std::string_view edge = own.empty() ? style.Get(kGroup, "border") : own;
        if (!edge.empty())
        {
            // The one at the left goes up, and so on.
            page.DrawLine(corners[(side + 3) % 4], corners[side], ToPen(edge));
        }
    }
    if (!isFrame)
    {
        DrawText(page, shape, shape, style, styles, area.text, depth);
    }
}

// Of a frame, the first of several versions that can be shown. In the first version, it is the only one itself.
void OdfPainter::DrawContent(PrintedPage& page, const Xml& frame, const OdfStyle& style, const OdfStyles& styles,
                             const Frame& whole, int depth)
{
    const std::span<const Xml> versions =
        frame.Name() == "frame"sv ? std::span<const Xml>(frame.Items()) : std::span<const Xml>(&frame, 1);
    for (const Xml& item : versions)
    {
        const std::string_view name = item.Name();
        if (name == "text-box"sv)
        {
            DrawText(page, item, frame, style, styles, whole, depth);
            return;
        }
        if (name == "table"sv)
        {
            Around around{.styles = &styles, .usual = Beginning(), .width = whole.Width(), .depth = depth + 1};
            styles.Apply(styles.Usual("paragraph"), around.usual);
            styles.Apply(style, around.usual);
            std::vector<Block> blocks;
            const bool wasFull = SetFull(false);
            ReadTable(item, around, blocks);
            SetFull(wasFull);
            LaidText(m_typesetter, std::move(blocks), whole.Width()).Draw(page, whole.left, whole.top);
            return;
        }
        if (name == "object"sv && DrawObject(page, item, whole))
        {
            return;
        }
        if (name == "image"sv)
        {
            const std::shared_ptr<const Picture> picture = Load(item, {whole.Width(), whole.Height()});
            if (picture)
            {
                const float opacity = ToShare(style.Get(kGroup, "image-opacity")).value_or(1.0f);
                page.DrawPicture(picture, whole, ReadClip(style.Get(kGroup, "clip"), *picture),
                                 std::clamp(opacity, 0.0f, 1.0f));
                return;
            }
        }
    }
}

// Something that is a document of its own. Of these, only charts are drawn. False if it is something else.
bool OdfPainter::DrawObject(PrintedPage& page, const Xml& object, const Frame& frame)
{
    const std::string_view name = FileOf(object);
    const Xml& inside = object.Find("document"); // if there is no archive
    if ((inside.IsNothing() && (name.empty() || !m_archive)) || !(frame.Width() > 1 && frame.Height() > 1))
    {
        return false;
    }
    try
    {
        std::optional<Part> content;
        if (inside.IsNothing())
        {
            content.emplace(*m_archive, std::string(name) + "/content.xml", 100'000);
        }
        if (const std::optional<Chart> chart = ReadOdfChart(content ? content->Root() : inside))
        {
            DrawChart(page, *chart, m_typesetter, frame);
            return true;
        }
    }
    CATCH_LOG(); // There can be a picture of it.
    return false;
}

// "rect(1cm, 0cm, 0cm, 2cm)" says how much is cut off from the top, the right, the bottom and the left. How large the
// whole picture is has to be guessed from its pixels.
Frame OdfPainter::ReadClip(std::string_view text, const Picture& picture)
{
    const size_t begin = text.find('(');
    if (begin == text.npos)
    {
        return {0, 0, 1, 1};
    }
    text = text.substr(begin + 1, text.find(')') - begin - 1);
    std::array<float, 4> cut{};
    for (float& length : cut)
    {
        text.remove_prefix(std::min(text.find_first_not_of(" ,"), text.size()));
        const std::string_view word = text.substr(0, text.find_first_of(" ,"));
        length = std::max(ToPoints(word), 0.0f);
        text.remove_prefix(word.size());
    }
    constexpr float kPixel = 0.75f;
    const float width = std::max(static_cast<float>(picture.width) * kPixel, 1.0f);
    const float height = std::max(static_cast<float>(picture.height) * kPixel, 1.0f);
    const Frame part = {cut[3] / width, cut[0] / height, 1 - cut[1] / width, 1 - cut[2] / height};
    const bool isPossible = part.right > part.left && part.bottom > part.top;
    return isPossible ? part : Frame{0, 0, 1, 1};
}

// --- Texts in shapes ------------------------------------------------------------------------------------------------

std::vector<Block> OdfPainter::ReadTextOf(const Xml& text, const Xml& shape, const OdfStyle& style,
                                          const OdfStyles& styles, float width, int depth)
{
    Around around{.styles = &styles, .usual = Beginning(), .width = width, .depth = depth + 1};
    styles.Apply(styles.Usual("paragraph"), around.usual);
    styles.Apply(style, around.usual);
    styles.Apply(styles.Find("paragraph", shape["text-style-name"]), around.usual);
    around.usual.beginsPage = false;
    around.usual.paper = 0;
    const std::optional<Paint> paint = ReadFill(style, kGroup, styles);
    around.paper = paint ? (paint->stops.empty() ? paint->color : paint->stops[0].color) : 0;
    if (shape["class"] == "outline"sv)
    {
        // The style of the first level is called like "Default-outline1", and the others have other numbers.
        constexpr std::string_view kOutline = "outline";
        for (const Xml* const each : style.All())
        {
            const std::string_view name = (*each)["name"];
            const size_t place = name.rfind(kOutline);
            around.outline =
                around.outline.empty() && place != name.npos ? name.substr(0, place + kOutline.size()) : around.outline;
        }
    }
    // What is in a shape says nothing about the page around it.
    const bool wasFull = SetFull(false);
    const bool hadLetters = std::exchange(m_hasLetters, false);
    const Numbers numbers = m_numbers;
    std::vector<Block> blocks;
    ReadBlocks(text, around, blocks);
    m_numbers = numbers;
    m_hasLetters = hadLetters;
    SetFull(wasFull);
    if (style.Get(kGroup, "wrap-option") == "no-wrap"sv)
    {
        for (Block& block : blocks)
        {
            if (block.paragraph)
            {
                block.paragraph->isWrapped = false;
            }
        }
    }
    return blocks;
}

static Sides<float> ReadPadding(const OdfStyle& style)
{
    Sides<float> padding{};
    constexpr std::array kNames = {"padding-left"sv, "padding-top"sv, "padding-right"sv, "padding-bottom"sv};
    for (size_t side = 0; side < 4; ++side)
    {
        const std::string_view own = style.Get(kGroup, kNames[side]);
        padding[side] = ToPoints(own.empty() ? style.Get(kGroup, "padding") : own);
    }
    return padding;
}

float OdfPainter::MeasureText(const Xml& text, const Xml& shape, const OdfStyle& style, const OdfStyles& styles,
                              float width)
{
    const Sides<float> padding = ReadPadding(style);
    const float inside = std::max(width - padding[0] - padding[2], 1.0f);
    const LaidText laid(m_typesetter, ReadTextOf(text, shape, style, styles, inside, 1), inside);
    return laid.Height() + padding[1] + padding[3];
}

void OdfPainter::DrawText(PrintedPage& page, const Xml& text, const Xml& shape, const OdfStyle& style,
                          const OdfStyles& styles, const Frame& frame, int depth)
{
    const auto isLetters = [](const Xml& item) { return IsOneOf(item.Name(), {"p", "h", "list", "table"}); };
    if (std::ranges::none_of(text.Items(), isLetters))
    {
        return;
    }
    const Sides<float> padding = ReadPadding(style);
    Frame inside = {frame.left + padding[0], frame.top + padding[1], frame.right - padding[2],
                    frame.bottom - padding[3]};
    inside.right = std::max(inside.right, inside.left + 1);
    std::vector<Block> blocks = ReadTextOf(text, shape, style, styles, inside.Width(), depth);
    const std::string_view fit = style.Get(kGroup, "fit-to-size");
    auto laid = std::make_unique<LaidText>(m_typesetter, std::move(blocks), inside.Width());
    if (fit == "shrink-to-fit"sv && inside.Height() > 1)
    {
        // The letters become smaller until there is space for all of them.
        constexpr float kStep = 0.9f;
        for (float share = kStep; laid->Height() > inside.Height() && share > 0.2f; share *= kStep)
        {
            blocks = ReadTextOf(text, shape, style, styles, inside.Width(), depth);
            for (Block& block : blocks)
            {
                if (!block.paragraph)
                {
                    continue;
                }
                block.paragraph->end.size *= share;
                block.paragraph->before *= share;
                block.paragraph->after *= share;
                for (Piece& piece : block.paragraph->pieces)
                {
                    piece.letters.size *= share;
                }
            }
            laid = std::make_unique<LaidText>(m_typesetter, std::move(blocks), inside.Width());
        }
    }
    const std::string_view align = style.Get(kGroup, "textarea-vertical-align");
    laid->Draw(page, inside, align == "middle"sv ? Side::Middle : align == "bottom"sv ? Side::Right : Side::Left);
}

} // namespace lc
