// SPDX-License-Identifier: GPL-3.0-or-later
#include "trace_columns.h"

#include <algorithm>
#include <cstdint>

std::vector<TracePoint> splitIntoColumns(const std::vector<float> &levels_db, int first, int last, int columns)
{
    std::vector<TracePoint> points;
    points.reserve(2 * size_t(columns));
    for (int column = 0; column < columns; column++) {
        const int from = first + int(int64_t(last - first) * column / columns);
        const int end = first + int(int64_t(last - first) * (column + 1) / columns);
        const auto [low, high] = std::minmax_element(levels_db.begin() + from, levels_db.begin() + end);
        const double position = column == 0 ? from : column == columns - 1 ? end : (from + end) / 2.0;
        const bool low_first = low < high;
        points.push_back({position, low_first ? *low : *high});
        points.push_back({position, low_first ? *high : *low});
    }
    return points;
}
