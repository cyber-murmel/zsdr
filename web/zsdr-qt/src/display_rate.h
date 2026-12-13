// SPDX-License-Identifier: GPL-3.0-or-later
// The refresh rate of the display from the probes of requestAnimationFrame gaps. A busy main loop only makes a probe
// read low, so the best of the last PROBES_KEPT probes counts; a display that really got slower (Energy Saver, a
// window moved to a slower monitor) is followed once the old probes have gone out of the memory. The probe runs on
// the thread that draws, so a probe taken while the loop was busy (a draw takes more than half of the probed
// interval) reads low because the draws are slow, not because the display is: it counts only when it is no lower
// than what is known, else a real overload would lower the frame limit by itself and switch the warning off. No Quick
// here: unit tested.
#pragma once

#include <algorithm>
#include <cmath>
#include <deque>

class DisplayRate
{
public:
    static constexpr int PROBES_KEPT = 3;

    // Remember a probe, in Hz, and the mean draw time of the main loop around it, in ms; a value that is not positive
    // is no probe.
    void note(double probe_hz, double loop_busy_ms)
    {
        if (!(probe_hz > 0))
            return;
        const bool loop_was_busy = loop_busy_ms * 2 * probe_hz > 1000.0;
        if (loop_was_busy && std::round(probe_hz) < hz())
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
