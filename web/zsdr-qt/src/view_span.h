// SPDX-License-Identifier: GPL-3.0-or-later
// The part of the display shown, as fractions [start, end] of all bins, and its zoom and pan math from ViewAxis of
// axis.js of web/zsdr-web: a wheel step zooms by ZOOM_STEP about the point under the cursor, the span stays within
// [MIN_SPAN, 1] and the view within [0, 1]. No Quick here: unit tested.
#pragma once

struct ViewSpan
{
    static constexpr double ZOOM_STEP = 1.25;
    static constexpr double MIN_SPAN = 1.0 / 256;

    double start = 0;
    double end = 1;

    // The span limited to [MIN_SPAN, 1] and moved inside [0, 1].
    static ViewSpan clamped(double start, double end);

    double span() const { return end - start; }
    // The position at a fraction of the plot (0 left, 1 right) as a fraction of all bins.
    double dataFraction(double plot_fraction) const { return start + plot_fraction * span(); }
    // One wheel step in (or out) that keeps the data under plot_fraction at that place of the plot.
    ViewSpan zoomedAt(double plot_fraction, bool zoom_in) const;
    // The view of a drag that began with start_at_press, moved by delta_plot_fraction of the plot width to the right
    // (the data follow the pointer, as the span of this view is kept).
    ViewSpan draggedFrom(double start_at_press, double delta_plot_fraction) const;

    bool operator==(const ViewSpan &other) const { return start == other.start && end == other.end; }
};
