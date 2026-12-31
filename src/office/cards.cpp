#include "pch.h"

#include "office/cards.h"
#include "common/encoded_text.h"
#include "common/unpack.h"
#include "office/shapes.h"
#include "office/simple_page.h"

#include <charconv>
#include <format>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

std::string ToUpper(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char letter) { return static_cast<char>(toupper(letter)); });
    return result;
}

// --- Lines ----------------------------------------------------------------------------------------------------------

// Written like "TEL;TYPE=CELL:123"
struct CardLine
{
    std::string name;
    std::string about; // what stands between the name and the colon, in capital letters
    std::string value;

    bool Says(std::string_view word) const noexcept { return about.find(word) != about.npos; }

    // Behind a name such as "CHARSET="
    std::string_view Parameter(std::string_view word) const noexcept
    {
        const size_t place = about.find(word);
        const std::string_view rest = place == about.npos ? ""sv : std::string_view(about).substr(place + word.size());
        return rest.substr(0, rest.find(';'));
    }

    // Commas and other signs have a stroke in front of them.
    std::wstring Text() const
    {
        const bool isQuoted = Says("QUOTED-PRINTABLE"sv);
        const std::wstring letters =
            FromCodePage(isQuoted ? FromQuotedPrintable(value) : value, CodePageOf(Parameter("CHARSET="sv)));
        std::wstring text;
        for (size_t i = 0; i < letters.size(); ++i)
        {
            const bool isSpecial = letters[i] == L'\\' && i + 1 < letters.size();
            i += isSpecial ? 1 : 0;
            const bool isEnd = isSpecial && (letters[i] == L'n' || letters[i] == L'N');
            text += isEnd ? L'\n' : letters[i] == L'\r' ? L' ' : letters[i];
        }
        return text;
    }

    // Several of them have semicolons between them.
    std::vector<std::wstring> Parts() const
    {
        std::vector<std::wstring> parts(1);
        for (const wchar_t letter : Text())
        {
            if (letter == L';')
            {
                parts.emplace_back();
            }
            else
            {
                parts.back() += letter;
            }
        }
        return parts;
    }
};

