#include "pch.h"

#include "office/mail.h"
#include "common/text.h"
#include "common/unpack.h"
#include "image/storage_file.h"
#include "office/bytes.h"
#include "office/format.h"
#include "office/outlines.h"
#include "office/shapes.h"
#include "office/web_page.h"

#include <charconv>
#include <format>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

struct Attachment
{
    std::wstring name;
    std::string address; // by which the text calls it, if it is a picture in there
    std::vector<uint8_t> content;
};

struct Mail
{
    std::wstring subject;
    std::wstring sender;
    std::wstring address; // of the sender
    std::wstring receivers;
    std::wstring date;
    std::string web;   // the text for a browser, in UTF-8
    std::wstring text; // or without any format
    std::vector<Attachment> attachments;
};

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

std::string ToLower(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char letter) { return static_cast<char>(tolower(letter)); });
    return result;
}

std::string_view Trim(std::string_view text) noexcept
{
    constexpr std::string_view kSpaces = " \t\r\n";
    text.remove_prefix(std::min(text.find_first_not_of(kSpaces), text.size()));
    return text.substr(0, text.find_last_not_of(kSpaces) + 1); // 0 if there is nothing
}

// --- Letters of every country ---------------------------------------------------------------------------------------

UINT ToCodePage(std::string_view name)
{
    constexpr std::pair<std::string_view, UINT> kPages[] = {
        {"utf-8", CP_UTF8},      {"utf8", CP_UTF8},      {"us-ascii", CP_UTF8},   {"iso-8859-1", 1252},
        {"iso-8859-2", 28592},   {"iso-8859-5", 28595},  {"iso-8859-7", 28597},   {"iso-8859-8", 28598},
        {"iso-8859-8-i", 28598}, {"iso-8859-9", 1254},   {"iso-8859-15", 28605},  {"windows-1250", 1250},
        {"windows-1251", 1251},  {"windows-1252", 1252}, {"windows-1253", 1253},  {"windows-1254", 1254},
        {"windows-1255", 1255},  {"windows-1256", 1256}, {"windows-1257", 1257},  {"windows-1258", 1258},
        {"koi8-r", 20866},       {"koi8-u", 21866},      {"gb2312", 936},         {"gbk", 936},
        {"gb18030", 54936},      {"big5", 950},          {"shift_jis", 932},      {"iso-2022-jp", 50220},
        {"euc-jp", 20932},       {"euc-kr", 949},        {"ks_c_5601-1987", 949}, {"utf-7", CP_UTF7},
    };
    const auto found = std::ranges::find(kPages, ToLower(Trim(name)), &std::pair<std::string_view, UINT>::first);
    return found != std::end(kPages) ? found->second : CP_UTF8;
}

std::wstring FromCodePage(std::string_view text, UINT page)
{
    if (page == CP_UTF8)
    {
        return ToWide(std::string(text).c_str()); // This also knows what to do if it is something else.
    }
    const auto length = static_cast<int>(std::min<size_t>(text.size(), INT_MAX));
    std::wstring wide(static_cast<size_t>(length), L'\0');
    const int count = MultiByteToWideChar(page, 0, text.data(), length, wide.data(), static_cast<int>(wide.size()));
    wide.resize(static_cast<size_t>(std::max(count, 0)));
    return wide;
}

// "=3D" is a sign that would not have been safe on its way, and "=" at the end of a line says that it goes on.
std::string FromQuoted(std::string_view text, bool isWord)
{
    const auto digitOf = [](char letter) {
        return letter >= '0' && letter <= '9'   ? letter - '0'
               : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10
               : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
                                                : -1;
    };
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '=')
        {
            result += isWord && text[i] == '_' ? ' ' : text[i];
            continue;
        }
        const int high = i + 1 < text.size() ? digitOf(text[i + 1]) : -1;
        const int low = i + 2 < text.size() ? digitOf(text[i + 2]) : -1;
        if (high >= 0 && low >= 0)
        {
            result += static_cast<char>(high * 16 + low);
            i += 2;
        }
        else
        {
            i = std::min(text.find('\n', i), text.size() - 1);
        }
    }
    return result;
}

