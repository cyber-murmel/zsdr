// SPDX-License-Identifier: GPL-3.0-or-later
#include "perf_warning.h"

#include <algorithm>

namespace {

bool sameSettings(const PerfWarning::Settings &a, const PerfWarning::Settings &b)
{
    return a.fft_size == b.fft_size && a.rows_per_s == b.rows_per_s && a.active == b.active;
}

}   // namespace

void PerfWarning::restart(const Settings &settings)
{
    m_settings = settings;
    m_window.clear();
    m_warning = false;
    m_text.clear();
}

void PerfWarning::note(const Settings &settings, double period_s, int rows_drawn, double frame_mean_ms)
{
    if (!sameSettings(settings, m_settings))
        restart(settings);
    if (!settings.active || period_s <= 0)
        return;
    m_window.push_back({period_s, rows_drawn, frame_mean_ms});
    if (int(m_window.size()) > WINDOW_PERIODS)
        m_window.pop_front();
    if (int(m_window.size()) == WINDOW_PERIODS)
        judge(settings);
}

void PerfWarning::judge(const Settings &settings)
{
    double seconds = 0;
    double rows = 0;
    double frame_ms_sum = 0;
    int frame_periods = 0;
    for (const Period &period : m_window) {
        seconds += period.seconds;
        rows += period.rows;
        if (period.frame_mean_ms > 0) {
            frame_ms_sum += period.frame_mean_ms;
            frame_periods++;
        }
    }
    const double rows_rate = rows / seconds;
    const double frame_rate = frame_periods ? 1000.0 * frame_periods / frame_ms_sum : DISPLAY_HZ;
    const double wanted_frames = std::min<double>(settings.rows_per_s, DISPLAY_HZ);
    // The worse of the two shortfalls decides; the rows come first, they are what the user chose.
    const double rows_ratio = rows_rate / settings.rows_per_s;
    const double frames_ratio = frame_rate / wanted_frames;
    const double ratio = std::min(rows_ratio, frames_ratio);
    if (ratio < WARN_RATIO)
        m_warning = true;
    else if (ratio >= CLEAR_RATIO)
        m_warning = false;
    if (!m_warning) {
        m_text.clear();
        return;
    }
    const QString drawn = rows_ratio <= frames_ratio ? QStringLiteral("%1 drawn").arg(qRound(rows_rate))
                                                      : QStringLiteral("%1 frames/s drawn").arg(qRound(frame_rate));
    m_text = QStringLiteral("%1 rows/s set, %2: lower FFT size or Rows/s").arg(settings.rows_per_s).arg(drawn);
}
