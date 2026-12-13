// SPDX-License-Identifier: GPL-3.0-or-later
// How saturated a thread's event loop is, in a way that includes the browser's dispatch cost per message. The time
// spent in our own handlers (the "busy" figures) misses that cost: a Chromium thread handles about 26k messages/s at
// best, so at 19k/s it is near 75 % saturated while the handlers add up to 7 %. A timer that is late tells the
// truth: it runs only when the loop has worked off the tasks queued before it.
export const TICK_MS = 10;

// Lateness of a periodic timer: mean and maximum over the period since the last report.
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

  // Starts the timer. Cost: 100 tiny tasks per second.
  start() {
    this.expected_ms = performance.now() + TICK_MS;
    setInterval(() => this.tick(performance.now()), TICK_MS);
  }

  tick(now_ms) {
    const late_ms = Math.max(0, now_ms - this.expected_ms);
    this.sum_ms += late_ms;
    this.max_ms = Math.max(this.max_ms, late_ms);
    this.ticks++;
    this.expected_ms = now_ms + TICK_MS;   // a late tick must not make the next one look late too
  }

  // Returns {late_mean_ms, late_max_ms} and starts a new period.
  take() {
    const report = { late_mean_ms: this.ticks ? this.sum_ms / this.ticks : 0, late_max_ms: this.max_ms };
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