std::string ToString(const std::vector<uint8_t>& data)
{
    return std::string(ToText(data));
}

// Words with other letters are written like "=?utf-8?B?...?=". Between two of them, a space means nothing.
std::wstring ReadWords(std::string_view text)
{
    std::wstring result;
    std::string bytes; // Letters can be cut in two between two words.
    UINT page = CP_UTF8;
    const auto finish = [&] {
        result += bytes.empty() ? std::wstring() : FromCodePage(bytes, page);
        bytes.clear();
    };
    while (!text.empty())
    {
        const size_t begin = std::min(text.find("=?"sv), text.size());
        const std::string_view before = text.substr(0, begin);
        const size_t kind = text.find('?', begin + 2);
        const size_t content = kind == text.npos ? kind : text.find('?', kind + 1);
        const size_t end = content == text.npos ? content : text.find("?="sv, content + 1);
        if (end == text.npos || begin == text.size())
        {
            finish();
            result += FromCodePage(text, CP_UTF8);
            break;
        }
        if (!Trim(before).empty() || (bytes.empty() && result.empty()))
        {
            finish();
            result += FromCodePage(before, CP_UTF8);
        }
        const std::string_view letters = text.substr(content + 1, end - content - 1);
        std::string_view name = text.substr(begin + 2, kind - begin - 2);
        name = name.substr(0, name.find('*')); // Behind it, there can be the language.
        if (const UINT next = ToCodePage(name); next != page)
        {
            finish();
            page = next;
        }
        const bool isBase64 = text[kind + 1] == 'B' || text[kind + 1] == 'b';
        bytes += isBase64 ? ToString(FromBase64(letters)) : FromQuoted(letters, true);
        text.remove_prefix(end + 2);
    }
    finish();
    std::erase(result, L'\r');
    std::erase(result, L'\n');
    return result;
}

// --- Letters of every program ---------------------------------------------------------------------------------------

// What is said about a letter, or about one of its parts, in lines like "Subject: ..."
class Heads
{
public:
    // Takes them from the beginning of the text.
    explicit Heads(std::string_view& text)
    {
        while (!text.empty())
        {
            const size_t end = std::min(text.find('\n'), text.size());
            const std::string_view line = text.substr(0, end);
            text.remove_prefix(std::min(end + 1, text.size()));
            if (Trim(line).empty())
            {
                break;
            }
            const size_t colon = line.find(':');
            if ((line[0] == ' ' || line[0] == '\t') && !m_lines.empty())
            {
                m_lines.back().second += " " + std::string(Trim(line)); // It goes on.
            }
            else if (colon != line.npos && colon > 0)
            {
                m_lines.emplace_back(ToLower(Trim(line.substr(0, colon))), Trim(line.substr(colon + 1)));
            }
        }
    }

    std::string_view operator[](std::string_view name) const noexcept
    {
        const auto found = std::ranges::find(m_lines, name, &std::pair<std::string, std::string>::first);
        return found != m_lines.end() ? std::string_view(found->second) : std::string_view();
    }

    // Such as the name of a file in "attachment; filename=\"a.pdf\""
    std::string Parameter(std::string_view line, std::string_view name) const
    {
        const std::string_view whole = (*this)[line];
        const std::string lower = ToLower(whole);
        for (const bool isCoded : {false, true})
        {
            // Those with other letters have a star behind their name.
            const std::string wanted = std::string(name) + (isCoded ? "*" : "");
            for (size_t place = lower.find(wanted); place != lower.npos; place = lower.find(wanted, place + 1))
            {
                const size_t equals = lower.find_first_not_of(' ', place + wanted.size());
                const bool isBegin =
                    place == 0 || lower[place - 1] == ' ' || lower[place - 1] == ';' || lower[place - 1] == '\t';
                if (!isBegin || equals == lower.npos || lower[equals] != '=')
                {
                    continue;
                }
                std::string_view value = Trim(whole.substr(equals + 1));
                const bool isQuoted = value.starts_with('"');
                value = isQuoted ? value.substr(1, value.find('"', 1) - 1) : Trim(value.substr(0, value.find(';')));
                return isCoded ? FromPercents(value) : std::string(value);
            }
        }
        return {};
    }

private:
    // Written like "UTF-8''a%20name"
    static std::string FromPercents(std::string_view text)
    {
        text.remove_prefix(text.rfind('\'') == text.npos ? 0 : text.rfind('\'') + 1);
        std::string quoted(text);
        std::ranges::replace(quoted, '=', '_');
        std::ranges::replace(quoted, '%', '=');
        return FromQuoted(quoted, false);
    }