class CardLines
{
public:
    explicit CardLines(std::string_view text) noexcept : m_rest(text)
    {
        m_rest.remove_prefix(m_rest.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
    }

    // Nothing at the end. A line that begins with a space belongs to the one before it.
    std::optional<CardLine> Next()
    {
        while (!m_rest.empty())
        {
            std::string line(TakeLine());
            const size_t colon = FindColon(line);
            const std::string head = ToUpper(line.substr(0, colon));
            const bool isQuoted = head.find("QUOTED-PRINTABLE") != head.npos;
            while (m_rest.starts_with(' ') || m_rest.starts_with('\t'))
            {
                line += TakeLine().substr(1);
            }
            while (isQuoted && line.ends_with('=') && !m_rest.empty())
            {
                line.pop_back();
                line += TakeLine();
            }
            if (colon == line.npos)
            {
                continue;
            }
            const size_t end = std::min(head.find(';'), head.size());
            // Some have the name of a group in front of them.
            std::string name = head.substr(0, end);
            name.erase(0, name.rfind('.') + 1); // 0 if there is none
            return CardLine{std::move(name), head.substr(end), line.substr(colon + 1)};
        }
        return std::nullopt;
    }

private:
    std::string_view TakeLine() noexcept
    {
        std::string_view line = m_rest.substr(0, m_rest.find('\n'));
        m_rest.remove_prefix(std::min(line.size() + 1, m_rest.size()));
        line.remove_suffix(line.ends_with('\r') ? 1 : 0);
        return line;
    }

    // A colon between quotes belongs to a value.
    static size_t FindColon(std::string_view line) noexcept
    {
        bool isQuoted = false;
        for (size_t i = 0; i < line.size(); ++i)
        {
            isQuoted = line[i] == '"' ? !isQuoted : isQuoted;
            if (line[i] == ':' && !isQuoted)
            {
                return i;
            }
        }
        return line.npos;
    }

    std::string_view m_rest;
};

// --- People ---------------------------------------------------------------------------------------------------------

struct Person
{
    std::wstring name;
    std::wstring company;
    std::wstring title;
    std::vector<std::wstring> phones;
    std::vector<std::wstring> addresses; // for mail
    std::vector<std::wstring> places;
    std::wstring website;
    std::vector<uint8_t> photo;
};

std::wstring Join(const std::vector<std::wstring>& parts, std::wstring_view between)
{
    std::wstring text;
    for (const std::wstring& part : parts)
    {
        const size_t begin = part.find_first_not_of(L' ');
        text += !text.empty() && begin != part.npos ? between : std::wstring_view();
        text += begin != part.npos ? part.substr(begin) : std::wstring();
    }
    return text;
}

std::vector<uint8_t> ReadPhoto(const CardLine& line)
{
    constexpr std::string_view kMark = ";base64,";
    const size_t mark = line.value.starts_with("data:") ? line.value.find(kMark) : line.value.npos;
    const bool isInside = mark != line.value.npos || line.Says("BASE64"sv) || line.Says("ENCODING=B"sv);
    return isInside ? FromBase64(std::string_view(line.value).substr(mark == line.value.npos ? 0 : mark + kMark.size()))
                    : std::vector<uint8_t>(); // It is somewhere in the net.
}

void ReadLine(const CardLine& line, Person& person)
{
    const auto add = [](std::vector<std::wstring>& list, std::wstring text) {
        if (!text.empty() && std::ranges::find(list, text) == list.end())
        {
            list.push_back(std::move(text));
        }
    };
    if (line.name == "FN"sv)
    {
        person.name = line.Text();
    }
    else if (line.name == "N"sv && person.name.empty())
    {
        // The last name comes first.
        std::vector<std::wstring> parts = line.Parts();
        parts.resize(3);
        person.name = Join({parts[1], parts[2], parts[0]}, L" ");
    }
    else if (line.name == "ORG"sv)
    {
        person.company = Join(line.Parts(), L", ");
    }
    else if (line.name == "TITLE"sv)
    {
        person.title = line.Text();
    }
    else if (line.name == "TEL"sv)
    {
        const std::wstring number = line.Text();
        add(person.phones, number.starts_with(L"tel:") ? number.substr(4) : number);
    }
    else if (line.name == "EMAIL"sv)
    {
        add(person.addresses, line.Text());
    }
    else if (line.name == "ADR"sv)
    {
        std::vector<std::wstring> parts = line.Parts();
        parts.resize(7);
        std::wstring place = Join({parts[2], Join({parts[5], parts[3]}, L" "), parts[6]}, L", ");
        std::ranges::replace(place, L'\n', L' ');
        add(person.places, std::move(place));
    }
    else if (line.name == "URL"sv)
    {
        person.website = person.website.empty() ? line.Text() : person.website;
    }
    else if (line.name == "PHOTO"sv && person.photo.empty())
    {
        person.photo = ReadPhoto(line);
    }
}

// --- Dates ----------------------------------------------------------------------------------------------------------

struct Moment
{
    SYSTEMTIME time{};
    bool isWholeDay = false;

    bool IsNothing() const noexcept { return time.wYear == 0; }
};

struct Date
{
    std::wstring title;
    std::wstring place;
    std::wstring text;
    Moment begin;
    Moment end;
};

// Written like 20261231T180000. With a Z at the end, it is the time of Greenwich, and otherwise that of the place.
Moment ReadMoment(std::string_view text)
{
    const auto numberAt = [&](size_t place, size_t length) {
        int number = 0;
        const std::string_view digits = text.substr(std::min(place, text.size()), length);
        std::from_chars(digits.data(), digits.data() + digits.size(), number);
        return static_cast<WORD>(std::clamp(number, 0, 9999));
    };
    Moment moment{.time = {.wYear = numberAt(0, 4), .wMonth = numberAt(4, 2), .wDay = numberAt(6, 2)},
                  .isWholeDay = text.size() < 15};
    if (!moment.isWholeDay)
    {
        moment.time.wHour = numberAt(9, 2);
        moment.time.wMinute = numberAt(11, 2);
    }
    // This also finds the day of the week.
    FILETIME exact{};
    SYSTEMTIME checked{};
    if (!SystemTimeToFileTime(&moment.time, &exact) || !FileTimeToSystemTime(&exact, &checked))
    {
        return {};
    }
    SYSTEMTIME here{};
    const bool isMoved = text.ends_with('Z') && SystemTimeToTzSpecificLocalTime(nullptr, &checked, &here);
    moment.time = isMoved ? here : checked;
    return moment;
}

void ReadLine(const CardLine& line, Date& date)
{
    if (line.name == "SUMMARY"sv)
    {
        date.title = line.Text();
    }
    else if (line.name == "LOCATION"sv)
    {
        date.place = line.Text();
    }
    else if (line.name == "DESCRIPTION"sv)
    {
        date.text = line.Text();
    }
    else if (line.name == "DTSTART"sv || (line.name == "DUE"sv && date.begin.IsNothing()))
    {
        date.begin = ReadMoment(line.value);
    }
    else if (line.name == "DTEND"sv)
    {
        date.end = ReadMoment(line.value);
    }
}

std::wstring WriteWith(const SYSTEMTIME& date, const wchar_t* format)
{
    std::array<wchar_t, 80> text{};
    const int length = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &date, format, text.data(),
                                       static_cast<int>(text.size()), nullptr);
    std::wstring result = length > 0 ? text.data() : L"";
    CharUpperBuffW(result.data(), std::min<DWORD>(static_cast<DWORD>(result.size()), 1));
    return result;
}

