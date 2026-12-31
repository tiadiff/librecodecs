#pragma once

// The outlines of shapes that have a name in all programs of Office, such as "roundRect".

#include "office/page.h"

#include <map>

namespace lc
{

// A part of an ellipse, from one angle over another one, clockwise. It is a new line, or goes on with the last one.
void AddArc(Outline& outline, D2D1_POINT_2F middle, float width, float height, float begin, float sweep, bool isNew);

// Angles are measured as they look, but in a circle that was stretched they are others.
float ToCircle(float angle, float width, float height) noexcept;

struct NamedOutline
{
    Outline outline;
    bool isOpen = false; // It is only a line.
    Frame text;          // where letters have space in it
};

// The numbers change it, and have names as well. Whatever has an unknown name is a rectangle.
NamedOutline MakeNamedOutline(std::string_view name, const Frame& frame,
                              const std::map<std::string_view, float>& numbers);

} // namespace lc
