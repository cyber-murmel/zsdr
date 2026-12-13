// SPDX-License-Identifier: GPL-3.0-or-later
#include "perf_warning.h"

#include <algorithm>

namespace {

bool sameSettings(const PerfWarning::Settings &settings, const PerfWarning::Settings &previous)
{
    return settings.fft_size == previous.fft_size && settings.rows_per_s == previous.rows_per_s
        && settings.active == previous.active;
}

}   // namespace

void PerfWarning::reset()
{
    restart(Settings{});
}

void PerfWarning::restart(const Settings &settings)
{
    m_settings = settings;
    m_straddling_period = settings.active;
    m_waiting_for_rows = settings.active;
    m_waited_s = 0;
    m_window.clear();
    m_window_s = 0;
    m_warning = false;
    m_text.clear();
}

void PerfWarning::note(const Settings &given, const Period &period)
{
    Settings settings = given;
    settings.active = given.active && given.rows_per_s > 0;
    if (!sameSettings(settings, m_settings))
        restart(settings);
    m_settings.display_hz = settings.display_hz;
    if (!settings.active || period.seconds <= 0)
        return;
    if (m_straddling_period) {
        // The period of the change holds rows of the old state and, after a wasm load or a throttled tab, a gap of
        // any length: it neither ends the wait nor counts into it.
        m_straddling_period = false;
        return;
    }
    if (m_waiting_for_rows) {
        // The first rows of the new state come when the board has answered; the period they come in is partly the
        // old state, so it is dropped too.
        m_waited_s += period.seconds;
        if (period.rows_received > 0 || m_waited_s >= MAX_WAIT_FOR_ROWS_S)
            m_waiting_for_rows = false;
        return;
    }
    m_window.push_back(period);
    m_window_s += period.seconds;
    while (m_window.size() > 1 && m_window_s - m_window.front().seconds >= WINDOW_S) {
        m_window_s -= m_window.front().seconds;
        m_window.pop_front();
    }
    if (m_window_s >= WINDOW_S)
        judge(rates(settings));
}

// Rates over the window. A period without a frame counts as no frames in its seconds.
PerfWarning::Rates PerfWarning::rates(const Settings &settings) const
{
    double received = 0;
    double drawn = 0;
    double frames = 0;
    for (const Period &period : m_window) {
        received += period.rows_received;
        drawn += period.rows_drawn;
        if (period.frame_mean_ms > 0)
            frames += period.seconds * 1000.0 / period.frame_mean_ms;
    }
    const double display_hz = settings.display_hz > 0 ? settings.display_hz : ASSUMED_DISPLAY_HZ;
    return {double(settings.rows_per_s), std::min<double>(settings.rows_per_s, display_hz),
            received / m_window_s, drawn / m_window_s, frames / m_window_s};
}

void PerfWarning::judge(const Rates &rates)
{
    const double worst = std::min({rates.received_per_s / rates.wanted_rows_per_s,
                                   rates.drawn_per_s / rates.wanted_rows_per_s,
                                   rates.frames_per_s / rates.wanted_frames_per_s});
    if (worst < WARN_RATIO)
        m_warning = true;
    else if (worst >= CLEAR_RATIO)
        m_warning = false;
    m_text = m_warning ? describe(rates) : QString();
}

// The stage that loses the largest share names the limit: rows that arrive of those wanted, rows drawn of those that
// arrived, frames drawn of those the display allows.
QString PerfWarning::describe(const Rates &rates) const
{
    const QString set = QStringLiteral("%1 rows/s set, ").arg(m_settings.rows_per_s);
    const double arrived = rates.received_per_s / rates.wanted_rows_per_s;
    const double drawn_of_arrived = rates.received_per_s > 0 ? rates.drawn_per_s / rates.received_per_s : 1.0;
    const double framed = rates.frames_per_s / rates.wanted_frames_per_s;
    if (arrived <= drawn_of_arrived && arrived <= framed)
        return set + QStringLiteral("%1 of %2 rows/s received: the board, link or DSP is the limit")
                         .arg(qRound(rates.received_per_s)).arg(qRound(rates.wanted_rows_per_s));
    if (drawn_of_arrived <= framed)
        return set + QStringLiteral("%1 of %2 rows/s drawn: lower FFT size or Rows/s")
                         .arg(qRound(rates.drawn_per_s)).arg(qRound(rates.wanted_rows_per_s));
    return set + QStringLiteral("%1 of %2 frames/s drawn: lower FFT size or Rows/s")
                     .arg(qRound(rates.frames_per_s)).arg(qRound(rates.wanted_frames_per_s));
}