bool IsSameDay(const SYSTEMTIME& one, const SYSTEMTIME& other) noexcept
{
    return one.wYear == other.wYear && one.wMonth == other.wMonth && one.wDay == other.wDay;
}

// From when to when, without what is said already
std::wstring WriteTimes(const Date& date)
{
    if (date.begin.IsNothing())
    {
        return {};
    }
    const std::wstring begin = date.begin.isWholeDay ? L"" : WriteTime(date.begin.time);
    if (date.end.IsNothing() || date.end.isWholeDay)
    {
        return begin;
    }
    const std::wstring end = WriteTime(date.end.time);
    const std::wstring last = IsSameDay(date.begin.time, date.end.time) ? end : WriteDay(date.end.time) + L"  " + end;
    return begin == last ? begin : begin + L" \u2013 " + last;
}

// --- Writing --------------------------------------------------------------------------------------------------------

constexpr float kWidth = 400;
constexpr float kMargin = 26;

// Everything about one person or one date is below each other, with a sign in front that says what it is.
class RowWriter
{
public:
    explicit RowWriter(Typesetter& typesetter) noexcept : m_typesetter(typesetter) {}

    void Add(const wchar_t* sign, const std::wstring& text)
    {
        constexpr size_t kMost = 7;
        constexpr float kSign = 24;
        if (text.empty() || m_rows.size() >= kMost)
        {
            return;
        }
        Block block = MakeLine(L"", 11.5f);
        Paragraph& paragraph = *block.paragraph;
        paragraph.left = kSign;
        paragraph.first = -kSign;
        paragraph.tabs = {{.place = kSign}};
        paragraph.after = 5;
        Letters letters = paragraph.end;
        letters.font = L"Segoe UI Symbol";
        letters.color = kPaleInk;
        paragraph.pieces.push_back({.text = std::wstring(sign) + L"\t", .letters = std::move(letters)});
        paragraph.pieces.push_back({.text = text.substr(0, 160), .letters = paragraph.end});
        m_rows.push_back(std::move(block));
    }

    LaidText Finish(float width) { return {m_typesetter, std::move(m_rows), width}; }

private:
    Typesetter& m_typesetter;
    std::vector<Block> m_rows;
};

std::shared_ptr<const Picture> LoadPhoto(const Person& person)
{
    constexpr int kEnough = 600;
    return person.photo.empty() ? nullptr : LoadPicture(person.photo, kEnough);
}

std::unique_ptr<PrintedPage> WritePerson(const Person& person, Typesetter& typesetter)
{
    constexpr float kCircle = 96;
    constexpr float kLeft = kMargin + kCircle + 18;
    std::vector<Block> names;
    names.push_back(MakeLine(person.name.empty() ? person.company : person.name, 20, kInk, true));
    for (const std::wstring& line : {person.title, person.name.empty() ? L"" : person.company})
    {
        if (!line.empty())
        {
            names.push_back(MakeLine(line, 11.5f, kPaleInk));
        }
    }
    const LaidText who(typesetter, std::move(names), kWidth - kMargin - kLeft);
    RowWriter rows(typesetter);
    std::ranges::for_each(person.phones, [&](const std::wstring& phone) { rows.Add(L"\u260e", phone); });
    std::ranges::for_each(person.addresses, [&](const std::wstring& address) { rows.Add(L"\u2709", address); });
    std::ranges::for_each(person.places, [&](const std::wstring& place) { rows.Add(L"\u2302", place); });
    rows.Add(L"\U0001f310", person.website);
    const LaidText about = rows.Finish(kWidth - 2 * kMargin);
    const float top = kMargin + std::max(kCircle, who.Height()) + 20;
    auto page = std::make_unique<PrintedPage>(kWidth, top + about.Height() + kMargin - 5);
    DrawPerson(*page, typesetter, {kMargin, kMargin, kMargin + kCircle, kMargin + kCircle},
               person.name.empty() ? person.company : person.name, LoadPhoto(person));
    who.Draw(*page, kLeft, kMargin + std::max((kCircle - who.Height()) / 2, 0.0f));
    about.Draw(*page, kMargin, top);
    return page;
}

