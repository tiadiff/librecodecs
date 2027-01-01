#pragma once

// What boards and circuits of EAGLE have in common: how it writes where something is.

#include "common/xml.h"
#include "electronics/plan.h"

namespace lc
{

// Written like R90, or MR270 if it is mirrored
struct EagleRotation
{
    double angle = 0;
    bool isMirrored = false;
};
EagleRotation RotationOfEagle(const Xml& item) noexcept;

double NumberOfEagle(const Xml& item, std::string_view attribute, double usual = 0) noexcept;
// There, y goes up.
PlanPlace PlaceOfEagle(const Xml& item, std::string_view x = "x", std::string_view y = "y") noexcept;

// From one place to another, straight or over a part of a circle
PlanPlaces MakeEagleWire(const Xml& wire);
PlanPlaces MakeEagleRectangle(const Xml& rectangle);
PlanPlaces ReadEaglePolygon(const Xml& polygon);
// One that belongs to a part is turned together with it.
PlanLabel MakeEagleLabel(const Xml& item, std::wstring text, const PlanTurn& turn, const EagleRotation& rotation);

} // namespace lc
