#pragma once

// Numbers in files that may be damaged

#include <cstring>

#include <wincodec.h>

namespace lc
{

using Bytes = std::span<const uint8_t>;

inline void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

template <typename Number>
Number At(Bytes data, size_t place)
{
    Number number{};
    Require(place <= data.size() && sizeof(number) <= data.size() - place);
    memcpy(&number, &data[place], sizeof(number));
    return number;
}

// 0 if it is not there. Newer versions write longer records.
template <typename Number>
Number AtOrZero(Bytes data, size_t place) noexcept
{
    Number number{};
    if (place <= data.size() && sizeof(number) <= data.size() - place)
    {
        memcpy(&number, &data[place], sizeof(number));
    }
    return number;
}

} // namespace lc
