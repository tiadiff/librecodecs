#include "pch.h"

#include "image/step_text.h"

#include <algorithm>
#include <charconv>
#include <cmath>

#include <wincodec.h>

namespace lc::step
{

using namespace std::string_view_literals;

namespace
{

// Where the text ends that begins with a quote or a bracket at this place, or the text itself.
size_t EndOf(std::string_view text, size_t place) noexcept
{
    int depth = 0;
    for (; place < text.size(); ++place)
    {
        const char character = text[place];
        if (character == '\'')
        {
            place = std::min(text.find('\'', place + 1), text.size());
        }
        depth += character == '(' ? 1 : character == ')' ? -1 : 0;
        if (depth <= 0)
        {
            return std::min(place + 1, text.size());
        }
    }
    return text.size();
}

} // namespace

std::vector<Thing> ReadThings(std::string_view text)
{
    // Every statement ends with a semicolon, unless that is in a text.
    std::vector<Thing> things;
    for (size_t begin = 0; begin < text.size();)
    {
        size_t end = begin;
        while (end < text.size() && text[end] != ';')
        {
            if (text[end] == '\'')
            {
                end = std::min(text.find('\'', end + 1), text.size() - 1);
            }
            else if (text[end] == '/' && end + 1 < text.size() && text[end + 1] == '*')
            {
                end = std::min(text.find("*/", end + 2), text.size() - 1);
            }
            ++end;
        }
        std::string_view statement = Trim(text.substr(begin, end - begin));
        while (statement.starts_with("/*"sv))
        {
            statement.remove_prefix(std::min(statement.find("*/", 2), statement.size() - 2) + 2);
            statement = Trim(statement);
        }
        const size_t sign = statement.find('=');
        if (statement.starts_with('#') && sign != statement.npos)
        {
            things.push_back({ToId(statement), Trim(statement.substr(sign + 1))});
        }
        begin = end + 1;
    }
    std::ranges::stable_sort(things, {}, &Thing::id);
    return things;
}

std::string_view FindThing(std::span<const Thing> things, uint32_t id) noexcept
{
    const auto found = std::ranges::lower_bound(things, id, {}, &Thing::id);
    return found != things.end() && found->id == id ? found->text : std::string_view();
}

std::string_view Trim(std::string_view text) noexcept
{
    constexpr std::string_view kSpace = " \t\r\n";
    const size_t begin = std::min(text.find_first_not_of(kSpace), text.size());
    text.remove_prefix(begin);
    return text.substr(0, text.find_last_not_of(kSpace) + 1);
}

std::vector<std::string_view> Split(std::string_view text)
{
    std::vector<std::string_view> values;
    constexpr size_t kUsual = 8; // Hardly any has more.
    values.reserve(std::min(text.size() / 2 + 1, kUsual));
    size_t begin = 0;
    for (size_t place = 0; place <= text.size();)
    {
        if (place == text.size() || text[place] == ',')
        {
            constexpr size_t kMostValues = 5'000'000;
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, values.size() >= kMostValues);
            values.push_back(Trim(text.substr(begin, place - begin)));
            begin = ++place;
            continue;
        }
        place = text[place] == '(' || text[place] == '\'' ? EndOf(text, place) : place + 1;
    }
    return values;
}

std::string_view Inside(std::string_view text) noexcept
{
    const size_t begin = text.find('(');
    return begin == text.npos ? std::string_view() : text.substr(begin + 1, EndOf(text, begin) - begin - 2);
}

std::string_view NameOf(std::string_view text) noexcept
{
    return Trim(text.substr(0, text.find('(')));
}

double ToNumber(std::string_view text) noexcept
{
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    // Most numbers have so few digits that a single division is exact, which is several times faster.
    static constexpr double kPowers[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,
                                         1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19};
    constexpr uint64_t kMostDigits = uint64_t{1} << 53;
    const bool isBelow = text.starts_with('-');
    uint64_t digits = 0;
    size_t behind = 0; // the point
    bool hasPoint = false;
    size_t place = isBelow ? 1 : 0;
    for (; place < text.size() && digits < kMostDigits && behind < std::size(kPowers); ++place)
    {
        const char character = text[place];
        if (character >= '0' && character <= '9')
        {
            digits = 10 * digits + static_cast<uint64_t>(character - '0');
            behind += hasPoint ? 1 : 0;
        }
        else if (character == '.' && !hasPoint)
        {
            hasPoint = true;
        }
        else
        {
            break;
        }
    }
    if (place == text.size() && digits < kMostDigits && behind < std::size(kPowers))
    {
        const double number = static_cast<double>(digits) / kPowers[behind];
        return isBelow ? -number : number;
    }
    double number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return std::isfinite(number) ? number : 0;
}

uint32_t ToId(std::string_view text) noexcept
{
    uint32_t id = 0;
    if (text.starts_with('#'))
    {
        std::from_chars(text.data() + 1, text.data() + text.size(), id);
    }
    return id;
}

bool IsTrue(std::string_view text) noexcept
{
    return text == ".T."sv || text == ".TRUE."sv;
}

std::vector<std::string_view> ValuesOf(std::string_view text, std::string_view name)
{
    if (!text.starts_with('('))
    {
        return NameOf(text) == name ? Split(Inside(text)) : std::vector<std::string_view>();
    }
    std::string_view rest = Inside(text);
    while (!rest.empty())
    {
        const size_t bracket = rest.find('(');
        if (bracket == rest.npos)
        {
            break;
        }
        const size_t end = EndOf(rest, bracket);
        if (NameOf(rest) == name)
        {
            return Split(Inside(rest));
        }
        rest.remove_prefix(end);
    }
    return {};
}

} // namespace lc::step
