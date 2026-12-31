#include "pch.h"

#include "office/format.h"

namespace lc
{

bool IsDark(uint32_t color) noexcept
{
    const uint32_t brightness = (color >> 16 & 255) * 3 + (color >> 8 & 255) * 6 + (color & 255);
    return color >> 24 != 0 && brightness < 10 * 96;
}

uint32_t MixInk(uint32_t ink, uint32_t paper, float share) noexcept
{
    const uint32_t below = paper != 0 ? paper : 0xffffffff;
    const uint32_t above = ink != 0 ? ink : 0xff000000;
    uint32_t color = 0xff000000;
    for (const int shift : {0, 8, 16})
    {
        const auto mixed =
            static_cast<float>(below >> shift & 255) * (1 - share) + static_cast<float>(above >> shift & 255) * share;
        color |= static_cast<uint32_t>(std::clamp(mixed, 0.0f, 255.0f) + 0.5f) << shift;
    }
    return color;
}

static std::wstring ToRoman(int number)
{
    constexpr std::pair<int, std::wstring_view> kDigits[] = {
        {1000, L"M"}, {900, L"CM"}, {500, L"D"}, {400, L"CD"}, {100, L"C"}, {90, L"XC"}, {50, L"L"},
        {40, L"XL"},  {10, L"X"},   {9, L"IX"},  {5, L"V"},    {4, L"IV"},  {1, L"I"},
    };
    std::wstring text;
    for (const auto& [value, digits] : kDigits)
    {
        constexpr size_t kLongest = 100;
        for (; number >= value && text.size() < kLongest; number -= value)
        {
            text += digits;
        }
    }
    return text;
}

std::wstring WriteListNumber(int number, Numbering numbering)
{
    switch (numbering)
    {
    case Numbering::None:
        return {};
    case Numbering::WithZero:
        return (number < 10 ? L"0" : L"") + std::to_wstring(number);
    case Numbering::UpperRoman:
        return ToRoman(number);
    case Numbering::LowerRoman:
    {
        std::wstring text = ToRoman(number);
        CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
        return text;
    }
    case Numbering::UpperLetter:
    case Numbering::LowerLetter:
        if (number > 0)
        {
            // After z comes aa, and then bb.
            constexpr int kMost = 20;
            const int first = numbering == Numbering::UpperLetter ? L'A' : L'a';
            const int count = std::min((number - 1) / 26, kMost) + 1;
            return std::wstring(static_cast<size_t>(count), static_cast<wchar_t>(first + (number - 1) % 26));
        }
        break;
    case Numbering::Decimal:
        break;
    }
    return std::to_wstring(number);
}

} // namespace lc