    std::vector<std::pair<std::string, std::string>> m_lines;
};

std::wstring MonthOrDate(const SYSTEMTIME& date)
{
    std::array<wchar_t, 80> day{};
    std::array<wchar_t, 80> time{};
    const bool isDate = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &date, nullptr, day.data(),
                                        static_cast<int>(day.size()), nullptr) > 0;
    const bool isTime = GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &date, nullptr, time.data(),
                                        static_cast<int>(time.size())) > 0;
    return isDate && isTime ? std::wstring(day.data()) + L"  " + time.data() : std::wstring();
}

// Written like "Thu, 31 Dec 2026 06:10:11 +0100", as the clock of the sender says
std::wstring ReadDate(std::string_view text)
{
    constexpr std::string_view kMonths = "jan feb mar apr may jun jul aug sep oct nov dec";
    text.remove_prefix(text.find(',') == text.npos ? 0 : text.find(',') + 1);
    std::vector<std::string_view> words;
    while (!(text = Trim(text)).empty() && words.size() < 4)
    {
        words.push_back(text.substr(0, text.find_first_of(" \t")));
        text.remove_prefix(words.back().size());
    }
    if (words.size() < 4)
    {
        return {};
    }
    const auto toNumber = [](std::string_view word) {
        int number = 0;
        std::from_chars(word.data(), word.data() + word.size(), number);
        return static_cast<WORD>(std::clamp(number, 0, 9999));
    };
    const size_t month = kMonths.find(ToLower(words[1].substr(0, 3)));
    const std::string_view time = words[3];
    SYSTEMTIME date{.wYear = toNumber(words[2]),
                    .wMonth = static_cast<WORD>(month == kMonths.npos ? 0 : month / 4 + 1),
                    .wDay = toNumber(words[0]),
                    .wHour = toNumber(time.substr(0, 2)),
                    .wMinute = toNumber(time.size() >= 5 ? time.substr(3, 2) : ""sv)};
    date.wYear = static_cast<WORD>(date.wYear < 70    ? date.wYear + 2000
                                   : date.wYear < 100 ? date.wYear + 1900
                                                      : date.wYear);
    return MonthOrDate(date);
}

// Written like "\"A name\" <somebody@somewhere>". One of both can be missing.
std::pair<std::wstring, std::wstring> SplitAddress(const std::wstring& text)
{
    const size_t begin = text.rfind(L'<');
    const size_t end = text.find(L'>', begin == text.npos ? 0 : begin);
    std::wstring name = text.substr(0, begin);
    std::wstring address = begin == text.npos ? text : text.substr(begin + 1, end - begin - 1);
    std::erase(name, L'"');
    const size_t first = std::min(name.find_first_not_of(L" \t"), name.size());
    name = name.substr(first, name.find_last_not_of(L" \t") + 1 - first);
    if (name.empty() || name == address)
    {
        return {address, L""};
    }
    return {name, address};
}

