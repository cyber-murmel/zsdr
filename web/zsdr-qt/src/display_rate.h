// SPDX-License-Identifier: GPL-3.0-or-later
// The refresh rate of the display from the probes of requestAnimationFrame gaps. A busy main loop only makes a probe
// read low, so the best of the last PROBES_KEPT probes counts; a display that really got slower (Energy Saver, a
// window moved to a slower monitor) is followed once the old probes have gone out of the memory. The probe runs on
// the thread that draws, so a probe taken while the loop was busy reads low because the loop is slow, not because the
// display is: it counts only when it is no lower than what is known, else a real overload would lower the frame
// limit by itself and switch the warning off. Busy is judged against the known rate (the probe itself is slowed), and
// while no rate is known a busy probe is not taken at all: the rate stays unknown until a probe of an idle loop,
// instead of an overloaded start locking in a low one. Known cost: Energy Saver switched on while the loop is busy
// keeps the old rate. No Quick here: unit tested.
#pragma once

#include <algorithm>
#include <cmath>
#include <deque>

class DisplayRate
{
public:
    static constexpr int PROBES_KEPT = 3;

    // Remember a probe, in Hz, with the mean draw time and the mean timer lateness of the main loop around it, in ms;
    // a probe that is not positive is none. The loop is busy when the larger of the two takes more than half of a
    // frame interval: the draw is only a part of the work between two frames, and a timer that waits that long shows
    // the rest (row copies, messages, GC), while its maximum is a single spike and says nothing about the mean.
    void note(double probe_hz, double draw_ms, double late_ms)
    {
        if (!(probe_hz > 0))
            return;
        const double judged_hz = hz() > 0 ? hz() : probe_hz;
        const bool loop_was_busy = std::max(draw_ms, late_ms) * 2 * judged_hz > 1000.0;
        if (loop_was_busy && (hz() == 0 || std::round(probe_hz) < hz()))
            return;
        m_probes_hz.push_back(std::round(probe_hz));
        if (int(m_probes_hz.size()) > PROBES_KEPT)
            m_probes_hz.pop_front();
    }

    // The rate in Hz, 0 before the first probe.
    double hz() const
    {
        return m_probes_hz.empty() ? 0.0 : *std::max_element(m_probes_hz.begin(), m_probes_hz.end());
    }

private:
    std::deque<double> m_probes_hz;
};
