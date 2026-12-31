#include "pch.h"

#include "office/number_format.h"
#include "common/text.h"

#include <cmath>
#include <format>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr std::pair<int, std::string_view> kUsual[] = {
    {0, "General"},
    {1, "0"},
    {2, "0.00"},
    {3, "#,##0"},
    {4, "#,##0.00"},
    {5, "$#,##0;-$#,##0"},
    {6, "$#,##0;[Red]-$#,##0"},
    {7, "$#,##0.00;-$#,##0.00"},
    {8, "$#,##0.00;[Red]-$#,##0.00"},
    {9, "0%"},
    {10, "0.00%"},
    {11, "0.00E+00"},
    {12, "# ?/?"},
    {13, "# ?\?/??"},
    {14, "date"},
    {15, "d-mmm-yy"},
    {16, "d-mmm"},
    {17, "mmm-yy"},
    {18, "h:mm AM/PM"},
    {19, "h:mm:ss AM/PM"},
    {20, "h:mm"},
    {21, "h:mm:ss"},
    {22, "date h:mm"},
    {37, "#,##0;-#,##0"},
    {38, "#,##0;[Red]-#,##0"},
    {39, "#,##0.00;-#,##0.00"},
    {40, "#,##0.00;[Red]-#,##0.00"},
    {41, "#,##0;-#,##0;\"-\""},
    {42, "$#,##0;-$#,##0;\"$ -\""},
    {43, "#,##0.00;-#,##0.00;\"-\""},
    {44, "$#,##0.00;-$#,##0.00;\"$ -\""},
    {45, "mm:ss"},
    {46, "[h]:mm:ss"},
    {47, "mm:ss.0"},
    {48, "##0.0E+0"},
    {49, "@"},
};

std::wstring AskWindows(LCTYPE what)
{
    std::array<wchar_t, 100> text{};
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, what, text.data(), static_cast<int>(text.size()));
    return text.data();
}

// One of the parts between semicolons, as a list of what has to be written
struct Token
{
    enum class Kind : uint8_t
    {
        Text,
        Digit, // 0, # or ?
        Point,
        Thousands, // or a thousandth, at the end
        Percent,
        Exponent,
        Slash,
        General,
        Letters, // of a date: how many of them
        AmPm,
        Elapsed, // hours, minutes or seconds that can be more than there are in a day
        Usual,   // the date as it is written in this country
    };
    Kind kind = Kind::Text;
    std::string text;
};

struct Section
{
    std::vector<Token> tokens;
    uint32_t color = 0;
    std::string condition; // like ">=100"
    bool isDate = false;

    bool Has(Token::Kind kind) const noexcept
    {
        return std::ranges::any_of(tokens, [&](const Token& token) { return token.kind == kind; });
    }
};

uint32_t ColorOf(std::string_view name) noexcept
{
    constexpr std::pair<std::string_view, uint32_t> kColors[] = {
        {"red", 0xffff0000},     {"blue", 0xff0000ff},   {"green", 0xff00b050},  {"black", 0xff000000},
        {"magenta", 0xffff00ff}, {"cyan", 0xff00ffff},   {"white", 0xffffffff},  {"yellow", 0xffffff00},
        {"color10", 0xff00b050}, {"color3", 0xffff0000}, {"color5", 0xff0000ff},
    };
    std::string lower(name);
    std::ranges::transform(lower, lower.begin(),
                           [](char letter) { return static_cast<char>(tolower(static_cast<uint8_t>(letter))); });
    const auto found = std::ranges::find(kColors, lower, &std::pair<std::string_view, uint32_t>::first);
    return found != std::end(kColors) ? found->second : 0;
}

void ReadBrackets(std::string_view inside, Section& section)
{
    if (inside.empty())
    {
        return;
    }
    if (inside[0] == '$')
    {
        // The sign of a currency, and the number of a language
        section.tokens.push_back({Token::Kind::Text, std::string(inside.substr(1, inside.find('-') - 1))});
    }
    else if (inside[0] == '<' || inside[0] == '>' || inside[0] == '=')
    {
        section.condition = inside;
    }
    else if (inside.find_first_not_of("hH") == inside.npos || inside.find_first_not_of("mM") == inside.npos ||
             inside.find_first_not_of("sS") == inside.npos)
    {
        section.tokens.push_back({Token::Kind::Elapsed, std::string(1, static_cast<char>(tolower(inside[0])))});
        section.isDate = true;
    }
    else if (const uint32_t color = ColorOf(inside))
    {
        section.color = color;
    }
}