// Only the names of several people
std::wstring ReadNames(const std::wstring& text)
{
    std::wstring names;
    size_t begin = 0;
    bool isQuoted = false;
    for (size_t i = 0; i <= text.size(); ++i)
    {
        isQuoted = i < text.size() && text[i] == L'"' ? !isQuoted : isQuoted;
        if (i == text.size() || (!isQuoted && (text[i] == L',' || text[i] == L';')))
        {
            const std::wstring name = SplitAddress(text.substr(begin, i - begin)).first;
            const size_t first = std::min(name.find_first_not_of(L' '), name.size());
            names += (names.empty() || first == name.size() ? L"" : L", ") + name.substr(first);
            begin = i + 1;
        }
    }
    return names;
}

class MailParser
{
public:
    static Mail Read(std::string_view text)
    {
        MailParser parser;
        const std::string_view whole = text;
        const Heads heads(text);
        Mail& mail = parser.m_mail;
        mail.subject = ReadWords(heads["subject"]);
        std::tie(mail.sender, mail.address) = SplitAddress(ReadWords(heads["from"]));
        mail.receivers = ReadNames(ReadWords(heads["to"]));
        mail.date = ReadDate(heads["date"]);
        parser.ReadPart(whole, 0);
        return std::move(mail);
    }

private:
    void ReadPart(std::string_view text, int depth)
    {
        constexpr int kDeepest = 10;
        constexpr size_t kMostAttachments = 100;
        const Heads heads(text);
        const std::string kind = ToLower(Trim(heads["content-type"].substr(0, heads["content-type"].find(';'))));
        const std::string border = heads.Parameter("content-type", "boundary");
        if (kind.starts_with("multipart/") && !border.empty() && depth < kDeepest)
        {
            ReadParts(text, border, depth);
            return;
        }
        std::string name = heads.Parameter("content-disposition", "filename");
        name = name.empty() ? heads.Parameter("content-type", "name") : name;
        const std::string about = ToLower(heads["content-disposition"]);
        const bool isText = kind.empty() || kind == "text/plain"sv || kind == "text/html"sv;
        const bool isAttachment = about.starts_with("attachment") || !isText || !name.empty();
        if (isAttachment && m_mail.attachments.size() >= kMostAttachments)
        {
            return;
        }
        std::vector<uint8_t> content = Unwrap(text, ToLower(Trim(heads["content-transfer-encoding"])));
        if (isAttachment)
        {
            std::string_view address = heads["content-id"];
            address.remove_prefix(address.starts_with('<') ? 1 : 0);
            address = address.substr(0, address.find('>'));
            m_mail.attachments.push_back({ReadWords(name), std::string(address), std::move(content)});
            return;
        }
        const std::wstring letters =
            FromCodePage(ToText(content), ToCodePage(heads.Parameter("content-type", "charset")));
        if (kind == "text/html"sv)
        {
            m_mail.web = m_mail.web.empty() ? ToUtf8(letters) : m_mail.web;
        }
        else
        {
            m_mail.text += (m_mail.text.empty() ? L"" : L"\n") + letters;
        }
    }

    // They have a line between them.
    void ReadParts(std::string_view text, const std::string& border, int depth)
    {
        constexpr size_t kMostParts = 200;
        const std::string line = "--" + border;
        size_t begin = text.find(line);
        for (size_t i = 0; i < kMostParts && begin != text.npos; ++i)
        {
            begin += line.size();
            if (text.substr(begin).starts_with("--"sv))
            {
                break;
            }
            begin = text.find('\n', begin);
            if (begin == text.npos)
            {
                break;
            }
            const size_t end = text.find(line, ++begin);
            ReadPart(text.substr(begin, end - begin), depth + 1);
            begin = end;
        }
    }

    static std::vector<uint8_t> Unwrap(std::string_view text, std::string_view way)
    {
        if (way == "base64"sv)
        {
            return FromBase64(text);
        }
        const std::string plain = way == "quoted-printable"sv ? FromQuoted(text, false) : std::string(text);
        return {plain.begin(), plain.end()};
    }

    Mail m_mail;
};

// --- Outlook --------------------------------------------------------------------------------------------------------

