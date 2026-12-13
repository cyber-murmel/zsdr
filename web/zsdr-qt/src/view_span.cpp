// SPDX-License-Identifier: GPL-3.0-or-later
#include "view_span.h"

#include <algorithm>

ViewSpan ViewSpan::clamped(double start, double end)
{
    const double span = std::clamp(end - start, MIN_SPAN, 1.0);
    const double clamped_start = std::clamp(start, 0.0, 1 - span);
    return {clamped_start, clamped_start + span};
}

ViewSpan ViewSpan::zoomedAt(double plot_fraction, bool zoom_in) const
{
    const double anchor = dataFraction(plot_fraction);
    const double new_span = span() * (zoom_in ? 1 / ZOOM_STEP : ZOOM_STEP);
    return clamped(anchor - plot_fraction * new_span, anchor + (1 - plot_fraction) * new_span);
}

ViewSpan ViewSpan::draggedFrom(double start_at_press, double delta_plot_fraction) const
{
    const double new_start = start_at_press - delta_plot_fraction * span();
    return clamped(new_start, new_start + span());
}
