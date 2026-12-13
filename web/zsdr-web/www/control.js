// SPDX-License-Identifier: GPL-3.0-or-later
// The JSON ops of /iq: tune, rate, gain, start, stop. Each call returns a promise that resolves with the
// settings epoch of the board's ack (the context packet with that epoch follows it). Acks come in the order
// of the requests (the board echoes no id), so a request that was never sent must never wait: it would take the
// ack of the next one. Without an open connection a request is rejected at once, and a close rejects all waiting.
// The worker, which owns the socket, tells the core the epoch the moment the ack arrives.
export class BoardControl {
  constructor(send_message, is_open) {
    this.send_message = send_message;
    this.is_open = is_open;
    this.pending = [];
  }

  request(message) {
    if (!this.is_open()) return Promise.reject(new Error("not connected to the board"));
    return new Promise((resolve, reject) => {
      this.pending.push({ resolve, reject });
      this.send_message(message);
    });
  }

  tune(hz) { return this.request({ op: "tune", hz: Math.round(hz) }); }
  set_rate(sps) { return this.request({ op: "rate", sps }); }
  set_gain(db) { return this.request({ op: "gain", db }); }

  // The board acknowledges every op, start and stop too, and the acks come in request order.
  start() { return this.request({ op: "start" }); }
  stop() { return this.request({ op: "stop" }); }

  handle_message(message) {
    if (message.op !== "ack" && message.op !== "err") return;
    const waiting = this.pending.shift();
    if (!waiting) return;
    if (message.op === "ack") waiting.resolve(message.epoch);
    else waiting.reject(new Error(message.msg));
  }

  // The socket closed: nobody will answer.
  abandon_requests() {
    for (const waiting of this.pending.splice(0)) waiting.reject(new Error("connection closed"));
  }
}