// Everything has a number, and its name says whether the letters have one byte or two.
std::wstring ReadProperty(const StorageFile& storage, std::string_view number)
{
    const auto nameOf = [&](std::string_view kind) {
        const std::string name = std::format("__substg1.0_{}{}", number, kind);
        return std::wstring(name.begin(), name.end());
    };
    const std::vector<uint8_t> wide = storage.Read(nameOf("001F"));
    std::wstring text(wide.size() / sizeof(wchar_t), L'\0');
    memcpy(text.data(), wide.data(), text.size() * sizeof(wchar_t));
    text = text.empty() ? FromCodePage(ToText(storage.Read(nameOf("001E"))), CP_UTF8) : text;
    text.resize(std::min(text.find(L'\0'), text.size()));
    return text;
}

std::vector<uint8_t> ReadData(const StorageFile& storage, std::string_view number)
{
    const std::string name = std::format("__substg1.0_{}0102", number);
    return storage.Read(std::wstring(name.begin(), name.end()));
}

// Dates are in a list of all short things.
std::wstring ReadDate(const StorageFile& storage)
{
    constexpr size_t kHeader = 32;
    constexpr size_t kEntry = 16;
    const std::vector<uint8_t> list = storage.Read(L"__properties_version1.0");
    for (const uint32_t wanted : {0x00390040u, 0x0e060040u}) // when it was sent, or has come
    {
        for (size_t place = kHeader; place + kEntry <= list.size(); place += kEntry)
        {
            if (At<uint32_t>(list, place) != wanted)
            {
                continue;
            }
            const auto time = At<FILETIME>(list, place + 8);
            SYSTEMTIME all{};
            SYSTEMTIME here{};
            if (FileTimeToSystemTime(&time, &all) && SystemTimeToTzSpecificLocalTime(nullptr, &all, &here))
            {
                return MonthOrDate(here);
            }
        }
    }
    return {};
}

Mail ReadOutlookItem(const StorageFile& storage)
{
    Mail mail;
    mail.subject = ReadProperty(storage, "0037");
    mail.sender = ReadProperty(storage, "0C1A");
    mail.sender = mail.sender.empty() ? ReadProperty(storage, "0042") : mail.sender;
    for (const std::string_view number : {"5D01"sv, "0C1F"sv, "0065"sv})
    {
        const std::wstring address = ReadProperty(storage, number);
        const bool isAddress = address.find(L'@') != address.npos; // Inside of a company, there is something else.
        mail.address = mail.address.empty() && isAddress ? address : mail.address;
    }
    mail.receivers = ReadNames(ReadProperty(storage, "0E04"));
    mail.date = ReadDate(storage);
    const std::vector<uint8_t> web = ReadData(storage, "1013");
    if (!web.empty())
    {
        // It says itself which letters it has.
        const std::string lower = ToLower(ToText(web).substr(0, 4000));
        const size_t place = lower.find("charset=");
        const std::string name =
            place == lower.npos ? "" : lower.substr(place + 8, lower.find_first_of("\"'> ;", place + 9) - place - 8);
        const std::string_view plain = std::string_view(name).substr(name.starts_with('"') ? 1 : 0);
        mail.web = ToUtf8(FromCodePage(ToText(web), ToCodePage(plain)));
    }
    mail.text = ReadProperty(storage, "1000");
    constexpr std::wstring_view kAttachment = L"__attach_version1.0_#";
    constexpr size_t kMostAttachments = 100;
    for (const std::wstring& folder : storage.Folders())
    {
        const std::optional<StorageFile> inside =
            folder.starts_with(kAttachment) && mail.attachments.size() < kMostAttachments ? storage.Open(folder)
                                                                                          : std::nullopt;
        if (inside)
        {
            const std::wstring name = ReadProperty(*inside, "3707");
            const std::wstring address = ReadProperty(*inside, "3712");
            mail.attachments.push_back(
                {name.empty() ? ReadProperty(*inside, "3704") : name, ToUtf8(address), ReadData(*inside, "3701")});
        }
    }
    return mail;
}

// --- Writing --------------------------------------------------------------------------------------------------------

