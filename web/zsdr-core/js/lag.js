// SPDX-License-Identifier: GPL-3.0-or-later
// How far the worker is behind the board's stream. The board stamps its data packets with sample time from its
// own crystal, so wall time and stream time drift apart by some ppm even when the worker keeps up. Lag is
// therefore measured against the smallest (wall minus stream) offset of the last WINDOW_S of stream time (a drift above 3 percent would still show), not
// against a fixed anchor: the baseline follows the drift, and a real backlog (offset above that minimum) stays
// visible however long it lasts. The window is in stream time so a stall of the worker does not age the
// pre-stall minimum out. A new epoch or a stream that went back in time is a new time base.
export const WINDOW_S = 5;

export class LagMeter {
  constructor() {
    this.reset();
  }

  reset() {
    this.epoch = null;
    this.last_stream_s = 0;
    this.minima = [];       // {stream_s, offset_ms} with rising offsets: the sliding window minimum
    this.lag_ms = 0;
  }

  // One message that carried samples: the wall time it arrived and the stream time of its newest sample.
  update(arrival_ms, stream_s, epoch) {
    if (epoch !== this.epoch || stream_s < this.last_stream_s) {
      this.reset();
      this.epoch = epoch;
    }
    this.last_stream_s = stream_s;
    const offset_ms = arrival_ms - stream_s * 1e3;
    while (this.minima.length && this.minima[this.minima.length - 1].offset_ms >= offset_ms) this.minima.pop();
    this.minima.push({ stream_s, offset_ms });
    while (this.minima[0].stream_s < stream_s - WINDOW_S) this.minima.shift();
    this.lag_ms = offset_ms - this.minima[0].offset_ms;
  }
}