std::vector<Section> ReadFormat(std::string_view format)
{
    std::vector<Section> sections(1);
    const auto add = [&](Token::Kind kind, std::string text = {}) {
        sections.back().tokens.push_back({kind, std::move(text)});
    };
    const auto startsWith = [&](size_t place, std::string_view word) {
        return format.size() - place >= word.size() && _strnicmp(format.data() + place, word.data(), word.size()) == 0;
    };
    for (size_t i = 0; i < format.size(); ++i)
    {
        const char letter = format[i];
        const size_t closing = letter == '"'   ? format.find('"', i + 1)
                               : letter == '[' ? format.find(']', i + 1)
                                               : format.npos;
        if (letter == ';')
        {
            sections.emplace_back();
        }
        else if (closing != format.npos)
        {
            const std::string_view inside = format.substr(i + 1, closing - i - 1);
            i = closing;
            if (letter == '"')
            {
                add(Token::Kind::Text, std::string(inside));
            }
            else
            {
                ReadBrackets(inside, sections.back());
            }
        }
        else if (letter == '\\' || letter == '_' || letter == '*')
        {
            // The next letter as it is, or as much space as it takes. What repeats it until a cell is full is left out.
            ++i;
            add(Token::Kind::Text, letter == '\\' && i < format.size() ? std::string(1, format[i])
                                   : letter == '_'                     ? " "
                                                                       : "");
        }
        else if (startsWith(i, "general"sv))
        {
            add(Token::Kind::General);
            i += 6;
        }
        else if (startsWith(i, "date"sv))
        {
            add(Token::Kind::Usual);
            sections.back().isDate = true;
            i += 3;
        }
        else if (startsWith(i, "am/pm"sv) || startsWith(i, "a/p"sv))
        {
            add(Token::Kind::AmPm);
            sections.back().isDate = true;
            i += startsWith(i, "am/pm"sv) ? 4 : 2;
        }
        else if (letter == '0' || letter == '#' || letter == '?')
        {
            add(Token::Kind::Digit, std::string(1, letter));
        }
        else if (letter == '.')
        {
            add(Token::Kind::Point);
        }
        else if (letter == ',')
        {
            add(Token::Kind::Thousands);
        }
        else if (letter == '%')
        {
            add(Token::Kind::Percent);
        }
        else if ((letter == 'E' || letter == 'e') && i + 1 < format.size() &&
                 (format[i + 1] == '+' || format[i + 1] == '-'))
        {
            add(Token::Kind::Exponent, std::string(1, format[++i]));
        }
        else if (letter == '/' && sections.back().Has(Token::Kind::Digit))
        {
            add(Token::Kind::Slash);
        }
        else if ("yYmMdDhHsSeEbBgG"sv.find(letter) != std::string_view::npos)
        {
            size_t end = i;
            while (end < format.size() && tolower(format[end]) == tolower(letter))
            {
                ++end;
            }
            add(Token::Kind::Letters, std::string(end - i, static_cast<char>(tolower(letter))));
            sections.back().isDate = true;
            i = end - 1;
        }
        else
        {
            add(Token::Kind::Text, std::string(1, letter));
        }
    }
    return sections;
}

bool Fits(const Section& section, double number)
{
    const std::string& condition = section.condition;
    const size_t digits = condition.find_first_of("0123456789.-");
    const double value = digits != condition.npos ? strtod(condition.c_str() + digits, nullptr) : 0;
    const std::string_view sign = std::string_view(condition).substr(0, digits);
    return sign == "<"sv    ? number < value
           : sign == "<="sv ? number <= value
           : sign == ">"sv  ? number > value
           : sign == ">="sv ? number >= value
           : sign == "<>"sv ? number != value
                            : number == value;
}

