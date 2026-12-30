#pragma once

// Floating-point numbers with 16 bits, which renderers, painting programs and graphics cards use.

#include <bit>
#include <cstdint>

namespace lc
{

inline float HalfToFloat(uint16_t half) noexcept
{
    const uint32_t sign = (half & 0x8000u) << 16;
    const uint32_t rest = half & 0x7fffu;
    if (rest < 0x0400u) // too small for the usual form
    {
        const float value = static_cast<float>(rest) / (1 << 24);
        return sign ? -value : value;
    }
    const uint32_t exponent = rest < 0x7c00u ? 0x38000000u : 0x70000000u; // the last one stands for infinity
    return std::bit_cast<float>(sign | ((rest << 13) + exponent));
}

} // namespace lc