constexpr uint32_t kBlack = 0xff202020;
constexpr uint32_t kGrey = 0xff6e6e6e;

Block MakeBlock(std::wstring text, float size, uint32_t color, bool isBold = false, Side side = Side::Left)
{
    constexpr size_t kMost = 400;
    text.resize(std::min(text.size(), kMost));
    const Letters letters = {.font = L"Segoe UI", .size = size, .color = color, .isBold = isBold};
    Block block;
    block.paragraph = Paragraph{.end = letters, .side = side};
    block.paragraph->pieces.push_back({.text = std::move(text), .letters = letters});
    return block;
}

std::vector<Block> ToBlocks(std::wstring_view text)
{
    constexpr size_t kMost = 12'000; // letters, of which most have no space
    text = text.substr(0, kMost);
    std::vector<Block> blocks;
    while (!text.empty())
    {
        const std::wstring_view line = text.substr(0, text.find(L'\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        const std::wstring words(line.substr(0, line.find_last_not_of(L" \t\r") + 1)); // 0 if there are none
        Block& block = blocks.emplace_back(MakeBlock(L"", 10.5f, words.starts_with(L'>') ? kGrey : kBlack));
        block.paragraph->pieces[0].text = words;
        if (words.empty())
        {
            block.paragraph->pieces.clear();
        }
    }
    return blocks;
}

// The first letters of the first and the last name
std::wstring ToInitials(const std::wstring& name)
{
    std::wstring initials;
    size_t last = name.npos;
    for (size_t i = 0; i < name.size(); ++i)
    {
        const bool isBegin = i == 0 || name[i - 1] == L' ' || name[i - 1] == L'"' || name[i - 1] == L'(';
        if (isBegin && IsCharAlphaW(name[i]))
        {
            initials = initials.empty() ? std::wstring(1, name[i]) : initials;
            last = i;
        }
    }
    initials += last != name.npos && last > 0 && initials.size() == 1 ? std::wstring(1, name[last]) : L"";
    CharUpperW(initials.data());
    return initials;
}

const wchar_t* WordForReceiver() noexcept
{
    switch (PRIMARYLANGID(GetUserDefaultUILanguage()))
    {
    case LANG_ITALIAN:
        return L"A: ";
    case LANG_GERMAN:
        return L"An: ";
    case LANG_FRENCH:
        return L"\u00c0 : ";
    case LANG_SPANISH:
    case LANG_PORTUGUESE:
        return L"Para: ";
    case LANG_DUTCH:
        return L"Aan: ";
    default:
        return L"To: ";
    }
}

class MailWriter
{
public:
    explicit MailWriter(const Mail& mail) : m_mail(mail) {}

    std::unique_ptr<PrintedPage> Write()
    {
        constexpr Frame kPaper = {0, 0, 595.3f, 841.9f}; // A4
        constexpr float kMargin = 46;
        constexpr float kRight = kPaper.right - kMargin;
        constexpr float kWidth = kRight - kMargin;
        auto page = std::make_unique<PrintedPage>(kPaper.right, kPaper.bottom);
        float top = kMargin;
        const LaidText subject(m_typesetter, OneBlock(MakeBlock(m_mail.subject, 17, kBlack, true)), kWidth);
        subject.Draw(*page, kMargin, top);
        top += (m_mail.subject.empty() ? 0 : subject.Height()) + 12;

        // A circle with the first letters, as most programs for mail show people
        constexpr float kCircle = 34;
        constexpr float kDate = 110;
        const std::wstring name = m_mail.sender.empty() ? L"?" : m_mail.sender;
        DrawCircle(*page, {kMargin, top, kMargin + kCircle, top + kCircle}, name);
        const float left = kMargin + kCircle + 10;
        std::vector<Block> people;
        people.push_back(MakeBlock(name, 11.5f, kBlack, true));
        if (!m_mail.address.empty())
        {
            const Letters letters = {.font = L"Segoe UI", .size = 9.5f, .color = kGrey};
            people[0].paragraph->pieces.push_back({.text = L"  " + m_mail.address.substr(0, 100), .letters = letters});
        }
        if (!m_mail.receivers.empty())
        {
            people.push_back(MakeBlock(WordForReceiver() + m_mail.receivers.substr(0, 150), 9.5f, kGrey));
        }
        const LaidText who(m_typesetter, std::move(people), kRight - kDate - left);
        who.Draw(*page, left, top);
        const LaidText when(m_typesetter, OneBlock(MakeBlock(m_mail.date, 9.5f, kGrey, false, Side::Right)), kDate);
        when.Draw(*page, kRight - kDate, top + 2);
        top += std::max(who.Height(), kCircle) + 12;
        top = DrawAttachments(*page, kMargin, kRight, top);
        page->DrawLine({kMargin, top}, {kRight, top}, {.color = 0xffd0d0d0, .width = 0.75f});
        top += 14;

        const std::vector<Block> blocks = ReadText(kWidth);
        Flow flow(m_typesetter, kPaper, {kMargin, top, kRight, kPaper.bottom - kMargin}, top, kPaper.bottom - kMargin);
        flow.Put(blocks);
        flow.Draw(*page, 0, 0);
        return page;
    }

private:
    static std::vector<Block> OneBlock(Block block)
    {
        std::vector<Block> blocks;
        blocks.push_back(std::move(block));
        return blocks;
    }

    std::vector<Block> ReadText(float width) const
    {
        std::vector<Block> blocks;
        if (!m_mail.web.empty())
        {
            const auto find = [this](std::string_view address) { return FindPicture(address); };
            blocks = ReadWebPage({.text = m_mail.web, .width = width, .find = find});
        }
        return blocks.empty() ? ToBlocks(m_mail.text) : std::move(blocks);
    }

    // They came along with the letter, or are in its text.
    std::shared_ptr<const Picture> FindPicture(std::string_view address) const
    {
        constexpr int kEnough = 1600;
        constexpr std::string_view kHere = "cid:";
        if (address.starts_with("data:"sv))
        {
            const size_t begin = address.find(";base64,"sv);
            return begin == address.npos ? nullptr : LoadPicture(FromBase64(address.substr(begin + 8)), kEnough);
        }
        address.remove_prefix(address.starts_with(kHere) ? kHere.size() : 0);
        const std::string_view file = address.substr(address.rfind('/') + 1); // 0 if there is none
        for (const Attachment& attachment : m_mail.attachments)
        {
            if (!attachment.content.empty() &&
                (attachment.address == address || (!file.empty() && ToUtf8(attachment.name) == file)))
            {
                return LoadPicture(attachment.content, kEnough);
            }
        }
        return nullptr;
    }

    void DrawCircle(PrintedPage& page, const Frame& frame, const std::wstring& name)
    {
        constexpr uint32_t kColors[] = {0xff4f6bed, 0xff038387, 0xff8764b8, 0xffca5010,
                                        0xff498205, 0xffc239b3, 0xff005b70, 0xffa4262c};
        uint32_t sum = 0;
        std::ranges::for_each(name, [&](wchar_t letter) { sum = sum * 31 + letter; });
        Outline circle;
        AddArc(circle, {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2}, frame.Width() / 2,
               frame.Height() / 2, 0, 2 * std::numbers::pi_v<float>, true);
        circle.Close();
        page.Fill(circle, {.color = kColors[sum % std::size(kColors)]}, frame);
        const LaidText letters(m_typesetter, OneBlock(MakeBlock(ToInitials(name), 13, 0xffffffff, true, Side::Middle)),
                               frame.Width());
        letters.Draw(page, frame, Side::Middle);
    }

    // The names of the files that came along, one beside the other. Returns where the next thing begins.
    float DrawAttachments(PrintedPage& page, float left, float right, float top)
    {
        constexpr float kHeight = 20;
        constexpr float kPadding = 8;
        constexpr float kGap = 6;
        constexpr int kMostRows = 3;
        const Letters letters = {.font = L"Segoe UI", .size = 9.5f, .color = kBlack};
        float x = left;
        int rows = 0;
        for (const Attachment& attachment : m_mail.attachments)
        {
            // Pictures in the text are seen there.
            const bool isInside = !attachment.address.empty() && m_mail.web.find(attachment.address) != m_mail.web.npos;
            if (attachment.name.empty() || isInside)
            {
                continue;
            }
            const std::wstring name = attachment.name.substr(0, 60);
            const float width = std::min(m_typesetter.WidthOf(name, letters) + 2 * kPadding, right - left);
            if (rows == 0 || x + width > right)
            {
                if (rows == kMostRows)
                {
                    break;
                }
                top += rows > 0 ? kHeight + kGap : 0;
                x = left;
                ++rows;
            }
            const Frame frame = {x, top, x + width, top + kHeight};
            page.Fill(frame, 0xfff0f2f5);
            LaidText(m_typesetter, OneBlock(MakeBlock(name, letters.size, kBlack, false, Side::Middle)), width)
                .Draw(page, frame, Side::Middle);
            x += width + kGap;
        }
        return rows > 0 ? top + kHeight + 12 : top;
    }

    const Mail& m_mail;
    Typesetter m_typesetter;
};

std::unique_ptr<PictureReader> Show(const Mail& mail)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                mail.subject.empty() && mail.sender.empty() && mail.text.empty() && mail.web.empty());
    return MailWriter(mail).Write();
}

} // namespace

