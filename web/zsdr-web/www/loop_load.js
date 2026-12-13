// SPDX-License-Identifier: GPL-3.0-or-later
// How late a thread's event loop runs a timer, as a responsiveness figure. Each timer is armed for TICK_MS ahead and
// its lateness is how long after that time it ran: it runs only after the loop has worked off the tasks queued
// before it, and that wait includes the browser's dispatch cost per message, which the "busy" figures (time in our
// own handlers) miss. It is not a CPU share: with many tiny tasks a thread can be 75 % busy and still run the timer
// promptly (the board's rx worker thread used 76 % CPU while rx_busy said 7.6 %). Timers are chained setTimeouts,
// because setInterval runs on a drift-free grid and a steadily late loop would read about 0 (the change of the
// lateness only). TICK_MS is above Chromium's 4 ms clamp for nested timers.
export const TICK_MS = 10;

// Lateness of a chained timer: mean and maximum over the period since the last report.
export class LoopLoad {
  constructor() {
    this.expected_ms = 0;
    this.reset();
  }

  reset() {
    this.sum_ms = 0;
    this.max_ms = 0;
    this.ticks = 0;
  }

  // Folds in a report taken elsewhere (the rx worker's, which arrives in pieces): the mean is weighted by ticks.
  add_report(report) {
    this.sum_ms += report.late_mean_ms * report.ticks;
    this.max_ms = Math.max(this.max_ms, report.late_max_ms);
    this.ticks += report.ticks;
  }

  // Starts the timer. Cost: 100 tiny tasks per second.
  start() {
    this.arm();
  }

  arm() {
    this.expected_ms = performance.now() + TICK_MS;
    setTimeout(() => {
      this.tick(performance.now());
      this.arm();
    }, TICK_MS);
  }

  tick(now_ms) {
    const late_ms = Math.max(0, now_ms - this.expected_ms);
    this.sum_ms += late_ms;
    this.max_ms = Math.max(this.max_ms, late_ms);
    this.ticks++;
  }

  // Returns {late_mean_ms, late_max_ms} and starts a new period.
  take() {
    const report = { late_mean_ms: this.ticks ? this.sum_ms / this.ticks : 0, late_max_ms: this.max_ms,
      ticks: this.ticks };
    this.reset();
    return report;
  }
}

// The main thread's frames: interval between animation frames and time spent drawing one.
export class FrameMeter {
  constructor() {
    this.last_frame_ms = null;
    this.reset();
  }

  reset() {
    this.interval_sum_ms = 0;
    this.interval_max_ms = 0;
    this.draw_sum_ms = 0;
    this.draw_max_ms = 0;
    this.frames = 0;
  }

  // Called at the start of a frame; returns the time to pass to end_draw.
  begin_frame(now_ms) {
    if (this.last_frame_ms !== null) {
      const interval_ms = now_ms - this.last_frame_ms;
      this.interval_sum_ms += interval_ms;
      this.interval_max_ms = Math.max(this.interval_max_ms, interval_ms);
    }
    this.last_frame_ms = now_ms;
    return now_ms;
  }

  end_draw(started_ms, now_ms) {
    const draw_ms = now_ms - started_ms;
    this.draw_sum_ms += draw_ms;
    this.draw_max_ms = Math.max(this.draw_max_ms, draw_ms);
    this.frames++;
  }

  take() {
    const frames = Math.max(1, this.frames);
    const report = { frame_mean_ms: this.interval_sum_ms / frames, frame_max_ms: this.interval_max_ms,
      draw_mean_ms: this.draw_sum_ms / frames, draw_max_ms: this.draw_max_ms };
    this.reset();
    return report;
  }
}
