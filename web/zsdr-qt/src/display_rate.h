// SPDX-License-Identifier: GPL-3.0-or-later
// The refresh rate of the display from the probes of requestAnimationFrame gaps. A busy main loop only makes a probe
// read low, so the best of the last PROBES_KEPT probes counts; a display that really got slower (Energy Saver, a
// window moved to a slower monitor) is followed once the old probes have gone out of the memory. The probe runs on
// the thread that draws, so a probe taken while the loop was busy reads low because the loop is slow, not because the
// display is: it counts only when it is no lower than what is known, else a real overload would lower the frame
// limit by itself and switch the warning off. Busy is judged against the known rate (the probe itself is slowed):
// the work of one frame (the busy share of the load window per probed frame) takes more than half of a frame of the
// known rate. While no rate is known a busy probe is not taken at all: the rate stays unknown (the warning assumes
// 60 Hz) until a probe of an idle loop, instead of an overloaded start locking in a low rate.
// Known limits: Energy Saver switched on while the loop is busy keeps the old rate. A known high rate is not
// lowered while the loop is busy, and a window that moves to a slower monitor reads busy for the same reason while
// the page cannot draw at the old rate: reset() on a screen change (the owner connects QWindow::screenChanged), and
// a reload measures again. No heuristic for it. No Quick here: unit tested.
#pragma once

#include <algorithm>
#include <cmath>
#include <deque>

class DisplayRate
{
public:
    static constexpr int PROBES_KEPT = 3;

    // Remember a probe, in Hz, with the busy share of the main loop in the load window judged with it (0 to 1: draw
    // time plus the time in the entry points of the bridge, over the length of the window); a probe that is not
    // positive is none. The window has no frame interval of its own: the work of one frame is the share over the
    // probed frames per second. The mean timer lateness is no extra signal, it is made of this work.
    void note(double probe_hz, double busy_share)
    {
        if (!(probe_hz > 0))
            return;
        const double judged_hz = hz() > 0 ? hz() : probe_hz;
        const bool loop_was_busy = busy_share / probe_hz * judged_hz * 2 > 1.0;
        if (loop_was_busy && (hz() == 0 || std::round(probe_hz) < hz()))
            return;
        m_probes_hz.push_back(std::round(probe_hz));
        if (int(m_probes_hz.size()) > PROBES_KEPT)
            m_probes_hz.pop_front();
    }

    // Forget all probes: the display changed.
    void reset() { m_probes_hz.clear(); }

    // The rate in Hz, 0 before the first probe.
    double hz() const
    {
        return m_probes_hz.empty() ? 0.0 : *std::max_element(m_probes_hz.begin(), m_probes_hz.end());
    }

private:
    std::deque<double> m_probes_hz;
};
