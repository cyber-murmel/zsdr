// SPDX-License-Identifier: GPL-3.0-or-later
// The step of a number box (ArrowUp, ArrowDown, wheel) as the type=number input of the JS page does it: from the value
// shown (nothing shown counts as 0) one step up or down, snapped to the grid of the step, held within [low, high].
// No Quick here: unit tested.
#pragma once

namespace NumberStep {

constexpr double FREQ_STEP_MHZ = 0.001;
constexpr double DB_STEP_DB = 5;

// The next grid point above `value` (direction > 0) or below it (direction <= 0); a value on the grid moves by one
// step. A value that is not a finite number steps from 0. low must not be above high.
double stepped(double value, int direction, double step, double low, double high);

}   // namespace NumberStep
