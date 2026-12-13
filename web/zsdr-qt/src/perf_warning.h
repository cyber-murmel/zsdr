// SPDX-License-Identifier: GPL-3.0-or-later
// Tells when the chosen FFT size and Rows/s ask for more than this machine draws. Once per stats period the owner
// gives the rows drawn and the frame interval of that period (the figures of window.zsdr.load.main and
// qt_drawn_rows); the last WINDOW_PERIODS of them are judged together, so one slow second does not flicker. The
// warning comes on below WARN_RATIO of the wanted rate and goes off again at CLEAR_RATIO (hysteresis). Nothing is
// judged while paused or stopped, and a change of the settings starts the window again. No Quick here: unit tested.
#pragma once

#include <QString>

#include <deque>

class PerfWarning
{
public:
    static constexpr int WINDOW_PERIODS = 3;
    static constexpr double WARN_RATIO = 0.85;
    static constexpr double CLEAR_RATIO = 0.95;
    // A frame per row is wanted up to this rate: the display of the JS page draws at the refresh rate of the screen.
    static constexpr double DISPLAY_HZ = 60;

    struct Settings
    {
        int fft_size = 0;
        int rows_per_s = 0;
        bool active = false;   // running, not paused
    };

    // period_s: seconds since the last call; rows_drawn: rows handed to the GPU in it; frame_mean_ms: mean frame
    // interval of it (0: no frame in the period).
    void note(const Settings &settings, double period_s, int rows_drawn, double frame_mean_ms);
    // The text to show, or empty.
    const QString &text() const { return m_text; }

private:
    struct Period
    {
        double seconds;
        int rows;
        double frame_mean_ms;
    };

    void restart(const Settings &settings);
    void judge(const Settings &settings);

    Settings m_settings;
    std::deque<Period> m_window;
    bool m_warning = false;
    QString m_text;
};
