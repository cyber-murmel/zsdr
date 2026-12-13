// SPDX-License-Identifier: GPL-3.0-or-later
#include "number_step.h"

#include <algorithm>
#include <cmath>

namespace {

// How far from a grid point (in steps) a value still counts as on it: the error of typing 2437.001 as a double.
constexpr double ON_GRID_TOLERANCE = 1e-6;   // far above the error of a value near 6000 MHz in steps of 0.001
constexpr double WHOLE_TOLERANCE = 1e-9;

// whole_steps steps of `step`. A step below 1 is the inverse of a whole number (0.001 is 1/1000): dividing by it gives
// the double nearest to the decimal value (2437.002), where multiplying by 0.001 can end in 2437.0020000000004.
double valueOfSteps(double whole_steps, double step)
{
    const double per_unit = std::round(1 / step);
    const bool inverse_is_whole = per_unit >= 1 && std::abs(1 / step - per_unit) < WHOLE_TOLERANCE * per_unit;
    return inverse_is_whole ? whole_steps / per_unit : whole_steps * step;
}

}   // namespace

namespace NumberStep {

double stepped(double value, int direction, double step, double low, double high)
{
    const double units = (std::isfinite(value) ? value : 0) / step;
    const double nearest = std::round(units);
    const bool on_grid = std::abs(units - nearest) < ON_GRID_TOLERANCE;
    const bool up = direction > 0;
    const double target = on_grid ? nearest + (up ? 1 : -1) : (up ? std::ceil(units) : std::floor(units));
    return std::clamp(valueOfSteps(target, step), low, high);
}

}   // namespace NumberStep
