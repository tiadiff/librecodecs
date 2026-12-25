#include "pch.h"

#include "source/language.h"

#include <map>

namespace lc
{
namespace
{

struct Language
{
    std::wstring_view code;
    const wchar_t* tag;
};

// The languages that have both, from https://www.loc.gov/standards/iso639-2/. Some have two codes with three letters:
// "ger" and "deu" are the same.
constexpr Language kLanguages[] = {
    // clang-format off
    {L"aar", L"aa"}, {L"abk", L"ab"}, {L"afr", L"af"}, {L"aka", L"ak"}, {L"alb", L"sq"}, {L"amh", L"am"},
    {L"ara", L"ar"}, {L"arg", L"an"}, {L"arm", L"hy"}, {L"asm", L"as"}, {L"ava", L"av"}, {L"ave", L"ae"},
    {L"aym", L"ay"}, {L"aze", L"az"}, {L"bak", L"ba"}, {L"bam", L"bm"}, {L"baq", L"eu"}, {L"bel", L"be"},
    {L"ben", L"bn"}, {L"bis", L"bi"}, {L"bod", L"bo"}, {L"bos", L"bs"}, {L"bre", L"br"}, {L"bul", L"bg"},
    {L"bur", L"my"}, {L"cat", L"ca"}, {L"ces", L"cs"}, {L"cha", L"ch"}, {L"che", L"ce"}, {L"chi", L"zh"},
    {L"chu", L"cu"}, {L"chv", L"cv"}, {L"cor", L"kw"}, {L"cos", L"co"}, {L"cre", L"cr"}, {L"cym", L"cy"},
    {L"cze", L"cs"}, {L"dan", L"da"}, {L"deu", L"de"}, {L"div", L"dv"}, {L"dut", L"nl"}, {L"dzo", L"dz"},
    {L"ell", L"el"}, {L"eng", L"en"}, {L"epo", L"eo"}, {L"est", L"et"}, {L"eus", L"eu"}, {L"ewe", L"ee"},
    {L"fao", L"fo"}, {L"fas", L"fa"}, {L"fij", L"fj"}, {L"fin", L"fi"}, {L"fra", L"fr"}, {L"fre", L"fr"},
    {L"fry", L"fy"}, {L"ful", L"ff"}, {L"geo", L"ka"}, {L"ger", L"de"}, {L"gla", L"gd"}, {L"gle", L"ga"},
    {L"glg", L"gl"}, {L"glv", L"gv"}, {L"gre", L"el"}, {L"grn", L"gn"}, {L"guj", L"gu"}, {L"hat", L"ht"},
    {L"hau", L"ha"}, {L"heb", L"he"}, {L"her", L"hz"}, {L"hin", L"hi"}, {L"hmo", L"ho"}, {L"hrv", L"hr"},
    {L"hun", L"hu"}, {L"hye", L"hy"}, {L"ibo", L"ig"}, {L"ice", L"is"}, {L"ido", L"io"}, {L"iii", L"ii"},
    {L"iku", L"iu"}, {L"ile", L"ie"}, {L"ina", L"ia"}, {L"ind", L"id"}, {L"ipk", L"ik"}, {L"isl", L"is"},
    {L"ita", L"it"}, {L"jav", L"jv"}, {L"jpn", L"ja"}, {L"kal", L"kl"}, {L"kan", L"kn"}, {L"kas", L"ks"},
    {L"kat", L"ka"}, {L"kau", L"kr"}, {L"kaz", L"kk"}, {L"khm", L"km"}, {L"kik", L"ki"}, {L"kin", L"rw"},
    {L"kir", L"ky"}, {L"kom", L"kv"}, {L"kon", L"kg"}, {L"kor", L"ko"}, {L"kua", L"kj"}, {L"kur", L"ku"},
    {L"lao", L"lo"}, {L"lat", L"la"}, {L"lav", L"lv"}, {L"lim", L"li"}, {L"lin", L"ln"}, {L"lit", L"lt"},
    {L"ltz", L"lb"}, {L"lub", L"lu"}, {L"lug", L"lg"}, {L"mac", L"mk"}, {L"mah", L"mh"}, {L"mal", L"ml"},
    {L"mao", L"mi"}, {L"mar", L"mr"}, {L"may", L"ms"}, {L"mkd", L"mk"}, {L"mlg", L"mg"}, {L"mlt", L"mt"},
    {L"mon", L"mn"}, {L"mri", L"mi"}, {L"msa", L"ms"}, {L"mya", L"my"}, {L"nau", L"na"}, {L"nav", L"nv"},
    {L"nbl", L"nr"}, {L"nde", L"nd"}, {L"ndo", L"ng"}, {L"nep", L"ne"}, {L"nld", L"nl"}, {L"nno", L"nn"},
    {L"nob", L"nb"}, {L"nor", L"no"}, {L"nya", L"ny"}, {L"oci", L"oc"}, {L"oji", L"oj"}, {L"ori", L"or"},
    {L"orm", L"om"}, {L"oss", L"os"}, {L"pan", L"pa"}, {L"per", L"fa"}, {L"pli", L"pi"}, {L"pol", L"pl"},
    {L"por", L"pt"}, {L"pus", L"ps"}, {L"que", L"qu"}, {L"roh", L"rm"}, {L"ron", L"ro"}, {L"rum", L"ro"},
    {L"run", L"rn"}, {L"rus", L"ru"}, {L"sag", L"sg"}, {L"san", L"sa"}, {L"sin", L"si"}, {L"slk", L"sk"},
    {L"slo", L"sk"}, {L"slv", L"sl"}, {L"sme", L"se"}, {L"smo", L"sm"}, {L"sna", L"sn"}, {L"snd", L"sd"},
    {L"som", L"so"}, {L"sot", L"st"}, {L"spa", L"es"}, {L"sqi", L"sq"}, {L"srd", L"sc"}, {L"srp", L"sr"},
    {L"ssw", L"ss"}, {L"sun", L"su"}, {L"swa", L"sw"}, {L"swe", L"sv"}, {L"tah", L"ty"}, {L"tam", L"ta"},
    {L"tat", L"tt"}, {L"tel", L"te"}, {L"tgk", L"tg"}, {L"tgl", L"tl"}, {L"tha", L"th"}, {L"tib", L"bo"},
    {L"tir", L"ti"}, {L"ton", L"to"}, {L"tsn", L"tn"}, {L"tso", L"ts"}, {L"tuk", L"tk"}, {L"tur", L"tr"},
    {L"twi", L"tw"}, {L"uig", L"ug"}, {L"ukr", L"uk"}, {L"urd", L"ur"}, {L"uzb", L"uz"}, {L"ven", L"ve"},
    {L"vie", L"vi"}, {L"vol", L"vo"}, {L"wel", L"cy"}, {L"wln", L"wa"}, {L"wol", L"wo"}, {L"xho", L"xh"},
    {L"yid", L"yi"}, {L"yor", L"yo"}, {L"zha", L"za"}, {L"zho", L"zh"}, {L"zul", L"zu"},
    // clang-format on
};

std::wstring NameOfLanguage(const std::wstring& language)
{
    std::array<wchar_t, 128> name{};
    if (language.empty() || GetLocaleInfoEx(language.c_str(), LOCALE_SLOCALIZEDLANGUAGENAME, name.data(),
                                            static_cast<int>(name.size())) == 0)
    {
        return language;
    }
    // Windows says "unknown language" and repeats what it was asked.
    const bool isUnknown = std::wstring_view(name.data()).ends_with(L'(' + language + L')');
    return isUnknown ? language : name.data();
}

std::wstring NameOf(const TrackInfo& track)
{
    if (!track.title.empty())
    {
        return track.title;
    }
    const std::wstring language = NameOfLanguage(track.language);
    return track.note.empty() ? language : language.empty() ? track.note : language + L" (" + track.note + L')';
}

// Calls a function with the place of every name that is there several times.
template <typename Function>
void ForEachEqual(std::vector<std::wstring>& names, Function function)
{
    std::map<std::wstring, int> counts;
    for (const std::wstring& name : names)
    {
        ++counts[name];
    }
    for (size_t i = 0; i < names.size(); ++i)
    {
        if (!names[i].empty() && counts[names[i]] > 1)
        {
            function(i);
        }
    }
}

} // namespace

std::wstring LanguageTag(std::wstring_view code)
{
    std::wstring result(code);
    if (code.size() == 3)
    {
        std::ranges::transform(result, result.begin(), towlower); // some stations use capitals
    }
    if (result == L"und")
    {
        return {};
    }
    const auto language = std::ranges::lower_bound(kLanguages, std::wstring_view(result), {}, &Language::code);
    return language != std::end(kLanguages) && language->code == result ? language->tag : result;
}

std::vector<std::wstring> PreferredLanguages()
{
    std::vector<std::wstring> languages;
    ULONG count = 0;
    ULONG length = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length))
    {
        return languages;
    }
    std::wstring names(length, L'\0'); // each of them ends with a zero, and the last one with two
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &length))
    {
        return languages;
    }
    for (const wchar_t* name = names.c_str(); *name != 0; name += wcslen(name) + 1)
    {
        languages.emplace_back(name, wcscspn(name, L"-")); // without the country
    }
    return languages;
}

std::vector<std::wstring> NamesOf(std::span<const TrackInfo> tracks)
{
    std::vector<std::wstring> names;
    std::ranges::transform(tracks, std::back_inserter(names), NameOf);

    // Many films have the same title for the sound in every language, such as "Surround".
    ForEachEqual(names, [&](size_t i) {
        const std::wstring language = tracks[i].title.empty() ? std::wstring() : NameOfLanguage(tracks[i].language);
        names[i] += language.empty() ? L"" : L" (" + language + L')';
    });
    // And many do not tell at all how those in the same language are different.
    std::map<std::wstring, int> numbers;
    ForEachEqual(names, [&](size_t i) {
        const int number = ++numbers[names[i]];
        names[i] += L' ' + std::to_wstring(number);
    });
    return names;
}

} // namespace lc
