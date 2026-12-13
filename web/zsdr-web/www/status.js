// SPDX-License-Identifier: GPL-3.0-or-later
// The status bar: connection, rate, stream health, network and DSP load and dropped frames.
function make_field(label, id) {
  const field = document.createElement("span");
  field.id = id;
  field.className = "status-field";
  field.dataset.label = label;
  return field;
}

export class StatusBar {
  constructor(element) {
    this.element = element;
    this.fields = {};
    for (const [key, label] of [["connection", "link"], ["rate", "rx"], ["gaps", "gaps"], ["epoch", "epoch"],
      ["net", "net"], ["dsp", "DSP"], ["dropped", "dropped"], ["rows_lost", "rows lost"], ["oversize", "oversize"],
      ["discarded", "discarded"],
      ["context", "radio"]]) {
      this.fields[key] = make_field(label, `status-${key}`);
      element.appendChild(this.fields[key]);
    }
    this.message = document.createElement("span");
    this.message.id = "status-message";
    element.appendChild(this.message);
  }

  set_field(key, text) {
    this.fields[key].textContent = `${this.fields[key].dataset.label} ${text}`;
  }

  // An error or notice that stays until cleared with an empty string.
  show_message(text, is_error = true) {
    this.message.textContent = text;
    this.message.className = is_error ? "err" : "";
  }

  update(state) {
    const stats = state.stats;
    this.set_field("connection", state.connection);
    this.set_field("rate", `${state.msps.toFixed(3)} MS/s`);
    this.set_field("gaps", `${stats.gaps} (loss ${stats.loss})`);
    this.set_field("epoch", String(stats.epoch));
    this.set_field("net", `${(state.rx_busy * 100).toFixed(0)} %`);
    this.set_field("dsp", `${(state.busy * 100).toFixed(0)} %`);
    this.set_field("dropped", `${stats.frames_dropped} frames, ${state.batches_dropped} batches`);
    this.set_field("rows_lost", String(stats.rows_lost));
    this.set_field("oversize", `${state.messages_oversize} batches`);
    this.set_field("discarded", `${state.rx_discarded_messages} msgs, ${(state.rx_discarded_bytes / 1e6).toFixed(1)} MB`);
    this.set_field("context", `${(stats.freq_hz / 1e6).toFixed(3)} MHz, ${(stats.rate_hz / 1e6).toFixed(3)} MS/s, ` +
      `gain ${stats.gain_db < 0 ? "auto" : stats.gain_db + " dB"}${stats.failed ? " (FAILED)" : ""}`);
    this.fields.dropped.classList.toggle("err", stats.frames_dropped > 0 || state.batches_dropped > 0);
    this.fields.gaps.classList.toggle("err", stats.gaps > 0);
    this.fields.rows_lost.classList.toggle("err", stats.rows_lost > 0);
    this.fields.oversize.classList.toggle("err", state.messages_oversize > 0);
    this.fields.discarded.classList.toggle("err", state.rx_discarded_messages > 0);
  }
}
