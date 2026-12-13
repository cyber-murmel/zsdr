// SPDX-License-Identifier: GPL-3.0-or-later
// How busy the main thread is, from loop_load.js of web/zsdr-web: the lateness of a chained 10 ms timer (what the
// event loop makes a timer wait), the interval between frames and the time spent drawing one. take() returns the
// figures of the period since the last take() as the fields window.zsdr.load.main has on the JS page. No emscripten
// and no Quick here: the owner calls the note functions from the QQuickWindow signals. The note functions may come
// from the render thread (a threaded render loop), so they lock; the wasm build has one thread.
#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QVariantMap>

#include <mutex>

class LoadMeter : public QObject
{
    Q_OBJECT

public:
    // Chromium clamps nested timers to 4 ms, so the tick is above it.
    static constexpr int TICK_MS = 10;

    explicit LoadMeter(QObject *parent = nullptr);

    // Milliseconds since the meter was made; the clock of the note functions.
    double nowMs() const;
    // Starts the chained timer: 100 tiny tasks per second.
    void startTimer();

    void noteTimerTick(double now_ms, double expected_ms);
    void beginFrame(double now_ms);
    void endDraw(double started_ms, double now_ms);
    // The next frame is the first of a new run: its interval to the last one (a hidden tab, a stopped loop) is no
    // frame interval and is not recorded.
    void forgetFrameMark();
    // Time the main thread spent in an entry point of the bridge (rows, stats, messages): work besides the draws.
    void noteWork(double duration_ms);
    // {late_mean_ms, late_max_ms, ticks, frames, frame_mean_ms, frame_max_ms, draw_mean_ms, draw_max_ms, busy_share},
    // then a new period. busy_share is (draw time + work time) over the length of the period, up to 1.
    QVariantMap take() { return take(nowMs()); }
    QVariantMap take(double now_ms);

private:
    void armTimer();

    mutable std::mutex m_lock;
    QElapsedTimer m_clock;
    double m_late_sum_ms = 0;
    double m_late_max_ms = 0;
    int m_ticks = 0;
    bool m_have_last_frame = false;
    double m_last_frame_ms = 0;
    double m_interval_sum_ms = 0;
    double m_interval_max_ms = 0;
    double m_draw_sum_ms = 0;
    double m_draw_max_ms = 0;
    double m_work_sum_ms = 0;
    double m_period_start_ms = 0;
    int m_frames = 0;
};
