// SPDX-License-Identifier: GPL-3.0-or-later
// The refresh rate of the display from the probes of requestAnimationFrame gaps. A busy main loop only makes a probe
// read low, so the best of the last PROBES_KEPT probes counts; a display that really got slower (Energy Saver, a
// window moved to a slower monitor) is followed once the old probes have gone out of the memory. No Quick here:
// unit tested.
#pragma once

#include <algorithm>
#include <cmath>
#include <deque>

class DisplayRate
{
public:
    static constexpr int PROBES_KEPT = 3;

    // Remember a probe, in Hz; a value that is not positive is no probe.
    void note(double probe_hz)
    {
        if (!(probe_hz > 0))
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
