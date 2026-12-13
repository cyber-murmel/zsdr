// SPDX-License-Identifier: GPL-3.0-or-later
#include "load_meter.h"

#include <QTimer>

#include <algorithm>

LoadMeter::LoadMeter(QObject *parent) : QObject(parent)
{
    m_clock.start();
}

double LoadMeter::nowMs() const
{
    return m_clock.nsecsElapsed() / 1e6;
}

// Chained single shots, not a repeating timer: a repeating one runs on a drift-free grid, and a steadily late loop
// would read about 0.
void LoadMeter::armTimer()
{
    const double expected_ms = nowMs() + TICK_MS;
    QTimer::singleShot(TICK_MS, Qt::PreciseTimer, this, [this, expected_ms] {
        noteTimerTick(nowMs(), expected_ms);
        armTimer();
    });
}

void LoadMeter::startTimer()
{
    armTimer();
}

void LoadMeter::noteTimerTick(double now_ms, double expected_ms)
{
    const std::lock_guard<std::mutex> guard(m_lock);
    const double late_ms = std::max(0.0, now_ms - expected_ms);
    m_late_sum_ms += late_ms;
    m_late_max_ms = std::max(m_late_max_ms, late_ms);
    m_ticks++;
}

void LoadMeter::beginFrame(double now_ms)
{
    const std::lock_guard<std::mutex> guard(m_lock);
    if (m_have_last_frame) {
        const double interval_ms = now_ms - m_last_frame_ms;
        m_interval_sum_ms += interval_ms;
        m_interval_max_ms = std::max(m_interval_max_ms, interval_ms);
    }
    m_have_last_frame = true;
    m_last_frame_ms = now_ms;
}

void LoadMeter::forgetFrameMark()
{
    const std::lock_guard<std::mutex> guard(m_lock);
    m_have_last_frame = false;
}

void LoadMeter::endDraw(double started_ms, double now_ms)
{
    const std::lock_guard<std::mutex> guard(m_lock);
    const double draw_ms = now_ms - started_ms;
    m_draw_sum_ms += draw_ms;
    m_draw_max_ms = std::max(m_draw_max_ms, draw_ms);
    m_frames++;
}

void LoadMeter::noteWork(double duration_ms)
{
    const std::lock_guard<std::mutex> guard(m_lock);
    m_work_sum_ms += duration_ms;
}

QVariantMap LoadMeter::take(double now_ms)
{
    const std::lock_guard<std::mutex> guard(m_lock);
    const int frames = std::max(1, m_frames);
    const double period_ms = now_ms - m_period_start_ms;
    const QVariantMap report{{"late_mean_ms", m_ticks ? m_late_sum_ms / m_ticks : 0.0},
                             {"late_max_ms", m_late_max_ms}, {"ticks", m_ticks}, {"frames", m_frames},
                             {"frame_mean_ms", m_interval_sum_ms / frames}, {"frame_max_ms", m_interval_max_ms},
                             {"draw_mean_ms", m_draw_sum_ms / frames}, {"draw_max_ms", m_draw_max_ms},
                             {"busy_share", period_ms > 0 ? std::min(1.0, (m_draw_sum_ms + m_work_sum_ms) / period_ms)
                                                          : 0.0}};
    m_late_sum_ms = m_late_max_ms = 0;
    m_ticks = 0;
    m_interval_sum_ms = m_interval_max_ms = m_draw_sum_ms = m_draw_max_ms = 0;
    m_frames = 0;
    m_work_sum_ms = 0;
    m_period_start_ms = now_ms;
    return report;
}
