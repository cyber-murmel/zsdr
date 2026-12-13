// SPDX-License-Identifier: GPL-3.0-or-later
// The control bars: their state lives in the URL hash so a reload or a shared link keeps it.
import { COLORMAP_NAMES } from "./colormaps.js";
import { PRESETS } from "./bands.js";

const DEFAULT_RATE_SPS = 1250000;
const DEFAULTS = { freq: "2437", rate: "", gain: "auto", fft: "1024", window: "1", reduction: "max", rps: "60",
  dbmin: "-110", dbmax: "-10", colormap: "turbo", wifi: "1", ble: "1", zigbee: "1", running: "1" };

export function read_hash() {
  const params = new URLSearchParams(location.hash.slice(1));
  return Object.fromEntries(Object.keys(DEFAULTS).map((key) => [key, params.get(key) ?? DEFAULTS[key]]));
}

function write_hash(state) {
  history.replaceState(null, "", "#" + new URLSearchParams(state).toString());
}

function fill_select(select, entries) {
  select.replaceChildren(...entries.map(([value, label]) => new Option(label, value)));
}

export class Controls {
  // handlers: on_tune(hz), on_rate(sps), on_gain(db), on_run(running), on_display(), on_db_range(), on_auto_db(),
  // on_pause(paused), on_bands(group, enabled), on_reconnect().
  constructor(handlers) {
    this.handlers = handlers;
    this.state = read_hash();
    this.el = Object.fromEntries([...document.querySelectorAll("#controls [id], #display-controls [id]")]
      .map((element) => [element.id, element]));
    fill_select(this.el.colormap, COLORMAP_NAMES.map((name) => [name, name]));
    fill_select(this.el.preset, [["", "..."], ...PRESETS.map((p, i) => [String(i), p.label])]);
  }

  // Fill the board-dependent controls once /info is known.
  apply_info(info) {
    this.el.board.textContent = `${info.board} fw ${info.fw}`;
    fill_select(this.el.rate, info.rates.map((rate) => [String(rate), `${rate / 1e6} MS/s`]));
    fill_select(this.el.gain, info.gains.map((gain) => [String(gain), gain === "auto" ? "auto" : `${gain} dB`]));
    this.el.freq.min = info.freq_min_hz / 1e6;
    this.el.freq.max = info.freq_max_hz / 1e6;
    if (!info.rates.map(String).includes(this.state.rate)) {
      this.state.rate = String(info.rates.includes(DEFAULT_RATE_SPS) ? DEFAULT_RATE_SPS : info.rates[0]);
    }
    if (!info.gains.map(String).includes(this.state.gain)) this.state.gain = String(info.gains[0]);
    this.show_state();
    this.bind();
  }

  show_state() {
    const state = this.state;
    const checked = { wifi: state.wifi === "1", ble: state.ble === "1", zigbee: state.zigbee === "1" };
    this.el.freq.value = state.freq;
    this.el.rate.value = state.rate;
    this.el.gain.value = state.gain;
    this.el.fft.value = state.fft;
    this.el.window.value = state.window;
    this.el.reduction.value = state.reduction;
    this.el["rows-per-s"].value = state.rps;
    this.el["db-min"].value = state.dbmin;
    this.el["db-max"].value = state.dbmax;
    this.el.colormap.value = state.colormap;
    this.el.startstop.textContent = state.running === "1" ? "Stop" : "Start";
    for (const group of Object.keys(checked)) this.el[`band-${group}`].checked = checked[group];
  }

  save(changes) {
    Object.assign(this.state, changes);
    write_hash(this.state);
  }

  // Typed accessors for the settings the display and the worker need.
  display_settings() {
    return { fft_size: Number(this.state.fft), window: Number(this.state.window),
      rows_per_s: Number(this.state.rps) };
  }
  db_range() { return [Number(this.state.dbmin), Number(this.state.dbmax)]; }
  uses_mean() { return this.state.reduction === "mean"; }
  is_running() { return this.state.running === "1"; }
  center_hz() { return Math.round(Number(this.state.freq) * 1e6); }
  rate_hz() { return Number(this.state.rate); }

