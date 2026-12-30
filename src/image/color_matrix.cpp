#include "pch.h"

#include "image/color_matrix.h"

#include <cmath>

namespace lc
{

Vector Multiply(const Matrix& matrix, const Vector& vector) noexcept
{
    Vector result{};
    for (size_t row = 0; row < 3; ++row)
    {
        for (size_t i = 0; i < 3; ++i)
        {
            result[row] += matrix[3 * row + i] * vector[i];
        }
    }
    return result;
}

Matrix Multiply(const Matrix& left, const Matrix& right) noexcept
{
    Matrix result{};
    for (size_t i = 0; i < 9; ++i)
    {
        for (size_t k = 0; k < 3; ++k)
        {
            result[i] += left[i / 3 * 3 + k] * right[3 * k + i % 3];
        }
    }
    return result;
}

std::optional<Matrix> Invert(const Matrix& m) noexcept
{
    const Matrix cofactors = {
        m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
        m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
        m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3],
    };
    const double determinant = m[0] * cofactors[0] + m[1] * cofactors[3] + m[2] * cofactors[6];
    if (!(std::abs(determinant) > 1e-6))
    {
        return std::nullopt;
    }
    Matrix result = cofactors;
    for (double& element : result)
    {
        element /= determinant;
    }
    return result;
}

Matrix Diagonal(const Vector& elements) noexcept
{
    return {elements[0], 0, 0, 0, elements[1], 0, 0, 0, elements[2]};
}

Vector WhiteOf(Chromaticities chromaticities) noexcept
{
    const double x = chromaticities[6];
    const double y = chromaticities[7];
    return {x / y, 1, (1 - x - y) / y};
}

std::optional<Matrix> ToXyz(Chromaticities chromaticities) noexcept
{
    Matrix primaries{};
    for (size_t i = 0; i < 3; ++i)
    {
        const double x = chromaticities[2 * i];
        const double y = chromaticities[2 * i + 1];
        primaries[i] = x;
        primaries[3 + i] = y;
        primaries[6 + i] = 1 - x - y;
    }
    const auto inverse = Invert(primaries);
    if (!inverse || !(chromaticities[7] > 0))
    {
        return std::nullopt;
    }
    const Vector strengths = Multiply(*inverse, WhiteOf(chromaticities));
    for (size_t i = 0; i < 9; ++i)
    {
        primaries[i] *= strengths[i % 3];
    }
    return primaries;
}

Matrix AdaptWhite(const Vector& from, const Vector& to) noexcept
{
    constexpr Matrix kBradford = {0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296};
    static const Matrix inverse = Invert(kBradford).value_or(Matrix{});
    const Vector source = Multiply(kBradford, from);
    const Vector target = Multiply(kBradford, to);
    const Vector factors = {target[0] / source[0], target[1] / source[1], target[2] / source[2]};
    return Multiply(inverse, Multiply(Diagonal(factors), kBradford));
}

} // namespace lc
