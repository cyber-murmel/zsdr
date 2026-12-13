// SPDX-License-Identifier: GPL-3.0-or-later
#include "perf_warning.h"

#include <algorithm>

namespace {

bool sameSettings(const PerfWarning::Settings &a, const PerfWarning::Settings &b)
{
    return a.fft_size == b.fft_size && a.rows_per_s == b.rows_per_s && a.active == b.active;
}

}   // namespace

void PerfWarning::reset()
{
    restart(Settings{});
}

void PerfWarning::restart(const Settings &settings)
{
    m_settings = settings;
    m_skip_period = settings.active;
    m_window.clear();
    m_window_s = 0;
    m_warning = false;
    m_text.clear();
}

void PerfWarning::note(const Settings &given, const Period &period)
{
    Settings settings = given;
    settings.active = given.active && given.display_hz > 0 && given.rows_per_s > 0;
    if (!sameSettings(settings, m_settings))
        restart(settings);
    m_settings.display_hz = settings.display_hz;
    if (!settings.active || period.seconds <= 0)
        return;
    if (m_skip_period) {
        m_skip_period = false;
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
    return {double(settings.rows_per_s), std::min<double>(settings.rows_per_s, settings.display_hz),
            received / m_window_s, drawn / m_window_s, frames / m_window_s};
}

void PerfWarning::judge(const Rates &rates)
{
    const double worst = std::min({rates.received / rates.wanted_rows, rates.drawn / rates.wanted_rows,
                                   rates.frames / rates.wanted_frames});
    if (worst < WARN_RATIO)
        m_warning = true;
    else if (worst >= CLEAR_RATIO)
        m_warning = false;
    m_text = m_warning ? describe(rates) : QString();
}

// The first stage that falls short names the limit: what does not arrive cannot be drawn.
QString PerfWarning::describe(const Rates &rates) const
{
    const QString set = QStringLiteral("%1 rows/s set, ").arg(m_settings.rows_per_s);
    if (rates.received / rates.wanted_rows < CLEAR_RATIO)
        return set + QStringLiteral("%1 of %2 rows/s received: the board, link or DSP is the limit")
                         .arg(qRound(rates.received)).arg(qRound(rates.wanted_rows));
    if (rates.drawn / rates.wanted_rows <= rates.frames / rates.wanted_frames)
        return set + QStringLiteral("%1 of %2 rows/s drawn: lower FFT size or Rows/s")
                         .arg(qRound(rates.drawn)).arg(qRound(rates.wanted_rows));
    return set + QStringLiteral("%1 of %2 frames/s drawn: lower FFT size or Rows/s")
                     .arg(qRound(rates.frames)).arg(qRound(rates.wanted_frames));
}