// --- Dates
// ---------------------------------------------------------------------------------------------------------------

struct Moment
{
    SYSTEMTIME date{};
    double days = 0;
};

Moment ToMoment(double days, bool isFrom1904) noexcept
{
    // Excel believes that there was a 29 February in 1900.
    const double corrected = isFrom1904 ? days + 1462 : days < 60 ? days + 1 : days;
    constexpr double kTicksPerDay = 864'000'000'000.0;
    constexpr double kFirstDay = 109'205; // from 1601 to the end of 1899, minus one
    const auto ticks = static_cast<uint64_t>(std::max((corrected + kFirstDay) * kTicksPerDay + 5'000'000, 0.0));
    const FILETIME time = {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    Moment moment{.days = days};
    FileTimeToSystemTime(&time, &moment.date);
    return moment;
}

std::wstring Digits(int number, size_t least)
{
    return std::format(L"{:0{}}", number, least);
}

std::wstring WriteLetters(const std::string& letters, bool isMinute, bool hasHalves, const SYSTEMTIME& date)
{
    const size_t count = letters.size();
    switch (letters[0])
    {
    case 'y':
    case 'e':
        return count <= 2 && letters[0] == 'y' ? Digits(date.wYear % 100, 2) : Digits(date.wYear, 4);
    case 'm':
        if (isMinute)
        {
            return Digits(date.wMinute, std::min<size_t>(count, 2));
        }
        return count <= 2   ? Digits(date.wMonth, count)
               : count == 3 ? AskWindows(LOCALE_SABBREVMONTHNAME1 + date.wMonth - 1u)
               : count == 5 ? AskWindows(LOCALE_SMONTHNAME1 + date.wMonth - 1u).substr(0, 1)
                            : AskWindows(LOCALE_SMONTHNAME1 + date.wMonth - 1u);
    case 'd':
        // The first name is that of Monday.
        return count <= 2   ? Digits(date.wDay, count)
               : count == 3 ? AskWindows(LOCALE_SABBREVDAYNAME1 + (date.wDayOfWeek + 6u) % 7)
                            : AskWindows(LOCALE_SDAYNAME1 + (date.wDayOfWeek + 6u) % 7);
    case 'h':
        return Digits(hasHalves ? (date.wHour + 11) % 12 + 1 : date.wHour, std::min<size_t>(count, 2));
    case 's':
        return Digits(date.wSecond, std::min<size_t>(count, 2));
    default:
        return {};
    }
}

std::wstring WriteDate(double number, const Section& section, const NumberSigns& signs, bool isFrom1904)
{
    const Moment moment = ToMoment(number, isFrom1904);
    const bool hasHalves = section.Has(Token::Kind::AmPm);
    std::wstring text;
    char last = 0; // the letter before, because an m behind an hour is a minute
    for (size_t i = 0; i < section.tokens.size(); ++i)
    {
        const auto& [kind, content] = section.tokens[i];
        switch (kind)
        {
        case Token::Kind::Letters:
        {
            const auto next =
                std::ranges::find_if(section.tokens.begin() + static_cast<ptrdiff_t>(i) + 1, section.tokens.end(),
                                     [](const Token& token) { return token.kind == Token::Kind::Letters; });
            const bool isBeforeSecond = next != section.tokens.end() && next->text[0] == 's';
            const bool isMinute = content[0] == 'm' && content.size() <= 2 && (last == 'h' || isBeforeSecond);
            text += WriteLetters(content, isMinute, hasHalves, moment.date);
            last = content[0];
            break;
        }
        case Token::Kind::Elapsed:
            text += std::to_wstring(static_cast<int64_t>(std::floor(number * (content == "h"   ? 24
                                                                              : content == "m" ? 1440
                                                                                               : 86'400) +
                                                                    1e-6)));
            last = content[0];
            break;
        case Token::Kind::AmPm:
            text += moment.date.wHour < 12 ? L"AM" : L"PM";
            break;
        case Token::Kind::Usual:
        {
            std::array<wchar_t, 100> date{};
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &moment.date, signs.date.c_str(), date.data(),
                            static_cast<int>(date.size()), nullptr);
            text += date.data();
            break;
        }
        case Token::Kind::Text:
            text += ToWide(content.c_str());
            break;
        case Token::Kind::Slash:
            text += L'/';
            break;
        case Token::Kind::Point:
            text += signs.point;
            break;
        case Token::Kind::Digit:
            text += L'0'; // parts of a second
            break;
        case Token::Kind::Thousands:
            text += L',';
            break;
        default:
            break;
        }
    }
    return text;
}

// --- Numbers
// -------------------------------------------------------------------------------------------------------------

std::wstring WriteFraction(double number, const Section& section)
{
    const auto slash = std::ranges::find(section.tokens, Token::Kind::Slash, &Token::kind);
    const auto places =
        std::count_if(slash, section.tokens.end(), [](const Token& token) { return token.kind == Token::Kind::Digit; });
    const double whole = std::floor(number);
    const double rest = number - whole;
    const int most = static_cast<int>(std::pow(10, std::clamp<int>(static_cast<int>(places), 1, 3)));
    int above = 0;
    int below = 1;
    double best = rest;
    for (int each = 1; each < most; ++each)
    {
        const double nearest = std::round(rest * each);
        const double error = std::abs(rest - nearest / each);
        if (error < best - 1e-9)
        {
            best = error;
            above = static_cast<int>(nearest);
            below = each;
        }
    }
    const std::wstring first = whole > 0 || above == 0 ? std::format(L"{:.0f}", whole) : L"";
    return above == 0 ? first : std::format(L"{}{}{}/{}", first, first.empty() ? L"" : L" ", above, below);
}

std::wstring WriteDigits(double number, const Section& section, const NumberSigns& signs)
{
    if (section.Has(Token::Kind::Slash))
    {
        return WriteFraction(number, section);
    }
    // How many digits there have to be, and how many there can be
    size_t before = 0;
    size_t needed = 0;
    size_t behind = 0;
    size_t neededBehind = 0;
    size_t exponent = 0;
    bool isBehind = false;
    bool isInExponent = false;
    bool hasThousands = false;
    size_t thousandths = 0;
    size_t lastDigit = 0;
    for (size_t i = 0; i < section.tokens.size(); ++i)
    {
        lastDigit = section.tokens[i].kind == Token::Kind::Digit ? i : lastDigit;
    }
    for (size_t i = 0; i < section.tokens.size(); ++i)
    {
        const auto& [kind, text] = section.tokens[i];
        if (kind == Token::Kind::Digit)
        {
            (isInExponent ? exponent : isBehind ? behind : before) += 1;
            needed += text == "0" && !isBehind && !isInExponent ? 1 : 0;
            neededBehind = text != "#" && isBehind && !isInExponent ? behind : neededBehind;
        }
        isBehind = isBehind || kind == Token::Kind::Point;
        isInExponent = isInExponent || kind == Token::Kind::Exponent;
        number *= kind == Token::Kind::Percent ? 100 : 1;
        if (kind == Token::Kind::Thousands)
        {
            thousandths += i > lastDigit ? 1 : 0;
            hasThousands = hasThousands || i < lastDigit;
        }
    }
    number /= std::pow(1000, static_cast<double>(thousandths));
    int power = 0;
    if (exponent > 0 && number != 0)
    {
        power = static_cast<int>(std::floor(std::log10(number)));
        const int step = std::max(static_cast<int>(before), 1);
        power = step > 1 ? static_cast<int>(std::floor(static_cast<double>(power) / step)) * step : power;
        number /= std::pow(10, power);
    }

    // A half goes up, also if the number cannot be written exactly with bits, like 1.005.
    constexpr size_t kMostBehind = 30;
    constexpr double kExact = 1e15;
    behind = std::min(behind, kMostBehind);
    const double unit = std::pow(10, static_cast<double>(behind));
    const double scaled = number * unit;
    const double rounded = scaled < kExact ? std::floor(scaled * (1 + 4e-16) + 0.5) / unit : number;
    std::wstring digits = std::format(L"{:.{}f}", rounded, behind);
    std::wstring rest;
    if (const size_t point = digits.find(L'.'); point != digits.npos)
    {
        rest = digits.substr(point + 1);
        digits.resize(point);
        while (rest.size() > neededBehind && rest.ends_with(L'0'))
        {
            rest.pop_back();
        }
    }
    digits = digits == L"0" && needed == 0 ? L"" : digits;
    digits.insert(0, needed > digits.size() ? needed - digits.size() : 0, L'0');
    for (size_t i = digits.size(); hasThousands && i > 3; i -= 3)
    {
        digits.insert(i - 3, signs.thousands);
    }

    // The digits stand where the first one is described, and everything else keeps its place.
    std::wstring text;
    bool isWritten = false;
    for (const auto& [kind, content] : section.tokens)
    {
        switch (kind)
        {
        case Token::Kind::Digit:
            text += std::exchange(isWritten, true) ? L"" : digits;
            break;
        case Token::Kind::Point:
            text += std::exchange(isWritten, true) ? L"" : digits;
            text += signs.point + rest;
            break;
        case Token::Kind::Percent:
            text += L'%';
            break;
        case Token::Kind::Exponent:
            text += power < 0 ? L"E-" : content == "+" ? L"E+" : L"E";
            text += Digits(std::abs(power), exponent);
            break;
        case Token::Kind::Text:
            text += ToWide(content.c_str());
            break;
        case Token::Kind::General:
            text += WriteGeneral(number, 10, signs);
            break;
        default:
            break;
        }
    }
    return text;
}

} // namespace

