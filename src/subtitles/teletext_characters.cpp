#include "pch.h"

#include "subtitles/teletext_characters.h"

namespace lc
{
namespace
{

enum class Script : uint8_t
{
    Unknown,
    Latin,
    Serbian,
    Russian,
    Ukrainian,
    Greek,
};

struct Alphabet
{
    Script script = Script::Unknown;
    const wchar_t* national = nullptr;
};

// The countries of Western Europe have the same letters, except in these places.
constexpr std::string_view kNationalPlaces = "#$@[\\]^_`{|}~";

constexpr Alphabet kCzech{Script::Latin, L"#ůčťžýířéáěúš"};
constexpr Alphabet kEnglish{Script::Latin, L"£$@←½→↑#—¼‖¾÷"};
constexpr Alphabet kEstonian{Script::Latin, L"#õŠÄÖŽÜÕšäöžü"};
constexpr Alphabet kFrench{Script::Latin, L"éïàëêùî#èâôûç"};
constexpr Alphabet kGerman{Script::Latin, L"#$§ÄÖÜ^_°äöüß"};
constexpr Alphabet kItalian{Script::Latin, L"£$é°ç→↑#ùàòèì"};
constexpr Alphabet kLettish{Script::Latin, L"#$ŠėęŽčūšąųžį"};   // and Lithuanian
constexpr Alphabet kNorwegian{Script::Latin, L"#¤ÉÆØÅÜ_éæøåü"}; // and Danish, see below
constexpr Alphabet kPolish{Script::Latin, L"#ńąŻŚŁćóężśłź"};
constexpr Alphabet kPortuguese{Script::Latin, L"ç$¡áéíóú¿üñèà"}; // and Spanish
constexpr Alphabet kRumanian{Script::Latin, L"#¤ȚÂȘĂÎıțâșăî"};
constexpr Alphabet kSlovenian{Script::Latin, L"#ËČĆŽĐŠëčćžđš"}; // and Croatian
constexpr Alphabet kSwedish{Script::Latin, L"#¤ÉÄÖÅÜ_éäöåü"};   // and Finnish and Hungarian
constexpr Alphabet kTurkish{Script::Latin, L"₺ğİŞÖÇÜĞışöçü"};
constexpr Alphabet kLatin{Script::Latin}; // without letters that belong to a country
constexpr Alphabet kReserved{};

constexpr Alphabet kAlphabets[] = {
    // clang-format off
    kEnglish, kGerman, kSwedish, kItalian, kFrench, kPortuguese, kCzech, kLatin,
    kPolish, kGerman, kSwedish, kItalian, kFrench, kReserved, kCzech, kReserved,
    kEnglish, kGerman, kSwedish, kItalian, kFrench, kPortuguese, kTurkish, kReserved,
    kReserved, kReserved, kReserved, kReserved, kReserved, kSlovenian, kReserved, kRumanian,
    {Script::Serbian}, kGerman, kEstonian, kLettish, {Script::Russian}, {Script::Ukrainian}, kCzech, kReserved,
    // This one does not exist. Stations in Norway and Denmark use the Swedish letters for their own.
    kEnglish, kGerman, kNorwegian, kItalian, kFrench, kPortuguese, kCzech, kReserved,
    kReserved, kReserved, kReserved, kReserved, kReserved, kReserved, kTurkish, {Script::Greek},
    // clang-format on
};
constexpr int kAlphabetsOfRegion = 8;

constexpr int kArabic[] = {71, 87};
constexpr int kHebrew = 85;

// From 0x40 on
constexpr std::wstring_view kSerbianLetters = L"ЧАБЦДЕФГХИЈКЛМНОПЌРСТУВЃЉЊЗЋЖЂШЏчабцдефгхијклмнопќрстувѓљњзћжђш";
constexpr std::wstring_view kRussianLetters = L"ЮАБЦДЕФГХИЙКЛМНОПЯРСТУЖВЬЪЗШЭЩЧЫюабцдефгхийклмнопярстужвьъзшэщч";
constexpr std::wstring_view kUkrainianLetters = L"ЮАБЦДЕФГХИЙКЛМНОПЯРСТУЖВЬІЗШЄЩЧЇюабцдефгхийклмнопярстужвьізшєщч";
constexpr std::wstring_view kGreekLetters = L"ΐΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡ΄ΣΤΥΦΧΨΩΪΫάέήίΰαβγδεζηθικλμνξοπρςστυφχψωϊϋόύώ";

// From 0x20 on
constexpr std::wstring_view kLatinSpecials = L" ¡¢£$¥#§¤‘“«←↑→↓°±²³×µ¶·÷’”»¼½¾¿ `´ˆ˜¯˘˙¨.˚¸_˝˛ˇ"
                                             L"―¹®©™♪€‰α   ⅛⅜⅝⅞ΩÆĐªĦ ĲĿŁØŒºÞŦŊŉĸæđðħıĳŀłøœßþŧŋ■";
constexpr std::wstring_view kCyrillicSpecials = L" ¡¢£$¥ § ‘“«←↑→↓°±²³×µ¶·÷’”»¼½¾¿ `´ˆ˜¯˘˙¨.˚¸_˝˛ˇ"
                                                L"―¹®©™♪€‰αŁłß⅛⅜⅝⅞DEFGIJKLNQRSUVWZdefgijklnqrsuvwz";
constexpr std::wstring_view kGreekSpecials = L" ab£ehi§:‘“k←↑→↓°±²³xmnp÷’”t¼½¾x `´ˆ˜¯˘˙¨.˚¸_˝˛ˇ"
                                             L"?¹®©™♪€‰αΊΎΏ⅛⅜⅝⅞CDFGJLQRSUVWYZΆΉcdfgjlqrsuvwyzΈ■";

static_assert(kSerbianLetters.size() == 63 && kRussianLetters.size() == 63);
static_assert(kUkrainianLetters.size() == 63 && kGreekLetters.size() == 63);
static_assert(kLatinSpecials.size() == 96 && kCyrillicSpecials.size() == 96 && kGreekSpecials.size() == 96);

// Those that are written above, below or through a letter. The first is none.
constexpr wchar_t kAccents[] = {0,      0x0300, 0x0301, 0x0302, 0x0303, 0x0304, 0x0306, 0x0307,
                                0x0308, 0x0323, 0x030a, 0x0327, 0x0332, 0x030b, 0x0328, 0x030c};

// Some stations do not say which region they mean, and choose an alphabet that is reserved in the one of their
// language.
Alphabet Find(int alphabet) noexcept
{
    if (std::ranges::find(kArabic, alphabet) != std::end(kArabic) || alphabet == kHebrew || alphabet < 0)
    {
        return kReserved;
    }
    const bool isListed = alphabet < static_cast<int>(std::size(kAlphabets));
    const Alphabet found = isListed ? kAlphabets[alphabet] : kReserved;
    return found.script != Script::Unknown ? found : kAlphabets[alphabet % kAlphabetsOfRegion];
}

// Without the letters that belong to a single country.
wchar_t CommonCharacter(Script script, uint8_t code) noexcept
{
    constexpr uint8_t kFirstLetter = 0x40;
    constexpr uint8_t kSquare = 0x7f;
    if (code == kSquare)
    {
        return L'■';
    }
    const auto letter = [&](std::wstring_view letters) { return letters[code - kFirstLetter]; };
    switch (script)
    {
    case Script::Latin:
        return code == '$' ? L'¤' : code == '|' ? L'¦' : code;
    case Script::Serbian:
        return code >= kFirstLetter ? letter(kSerbianLetters) : code;
    case Script::Russian:
        return code >= kFirstLetter ? letter(kRussianLetters) : code == '&' ? L'ы' : code;
    case Script::Ukrainian:
        return code >= kFirstLetter ? letter(kUkrainianLetters) : code == '&' ? L'ї' : code;
    case Script::Greek:
        return code >= kFirstLetter ? letter(kGreekLetters) : code == '<' ? L'«' : code == '>' ? L'»' : code;
    default:
        return L' ';
    }
}

bool IsPrintable(uint8_t code) noexcept
{
    return code >= 0x20 && code < 0x80;
}

} // namespace

int FirstAlphabet(std::wstring_view language) noexcept
{
    struct Region
    {
        int number;
        std::array<const wchar_t*, 11> languages;
    };
    // There are more codes for some languages than one.
    constexpr Region kRegions[] = {
        {1, {L"pol"}},
        {2, {L"tur"}},
        {3, {L"hrv", L"scr", L"slv", L"srp", L"scc", L"bos", L"ron", L"rum"}},
        {4, {L"bul", L"rus", L"ukr", L"bel", L"mkd", L"mac", L"est", L"lav", L"lit"}},
        {5, {L"nor", L"nob", L"nno", L"dan"}},
        {6, {L"ell", L"gre"}},
        {8, {L"ara"}},
        {10, {L"heb"}},
    };
    for (const Region& region : kRegions)
    {
        const auto isIt = [&](const wchar_t* code) {
            return code && language.size() == wcslen(code) && _wcsnicmp(language.data(), code, language.size()) == 0;
        };
        if (std::ranges::any_of(region.languages, isIt))
        {
            return region.number * kAlphabetsOfRegion;
        }
    }
    return 0;
}

bool IsKnownAlphabet(int alphabet) noexcept
{
    return Find(alphabet).script != Script::Unknown;
}

wchar_t PageCharacter(int alphabet, uint8_t code) noexcept
{
    if (!IsPrintable(code))
    {
        return L' ';
    }
    const Alphabet found = Find(alphabet);
    const size_t place = kNationalPlaces.find(static_cast<char>(code));
    return found.national && place != std::string_view::npos ? found.national[place]
                                                             : CommonCharacter(found.script, code);
}

std::wstring AccentedCharacter(int alphabet, uint8_t code, int accent)
{
    if (!IsPrintable(code) || accent < 0 || accent >= static_cast<int>(std::size(kAccents)))
    {
        return L" ";
    }
    if (accent == 0)
    {
        return std::wstring(1, code == '*' ? L'@' : CommonCharacter(Find(alphabet).script, code));
    }
    const wchar_t parts[] = {CommonCharacter(Find(alphabet).script, code), kAccents[accent]};
    std::array<wchar_t, 4> whole{};
    const int length = FoldStringW(MAP_PRECOMPOSED, parts, static_cast<int>(std::size(parts)), whole.data(),
                                   static_cast<int>(whole.size()));
    return length > 0 ? std::wstring(whole.data(), length) : std::wstring(parts, 1);
}

wchar_t SpecialCharacter(int alphabet, uint8_t code) noexcept
{
    if (!IsPrintable(code))
    {
        return L' ';
    }
    switch (Find(alphabet).script)
    {
    case Script::Serbian:
    case Script::Russian:
    case Script::Ukrainian:
        return kCyrillicSpecials[code - 0x20];
    case Script::Greek:
        return kGreekSpecials[code - 0x20];
    default:
        return kLatinSpecials[code - 0x20];
    }
}

} // namespace lc
