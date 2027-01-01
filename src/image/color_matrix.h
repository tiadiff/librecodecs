#pragma once

// The arithmetic of colours. Red, green and blue mean something else for every camera and every screen. X, Y and Z are
// the same for all: they stand for what the eye sees.

#include <array>
#include <optional>
#include <span>

namespace lc
{

using Matrix = std::array<double, 9>; // row by row
using Vector = std::array<double, 3>;

Vector Multiply(const Matrix& matrix, const Vector& vector) noexcept;
Matrix Multiply(const Matrix& left, const Matrix& right) noexcept;
// Nothing when there is no way back.
std::optional<Matrix> Invert(const Matrix& matrix) noexcept;
Matrix Diagonal(const Vector& elements) noexcept;

// Where the red, green, blue and white of a screen are in the diagram of all colours: x and y of each.
using Chromaticities = std::span<const double, 8>;
inline constexpr std::array<double, 8> kScreenColors = {0.64, 0.33, 0.30, 0.60, 0.15, 0.06, 0.3127, 0.3290};

Vector WhiteOf(Chromaticities chromaticities) noexcept;
// From red, green and blue to X, Y and Z. Nothing when the numbers make no sense.
std::optional<Matrix> ToXyz(Chromaticities chromaticities) noexcept;

// The eye gets used to the white of a scene. This turns the colours under one light into those under another.
Matrix AdaptWhite(const Vector& from, const Vector& to) noexcept;

} // namespace lc
