// SPDX-License-Identifier: GPL-3.0-or-later
// The column split of a spectrum strip: when more bins are visible than the strip has vertices, each pixel column
// keeps its smallest and its largest bin, in bin order, so a one-bin spike stays visible at any FFT size and zoom.
// No Quick here: unit tested.
#pragma once

#include <vector>

struct TracePoint
{
    double bin_position;   // in bins from the first bin of the trace: 0 is the left edge of bin 0
    float db;
};

// levels_db[first, last) cut into `columns` runs of nearly equal length (1 <= columns <= last - first); two points per
// column, the smaller bin of the pair first. The first and the last column sit at the edges of the range, the
// others at the middle of their run, so the strip reaches both edges of the plot.
std::vector<TracePoint> splitIntoColumns(const std::vector<float> &levels_db, int first, int last, int columns);
