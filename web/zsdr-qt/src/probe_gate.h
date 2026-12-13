// SPDX-License-Identifier: GPL-3.0-or-later
// Holds a display rate probe until it can be judged. The load figures a probe finds when it arrives are from before
// it (QML still loading, the hidden period before a tab show) or empty, so the judging window comes after the
// measured one: the window that is open when the probe arrives is ignored, the next one with at least MIN_FRAMES
// frames judges it. A newer probe replaces one that waits; clear() drops it (the tab was hidden). No Quick here:
// unit tested.
#pragma once

class ProbeGate
{
public:
    static constexpr int MIN_FRAMES = 5;

    void noteProbe(double hz)
    {
        m_hz = hz;
        m_window_seen = false;
    }

    void clear() { m_hz = 0; }

    // A load window ended: the rate of the probe it judges, or 0 when none waits or the window does not count.
    double noteWindow(int frames)
    {
        if (m_hz <= 0)
            return 0;
        const bool after_the_probe = m_window_seen;
        m_window_seen = true;
        if (!after_the_probe || frames < MIN_FRAMES)
            return 0;
        const double hz = m_hz;
        m_hz = 0;
        return hz;
    }

private:
    double m_hz = 0;
    bool m_window_seen = false;
};