// A sheet of a calendar that hangs on the wall
void DrawSheet(PrintedPage& page, Typesetter& typesetter, const Frame& frame, const SYSTEMTIME& date, bool isLarge)
{
    constexpr uint32_t kRed = 0xffd13438;
    const float size = frame.Height();
    const float band = size * 0.27f;
    page.Fill(frame, 0xfff3f3f3);
    page.Fill({frame.left, frame.top, frame.right, frame.top + band}, kRed);
    const auto write = [&](const std::wstring& text, float letters, uint32_t color, bool isBold, const Frame& place) {
        LaidText(typesetter, MakeList(MakeLine(text, letters, color, isBold, Side::Middle)), frame.Width())
            .Draw(page, place, Side::Middle);
    };
    write(WriteWith(date, isLarge ? L"MMMM" : L"MMM"), band * 0.52f, 0xffffffff, true,
          {frame.left, frame.top, frame.right, frame.top + band});
    const float below = isLarge ? frame.bottom - size * 0.2f : frame.bottom;
    write(std::to_wstring(date.wDay), size * (isLarge ? 0.36f : 0.42f), kInk, true,
          {frame.left, frame.top + band, frame.right, below});
    if (isLarge)
    {
        write(WriteWith(date, L"dddd"), size * 0.1f, kPaleInk, false,
              {frame.left, below - size * 0.05f, frame.right, frame.bottom});
    }
}

std::unique_ptr<PrintedPage> WriteDate(const Date& date, Typesetter& typesetter)
{
    constexpr float kSheet = 106;
    const float left = date.begin.IsNothing() ? kMargin : kMargin + kSheet + 18;
    std::vector<Block> names;
    names.push_back(MakeLine(date.title, 17, kInk, true, Side::Left, 120));
    const LaidText title(typesetter, std::move(names), kWidth - kMargin - left);
    RowWriter rows(typesetter);
    const std::wstring times = WriteTimes(date);
    rows.Add(L"\u23f2",
             date.begin.IsNothing() ? L"" : WriteDay(date.begin.time) + (times.empty() ? L"" : L"  ") + times);
    std::wstring place = date.place;
    std::ranges::replace(place, L'\n', L' ');
    rows.Add(L"\u2302", place);
    const LaidText about = rows.Finish(kWidth - 2 * kMargin);
    const LaidText text(typesetter, MakeList(MakeLine(date.text, 10, kPaleInk, false, Side::Left, 500)),
                        kWidth - 2 * kMargin);
    constexpr float kLongest = 130;
    const float top = kMargin + std::max(date.begin.IsNothing() ? 0 : kSheet, title.Height()) + 20;
    const float textHeight = date.text.empty() ? 0 : std::min(text.Height(), kLongest) + 8;
    auto page = std::make_unique<PrintedPage>(kWidth, top + about.Height() + textHeight + kMargin - 5);
    if (!date.begin.IsNothing())
    {
        DrawSheet(*page, typesetter, {kMargin, kMargin, kMargin + kSheet, kMargin + kSheet}, date.begin.time, true);
    }
    title.Draw(*page, left, kMargin);
    about.Draw(*page, kMargin, top);
    page->LookThrough(Frame{0, 0, kWidth, top + about.Height() + textHeight});
    text.Draw(*page, kMargin, top + about.Height() + 3);
    page->LookThrough(std::nullopt);
    return page;
}

// Many of them, one below the other. What is in front of each is drawn into a square.
struct ListRow
{
    std::wstring title;
    std::wstring text;
    std::function<void(PrintedPage& page, const Frame& frame)> draw;
};

std::unique_ptr<PrintedPage> WriteList(const std::vector<ListRow>& rows, Typesetter& typesetter)
{
    constexpr float kRow = 48;
    constexpr float kSquare = 36;
    constexpr float kHeight = 540;
    constexpr float kLeft = kMargin + kSquare + 14;
    const float height = std::min(2 * kMargin + kRow * static_cast<float>(rows.size()), kHeight);
    auto page = std::make_unique<PrintedPage>(kWidth, height);
    float top = kMargin;
    for (const ListRow& row : rows)
    {
        if (top >= height)
        {
            break;
        }
        row.draw(*page, {kMargin, top, kMargin + kSquare, top + kSquare});
        std::vector<Block> lines;
        lines.push_back(MakeLine(row.title, 13, kInk, true));
        lines.push_back(MakeLine(row.text, 10.5f, kPaleInk));
        std::ranges::for_each(lines, [](Block& block) { block.paragraph->isWrapped = false; });
        page->LookThrough(Frame{kLeft, top, kWidth - kMargin, top + kRow});
        LaidText(typesetter, std::move(lines), kWidth - kMargin - kLeft).Draw(*page, kLeft, top + 1);
        page->LookThrough(std::nullopt);
        top += kRow;
    }
    return page;
}

} // namespace

