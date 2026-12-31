#include "pch.h"

#include "common/encoded_text.h"
#include "common/text.h"

namespace lc
{

UINT CodePageOf(std::string_view name)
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
    std::string wanted(name);
    std::erase_if(wanted, [](char letter) { return letter == ' ' || letter == '"'; });
    std::ranges::transform(wanted, wanted.begin(),
                           [](unsigned char letter) { return static_cast<char>(tolower(letter)); });
    const auto found = std::ranges::find(kPages, wanted, &std::pair<std::string_view, UINT>::first);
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

// Of the two digits at this place. Less than 0 if they are none.
static int ByteAt(std::string_view text, size_t place) noexcept
{
    const auto digitAt = [&](size_t index) {
        const char letter = index < text.size() ? text[index] : ' ';
        return letter >= '0' && letter <= '9'   ? letter - '0'
               : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10
               : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
                                                : -1;
    };
    const int high = digitAt(place);
    const int low = digitAt(place + 1);
    return high >= 0 && low >= 0 ? high * 16 + low : -1;
}

std::string FromQuotedPrintable(std::string_view text, bool isWord)
{
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '=')
        {
            result += isWord && text[i] == '_' ? ' ' : text[i];
            continue;
        }
        if (const int byte = ByteAt(text, i + 1); byte >= 0)
        {
            result += static_cast<char>(byte);
            i += 2;
        }
        else
        {
            i = std::min(text.find('\n', i), text.size() - 1);
        }
    }
    return result;
}

std::string FromPercent(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        const int byte = text[i] == '%' ? ByteAt(text, i + 1) : -1;
        result += byte >= 0 ? static_cast<char>(byte) : text[i];
        i += byte >= 0 ? 2 : 0;
    }
    return result;
}

} // namespace lc
