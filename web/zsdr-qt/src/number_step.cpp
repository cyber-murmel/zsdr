// SPDX-License-Identifier: GPL-3.0-or-later
#include "number_step.h"

#include <algorithm>
#include <cmath>

namespace {

// How far from a grid point (in steps) a value still counts as on it: the error of typing 2437.001 as a double.
constexpr double ON_GRID_TOLERANCE = 1e-9;

}   // namespace

namespace NumberStep {

double stepped(double value, int direction, double step, double low, double high)
{
    const double units = (std::isfinite(value) ? value : 0) / step;
    const double nearest = std::round(units);
    const bool on_grid = std::abs(units - nearest) < ON_GRID_TOLERANCE;
    const bool up = direction > 0;
    const double target = on_grid ? nearest + (up ? 1 : -1) : (up ? std::ceil(units) : std::floor(units));
    return std::clamp(target * step, low, high);
}

}   // namespace NumberStep