bool IsCard(std::span<const uint8_t> beginning) noexcept
{
    std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    text.remove_prefix(text.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
    text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
    constexpr std::string_view kBeginnings[] = {"BEGIN:VCARD", "BEGIN:VCALENDAR"};
    return std::ranges::any_of(kBeginnings, [&](std::string_view wanted) {
        return text.size() > wanted.size() && _strnicmp(text.data(), wanted.data(), wanted.size()) == 0;
    });
}

std::unique_ptr<PictureReader> OpenCard(const std::vector<uint8_t>& file)
{
    constexpr size_t kMost = 1000; // More do not fit on a page.
    std::vector<Person> people;
    std::vector<Date> dates;
    CardLines lines({reinterpret_cast<const char*>(file.data()), file.size()});
    std::vector<std::string> open; // Reminders are in dates, and so on.
    for (std::optional<CardLine> line = lines.Next(); line && people.size() + dates.size() < kMost; line = lines.Next())
    {
        if (line->name == "BEGIN"sv)
        {
            open.push_back(ToUpper(line->value));
            if (open.back() == "VCARD"sv)
            {
                people.emplace_back();
            }
            else if (open.back() == "VEVENT"sv || open.back() == "VTODO"sv)
            {
                dates.emplace_back();
            }
        }
        else if (line->name == "END"sv)
        {
            open.resize(open.size() - (open.empty() ? 0 : 1));
        }
        else if (!open.empty() && open.back() == "VCARD"sv)
        {
            ReadLine(*line, people.back());
        }
        else if (!open.empty() && (open.back() == "VEVENT"sv || open.back() == "VTODO"sv))
        {
            ReadLine(*line, dates.back());
        }
    }
    std::erase_if(people, [](const Person& person) {
        return person.name.empty() && person.company.empty() && person.phones.empty() && person.addresses.empty();
    });
    for (Person& person : people)
    {
        // Somebody without a name has at least one of these.
        const std::wstring& other = !person.addresses.empty() ? person.addresses[0]
                                    : !person.phones.empty()  ? person.phones[0]
                                                              : person.company;
        person.name = person.name.empty() && person.company.empty() ? other : person.name;
    }
    std::erase_if(dates, [](const Date& date) { return date.title.empty() && date.begin.IsNothing(); });
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, people.empty() && dates.empty());
    Typesetter typesetter;
    if (people.size() == 1)
    {
        return WritePerson(people[0], typesetter);
    }
    if (dates.size() == 1)
    {
        return WriteDate(dates[0], typesetter);
    }
    std::vector<ListRow> rows;
    for (const Person& person : people)
    {
        const std::wstring& name = !person.name.empty() ? person.name : person.company;
        const std::wstring& more = !person.phones.empty() ? person.phones[0] : person.company;
        rows.push_back({name, !more.empty() || person.addresses.empty() ? more : person.addresses[0],
                        [&person, &name, &typesetter](PrintedPage& page, const Frame& frame) {
                            DrawPerson(page, typesetter, frame, name, LoadPhoto(person));
                        }});
    }
    std::ranges::stable_sort(dates, {}, [](const Date& date) {
        const SYSTEMTIME& time = date.begin.time;
        return std::tuple(time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute);
    });
    for (const Date& date : dates)
    {
        const std::wstring times = WriteTimes(date);
        const std::wstring day = date.begin.IsNothing() ? L"" : WriteDay(date.begin.time);
        rows.push_back(
            {date.title,
             day + (times.empty() ? L"" : L"  ") + times + (date.place.empty() ? L"" : L"  \u00b7  ") + date.place,
             [&date, &typesetter](PrintedPage& page, const Frame& frame) {
                 if (!date.begin.IsNothing())
                 {
                     DrawSheet(page, typesetter, frame, date.begin.time, false);
                 }
             }});
    }
    return WriteList(rows, typesetter);
}

} // namespace lc
