// SPDX-License-Identifier: GPL-3.0-or-later
// Tells when the chosen FFT size and Rows/s ask for more than this machine takes in and draws. Once per stats period
// the owner gives the rows received and drawn and the frame interval of that period (the figures of
// window.zsdr.load.main, qt_rows and qt_drawn_rows); the last WINDOW_S seconds of them are judged together, so one
// slow second does not flicker. The warning comes on below WARN_RATIO of the wanted rate and goes off again at
// CLEAR_RATIO (hysteresis), and the text names what falls short: the rows that arrive (board, link, DSP), the rows
// drawn or the frames drawn. Nothing is judged while the settings say inactive (paused, stopped, closed, hidden).
// The rows terms are judged without a display rate too; the frames term then assumes ASSUMED_DISPLAY_HZ. A change of
// the settings, or of activity, starts the window again and drops
// the period it falls in: that period is partly the old state (the rows of the old FFT size are thrown away undrawn,
// the first frame after a hidden tab records the whole gap). A real board answers a change or a reconnect after a
// while, so the window also waits for the first rows of the new state, counted from the period after the change (at
// most MAX_WAIT_FOR_ROWS_S), and drops the period they come in. No Quick here: unit tested.
#pragma once

#include <QString>

#include <deque>

class PerfWarning
{
public:
    static constexpr double WINDOW_S = 3.0;
    static constexpr double WARN_RATIO = 0.85;
    static constexpr double CLEAR_RATIO = 0.95;
    // The display rate to judge the frames against while none is known: a page that stays busy never gets one (every
    // probe reads low), and it must still warn. 60 Hz is what most displays do; a slower display of a page that is
    // busy from the start is told frames/s short until a probe of an idle loop gives the rate.
    static constexpr double ASSUMED_DISPLAY_HZ = 60.0;
    static constexpr double MAX_WAIT_FOR_ROWS_S = 5.0;   // a board that sends nothing is judged after this long

    struct Settings
    {
        int fft_size = 0;
        int rows_per_s = 0;
        bool active = false;      // running, connected, shown, not paused
        double display_hz = 0;    // the measured refresh rate of the display, 0: not known yet (ASSUMED_DISPLAY_HZ)
    };

    struct Period
    {
        double seconds = 0;           // since the last call
        double rows_received = 0;     // rows that came from the board in it
        double rows_drawn = 0;        // rows handed to the GPU in it
        double frame_mean_ms = 0;     // mean frame interval of it, 0: no frame in the period
    };

    void note(const Settings &settings, const Period &period);
    // Forget the window and the warning: the connection came or went, the page came back.
    void reset();
    // The text to show, or empty.
    const QString &text() const { return m_text; }

private:
    struct Rates
    {
        double wanted_rows_per_s;
        double wanted_frames_per_s;
        double received_per_s;
        double drawn_per_s;
        double frames_per_s;
    };

    void restart(const Settings &settings);
    Rates rates(const Settings &settings) const;
    void judge(const Rates &rates);
    QString describe(const Rates &rates) const;

    Settings m_settings;
    bool m_straddling_period = false;
    bool m_waiting_for_rows = false;
    double m_waited_s = 0;
    double m_window_s = 0;
    std::deque<Period> m_window;
    bool m_warning = false;
    QString m_text;
};