NumberSigns NumberSigns::OfUser()
{
    return {AskWindows(LOCALE_SDECIMAL), AskWindows(LOCALE_STHOUSAND), AskWindows(LOCALE_SSHORTDATE)};
}

std::string_view UsualNumberFormat(int number) noexcept
{
    const auto found = std::ranges::find(kUsual, number, &std::pair<int, std::string_view>::first);
    return found != std::end(kUsual) ? found->second : ""sv;
}

std::wstring WriteGeneral(double number, int digits, const NumberSigns& signs)
{
    std::wstring text = std::format(L"{:.{}g}", number, std::max(digits, 1));
    if (const size_t place = text.find(L'e'); place != text.npos)
    {
        text[place] = L'E';
    }
    if (const size_t point = text.find(L'.'); point != text.npos)
    {
        text.replace(point, 1, signs.point);
    }
    return text;
}

WrittenNumber WriteNumber(double number, std::string_view format, const NumberSigns& signs, bool isFrom1904)
{
    if (!std::isfinite(number))
    {
        return {L"#NUM!"};
    }
    const std::vector<Section> sections = ReadFormat(format);
    // One for numbers above 0, one for those below, and one for 0, or whatever they say
    size_t index = 0;
    const bool hasConditions = !sections[0].condition.empty();
    if (hasConditions)
    {
        while (index + 1 < sections.size() && !sections[index].condition.empty() && !Fits(sections[index], number))
        {
            ++index;
        }
    }
    else if (sections.size() > 1)
    {
        index = number < 0 ? 1 : number == 0 && sections.size() > 2 ? 2 : 0;
    }
    const Section& section = sections[index];
    const bool isEmpty = section.tokens.empty();
    if (section.isDate && !section.Has(Token::Kind::General))
    {
        return {number >= 0 ? WriteDate(number, section, signs, isFrom1904) : std::wstring(L"########"), section.color};
    }
    if (isEmpty && sections.size() > 1)
    {
        return {L"", section.color}; // It should not be seen.
    }
    const bool isText =
        section.Has(Token::Kind::Text) && !section.Has(Token::Kind::Digit) && !section.Has(Token::Kind::General);
    std::wstring text =
        isEmpty ? WriteGeneral(std::abs(number), 10, signs) : WriteDigits(std::abs(number), section, signs);
    // A format for numbers below 0 has a sign of its own.
    const bool needsSign =
        number < 0 && (index == 0 || hasConditions) && !isText && text.find_first_of(L"123456789") != text.npos;
    return {(needsSign ? L"-" : L"") + text, section.color};
}

} // namespace lc
