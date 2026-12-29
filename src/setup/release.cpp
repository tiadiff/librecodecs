#include "pch.h"

#include "setup/release.h"

namespace lc
{
namespace
{

std::optional<uint32_t> ReadNumber(std::wstring_view text)
{
    constexpr size_t kMostDigits = 6;
    if (text.empty() || text.size() > kMostDigits ||
        !std::ranges::all_of(text, [](wchar_t character) { return character >= L'0' && character <= L'9'; }))
    {
        return std::nullopt;
    }
    uint32_t number = 0;
    for (const wchar_t digit : text)
    {
        number = number * 10 + (digit - L'0');
    }
    return number;
}

std::optional<uint8_t> ReadHexDigit(char character) noexcept
{
    constexpr std::string_view kDigits = "0123456789abcdef";
    const char lowerCase = character >= 'A' && character <= 'F' ? static_cast<char>(character - 'A' + 'a') : character;
    const size_t value = kDigits.find(lowerCase);
    return value != std::string_view::npos ? std::optional(static_cast<uint8_t>(value)) : std::nullopt;
}

} // namespace

std::optional<Version> ParseVersion(std::wstring_view text)
{
    const size_t hyphen = text.find(L'-');
    Version version{.isStable = hyphen == std::wstring_view::npos};
    std::wstring_view rest = text.substr(0, hyphen);
    for (size_t i = 0; i < version.numbers.size(); ++i)
    {
        const bool isLast = i + 1 == version.numbers.size();
        const size_t dot = isLast ? rest.size() : rest.find(L'.');
        const auto number = dot != std::wstring_view::npos ? ReadNumber(rest.substr(0, dot)) : std::nullopt;
        if (!number)
        {
            return std::nullopt;
        }
        version.numbers[i] = *number;
        rest.remove_prefix(std::min(dot + 1, rest.size()));
    }
    return version;
}

std::optional<Release> ReadReleaseAddress(std::wstring_view address)
{
    constexpr std::wstring_view kPage = L"/releases/tag/v";
    const size_t page = address.rfind(kPage);
    if (page == std::wstring_view::npos)
    {
        return std::nullopt;
    }
    const std::wstring version(address.substr(page + kPage.size()));
    // It becomes a part of other addresses, and of the names of files.
    const bool isClean = std::ranges::all_of(version, [](wchar_t character) {
        return (character >= L'0' && character <= L'9') || (character >= L'a' && character <= L'z') ||
               character == L'.' || character == L'-';
    });
    if (!isClean || !ParseVersion(version))
    {
        return std::nullopt;
    }
    return Release{version, std::wstring(address.substr(0, page)) + L"/releases/download/v" + version + L"/"};
}

std::wstring ArchiveName(std::wstring_view version)
{
    return L"HEVC-HEIC-and-More-LibreCodec-" + std::wstring(version) + L".zip";
}

std::optional<Checksum> FindChecksum(std::string_view list, std::string_view file)
{
    // On every line there are the checksum, a space, another one or an asterisk, and the name.
    constexpr size_t kDigits = 2 * std::tuple_size_v<Checksum>;
    while (!list.empty())
    {
        const size_t end = list.find('\n');
        std::string_view line = list.substr(0, end);
        list.remove_prefix(end != std::string_view::npos ? end + 1 : list.size());
        if (line.ends_with('\r'))
        {
            line.remove_suffix(1);
        }
        if (line.size() != kDigits + 2 + file.size() || !line.ends_with(file) || line[kDigits] != ' ')
        {
            continue;
        }
        Checksum checksum{};
        for (size_t i = 0; i < checksum.size(); ++i)
        {
            const auto high = ReadHexDigit(line[2 * i]);
            const auto low = ReadHexDigit(line[2 * i + 1]);
            if (!high || !low)
            {
                return std::nullopt;
            }
            checksum[i] = static_cast<uint8_t>(*high << 4 | *low);
        }
        return checksum;
    }
    return std::nullopt;
}

} // namespace lc
