#include "pch.h"

#include "common/text.h"

#include <algorithm>

namespace lc
{

std::wstring ToWide(const char* text)
{
    if (!text || !*text)
    {
        return {};
    }
    const UINT codePage =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0) > 0 ? CP_UTF8 : CP_ACP;
    const int length = MultiByteToWideChar(codePage, 0, text, -1, nullptr, 0);
    if (length <= 1)
    {
        return {};
    }
    std::wstring result(static_cast<size_t>(length) - 1, L'\0');
    MultiByteToWideChar(codePage, 0, text, -1, result.data(), length);
    return result;
}

std::string ToUtf8(std::wstring_view text)
{
    const int length = static_cast<int>(text.size());
    std::string result(3 * text.size(), '\0');
    result.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(),
                                                          static_cast<int>(result.size()), nullptr, nullptr)));
    return result;
}

bool LooksLikeText(std::span<const uint8_t> data) noexcept
{
    constexpr std::string_view kBetween = "\t\n\f\r\x1a";
    return std::ranges::all_of(
        data, [](uint8_t byte) { return byte >= ' ' || kBetween.find(static_cast<char>(byte)) != kBetween.npos; });
}

} // namespace lc