  // The board reports its own state (also after a reconnect): show it without sending it back.
  reflect_context(freq_hz, rate_hz) {
    this.save({ freq: String(freq_hz / 1e6), rate: String(rate_hz) });
    this.el.freq.value = this.state.freq;
    if ([...this.el.rate.options].some((option) => option.value === this.state.rate)) {
      this.el.rate.value = this.state.rate;
    }
  }

  set_running(running) {
    this.save({ running: running ? "1" : "0" });
    this.el.startstop.textContent = running ? "Stop" : "Start";
  }

  set_db_range(low, high) {
    this.save({ dbmin: String(low), dbmax: String(high) });
    this.el["db-min"].value = low;
    this.el["db-max"].value = high;
  }

  show_reconnect(visible) { this.el.reconnect.hidden = !visible; }

  tune_to(mhz) {
    const clamped = Math.min(Number(this.el.freq.max), Math.max(Number(this.el.freq.min), mhz));
    this.save({ freq: String(clamped) });
    this.el.freq.value = clamped;
    this.handlers.on_tune(Math.round(clamped * 1e6));
  }

  step_tune(direction) {
    this.tune_to(Number(this.state.freq) + direction * Number(this.el.step.value));
  }

  bind_tuning() {
    const el = this.el;
    el.freq.onchange = () => this.tune_to(parseFloat(el.freq.value));
    el["freq-down"].onclick = () => this.step_tune(-1);
    el["freq-up"].onclick = () => this.step_tune(1);
    el.preset.onchange = () => {
      if (el.preset.value !== "") this.tune_to(PRESETS[Number(el.preset.value)].center_hz / 1e6);
      el.preset.value = "";
    };
    el.rate.onchange = () => { this.save({ rate: el.rate.value }); this.handlers.on_rate(Number(el.rate.value)); };
    el.gain.onchange = () => {
      this.save({ gain: el.gain.value });
      this.handlers.on_gain(el.gain.value === "auto" ? "auto" : Number(el.gain.value));
    };
    el.startstop.onclick = () => {
      this.set_running(!this.is_running());
      this.handlers.on_run(this.is_running());
    };
    el.reconnect.onclick = () => this.handlers.on_reconnect();
  }

  bind_display() {
    const el = this.el;
    const display_keys = [["fft", "fft"], ["window", "window"], ["rows-per-s", "rps"]];
    for (const [id, key] of display_keys) {
      el[id].onchange = () => { this.save({ [key]: el[id].value }); this.handlers.on_display(); };
    }
    el.reduction.onchange = () => { this.save({ reduction: el.reduction.value }); this.handlers.on_reduction(); };
    el.colormap.onchange = () => { this.save({ colormap: el.colormap.value }); this.handlers.on_colormap(); };
    const range_changed = () => {
      this.set_db_range(Number(el["db-min"].value), Number(el["db-max"].value));
      this.handlers.on_db_range();
    };
    el["db-min"].onchange = range_changed;
    el["db-max"].onchange = range_changed;
    el["db-auto"].onclick = () => this.handlers.on_auto_db();
    el.pause.onclick = () => {
      const paused = el.pause.textContent === "Pause";
      el.pause.textContent = paused ? "Resume" : "Pause";
      this.handlers.on_pause(paused);
    };
    for (const group of ["wifi", "ble", "zigbee"]) {
      el[`band-${group}`].onchange = () => {
        this.save({ [group]: el[`band-${group}`].checked ? "1" : "0" });
        this.handlers.on_bands(group, el[`band-${group}`].checked);
      };
    }
  }

  bind() {
    this.bind_tuning();
    this.bind_display();
  }
}
