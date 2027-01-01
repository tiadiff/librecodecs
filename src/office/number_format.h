#pragma once

// Writes numbers as tables show them: with a currency, as a share, or as a date.

#include <string>
#include <string_view>

namespace lc
{

struct NumberSigns // of a country
{
    std::wstring point = L".";
    std::wstring thousands = L",";
    std::wstring date = L"M/d/yyyy"; // the usual one

    static NumberSigns OfUser();
};

struct WrittenNumber
{
    std::wstring text;
    uint32_t color = 0; // if the format has one
};

// The formats that every program knows by a number. Empty if there is none.
std::string_view UsualNumberFormat(int number) noexcept;

// The format is written like "#,##0.00;[Red]-#,##0.00". Dates are counted from the beginning of 1900 or 1904.
WrittenNumber WriteNumber(double number, std::string_view format, const NumberSigns& signs, bool isFrom1904 = false);

// A number without a format, with not more than so many digits
std::wstring WriteGeneral(double number, int digits, const NumberSigns& signs);

} // namespace lc
