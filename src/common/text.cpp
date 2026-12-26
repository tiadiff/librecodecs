#include "pch.h"

#include "common/text.h"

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

} // namespace lc