bool IsMail(std::span<const uint8_t> beginning, const wchar_t* name) noexcept
try
{
    constexpr std::string_view kKnown[] = {"from",         "to",           "subject",      "date",
                                           "received",     "return-path",  "message-id",   "mime-version",
                                           "content-type", "delivered-to", "reply-to",     "x-mailer",
                                           "sender",       "x-received",   "thread-topic", "x-originating-ip"};
    std::string_view text = ToText(beginning);
    int known = 0;
    int all = 0;
    for (int line = 0; line < 60 && !text.empty(); ++line)
    {
        const std::string_view one = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(one.size() + 1, text.size()));
        if (line == 0 && one.starts_with("From "sv))
        {
            continue; // Mailboxes with many letters have such a line in front of each.
        }
        const bool goesOn = line > 0 && (one.starts_with(' ') || one.starts_with('\t'));
        const size_t colon = one.find(':');
        if (Trim(one).empty())
        {
            break;
        }
        if (goesOn)
        {
            continue;
        }
        const bool isHead =
            colon != one.npos && colon > 0 && colon < 60 &&
            std::ranges::all_of(
                one.substr(0, colon),
                [](unsigned char letter) { return isalnum(letter) != 0 || letter == '-' || letter == '_'; });
        const bool isEnd = text.empty(); // The last line can be cut off.
        if (!isHead && !isEnd)
        {
            return false;
        }
        known += isHead && std::ranges::find(kKnown, ToLower(one.substr(0, colon))) != std::end(kKnown) ? 1 : 0;
        all += isHead ? 1 : 0;
    }
    const std::wstring_view whole = name ? name : L"";
    const bool isNamed =
        whole.size() > 4 && CompareStringOrdinal(whole.data() + whole.size() - 4, 4, L".eml", 4, TRUE) == CSTR_EQUAL;
    return known >= 3 || (isNamed && all > 0);
}
catch (...)
{
    LOG_CAUGHT_EXCEPTION();
    return false;
}

std::unique_ptr<PictureReader> OpenMail(const std::vector<uint8_t>& file)
{
    std::string_view text = ToText(file);
    text.remove_prefix(text.starts_with("\xef\xbb\xbf"sv) ? 3 : 0);
    return Show(MailParser::Read(text));
}

bool IsOutlookItem(const StorageFile& storage) noexcept
{
    return storage.Has(L"__properties_version1.0");
}

std::unique_ptr<PictureReader> OpenOutlookItem(const StorageFile& storage)
{
    return Show(ReadOutlookItem(storage));
}

} // namespace lc
