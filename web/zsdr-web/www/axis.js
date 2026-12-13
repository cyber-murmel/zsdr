// SPDX-License-Identifier: GPL-3.0-or-later
// Axes as DOM labels over the canvases, the cursor readout, and the display span: wheel zoom, drag pan and
// double click to tune. The canvases only see the span as shader uniforms.
import { hz_at_fraction } from "./bins.js";

const ZOOM_STEP = 1.25;
const MIN_SPAN_FRACTION = 1 / 256;
const TARGET_TICKS = 8;
const DB_TICK_STEP = 10;
const DRAG_THRESHOLD_PX = 3;
const DEFAULT_BINS = 1024;

export function format_mhz(hz, decimals = 3) {
  return (hz / 1e6).toFixed(decimals);
}

// The largest 1, 2 or 5 times a power of ten that gives at least TARGET_TICKS / 2 ticks over the span.
export function pick_tick_step_hz(span_hz) {
  const raw_hz = span_hz / TARGET_TICKS;
  const decade_hz = 10 ** Math.floor(Math.log10(raw_hz));
  for (const multiple of [1, 2, 5, 10]) {
    if (multiple * decade_hz >= raw_hz) return multiple * decade_hz;
  }
  return 10 * decade_hz;
}

export class ViewAxis {
  // elements: {stage_spectrum, stage_waterfall, x_axis, y_axis, readout}; callbacks: {on_view, on_tune}.
  constructor(elements, callbacks) {
    this.el = elements;
    this.callbacks = callbacks;
    this.view = [0, 1];
    this.signal = { center_hz: 2437e6, rate_hz: 1e6, bins: DEFAULT_BINS };
    this.db_range = [-110, -10];
    this.row_period_s = 0.033;
    this.read_db_at = () => null;   // (fraction) => dB of the newest max row, set by main
    this.drag = null;
    this.bind_stage(elements.stage_spectrum, "spectrum");
    this.bind_stage(elements.stage_waterfall, "waterfall");
    window.addEventListener("mouseup", () => { this.drag = null; });
  }

  low_hz() { return hz_at_fraction(this.signal, this.view[0]); }
  high_hz() { return hz_at_fraction(this.signal, this.view[1]); }

  set_signal(center_hz, rate_hz, bins = this.signal.bins) {
    this.signal = { center_hz, rate_hz, bins };
    this.refresh();
  }

  set_db_range(db_range) {
    this.db_range = db_range;
    this.refresh();
  }

  hz_at_fraction(fraction) {
    return this.low_hz() + fraction * (this.high_hz() - this.low_hz());
  }

  set_view(start, end) {
    const span = Math.min(1, Math.max(MIN_SPAN_FRACTION, end - start));
    const clamped_start = Math.min(1 - span, Math.max(0, start));
    this.view = [clamped_start, clamped_start + span];
    this.refresh();
    this.callbacks.on_view(this.view);
  }

  refresh() {
    this.draw_frequency_labels();
    this.draw_db_labels();
  }

  // Tick frequencies inside the view, and their position as a fraction of the canvas width.
  frequency_ticks() {
    const low_hz = this.low_hz();
    const span_hz = this.high_hz() - low_hz;
    const step_hz = pick_tick_step_hz(span_hz);
    const ticks = [];
    for (let hz = Math.ceil(low_hz / step_hz) * step_hz; hz <= low_hz + span_hz; hz += step_hz) {
      ticks.push({ hz, fraction: (hz - low_hz) / span_hz });
    }
    return { ticks, step_hz };
  }

  db_ticks() {
    const [low, high] = this.db_range;
    const ticks = [];
    for (let db = Math.ceil(low / DB_TICK_STEP) * DB_TICK_STEP; db <= high; db += DB_TICK_STEP) {
      ticks.push({ db, fraction: (db - low) / (high - low) });
    }
    return ticks;
  }

  draw_frequency_labels() {
    const { ticks, step_hz } = this.frequency_ticks();
    const decimals = Math.min(6, Math.max(0, Math.ceil(-Math.log10(step_hz / 1e6))));
    this.el.x_axis.replaceChildren(...ticks.map((tick) => {
      const label = document.createElement("span");
      label.className = "tick";
      label.style.left = `${tick.fraction * 100}%`;
      label.textContent = format_mhz(tick.hz, decimals);
      return label;
    }));
    this.grid_x = ticks.map((tick) => tick.fraction);
  }

  draw_db_labels() {
    const ticks = this.db_ticks();
    this.el.y_axis.replaceChildren(...ticks.map((tick) => {
      const label = document.createElement("span");
      label.className = "tick";
      label.style.bottom = `${tick.fraction * 100}%`;
      label.textContent = String(tick.db);
      return label;
    }));
    this.grid_y = ticks.map((tick) => tick.fraction);
  }

  bind_stage(stage, kind) {
    stage.addEventListener("wheel", (event) => this.zoom_at(event, stage), { passive: false });
    stage.addEventListener("mousedown", (event) => this.start_drag(event, stage));
    stage.addEventListener("mousemove", (event) => this.move_cursor(event, stage, kind));
    stage.addEventListener("mouseleave", () => { this.el.readout.hidden = true; });
    stage.addEventListener("dblclick", (event) => this.tune_at(event, stage));
  }

  fraction_in(event, stage) {
    const box = stage.getBoundingClientRect();
    return Math.min(1, Math.max(0, (event.clientX - box.left) / box.width));
  }

  zoom_at(event, stage) {
    event.preventDefault();
    const anchor = this.view[0] + this.fraction_in(event, stage) * (this.view[1] - this.view[0]);
    const factor = event.deltaY < 0 ? 1 / ZOOM_STEP : ZOOM_STEP;
    const span = (this.view[1] - this.view[0]) * factor;
    const share = (anchor - this.view[0]) / (this.view[1] - this.view[0]);
    this.set_view(anchor - share * span, anchor + (1 - share) * span);
  }

  start_drag(event, stage) {
    this.drag = { x_px: event.clientX, start: this.view[0], width_px: stage.getBoundingClientRect().width, moved: false };
  }

  drag_view(event) {
    const drag = this.drag;
    const delta_px = event.clientX - drag.x_px;
    if (Math.abs(delta_px) < DRAG_THRESHOLD_PX && !drag.moved) return;
    drag.moved = true;
    const span = this.view[1] - this.view[0];
    this.set_view(drag.start - delta_px / drag.width_px * span, drag.start - delta_px / drag.width_px * span + span);
  }

  move_cursor(event, stage, kind) {
    if (this.drag) this.drag_view(event);
    const box = stage.getBoundingClientRect();
    const fraction = this.fraction_in(event, stage);
    const hz = this.hz_at_fraction(fraction);
    const vertical = (event.clientY - box.top) / box.height;
    const readout = this.el.readout;
    readout.hidden = false;
    readout.textContent = kind === "spectrum" ? this.spectrum_readout(hz, fraction, vertical) :
      this.waterfall_readout(hz, fraction, vertical, box.height);
    readout.style.left = `${Math.min(event.clientX - box.left + 12, box.width - 190)}px`;
    readout.style.top = `${event.clientY - this.el.stage_spectrum.parentElement.getBoundingClientRect().top + 12}px`;
  }

  spectrum_readout(hz, fraction, vertical) {
    const [low, high] = this.db_range;
    const cursor_db = high - vertical * (high - low);
    const trace_db = this.read_db_at(this.view[0] + fraction * (this.view[1] - this.view[0]));
    const trace_text = trace_db === null ? "" : `  trace ${trace_db.toFixed(1)} dB`;
    return `${format_mhz(hz, 4)} MHz  ${cursor_db.toFixed(1)} dB${trace_text}`;
  }

  waterfall_readout(hz, fraction, vertical, height_px) {
    const age_rows = Math.floor(vertical * height_px * devicePixelRatio);   // one row per canvas pixel
    const trace_db = this.read_db_at(this.view[0] + fraction * (this.view[1] - this.view[0]));
    const trace_text = trace_db === null ? "" : `  now ${trace_db.toFixed(1)} dB`;
    return `${format_mhz(hz, 4)} MHz  -${(age_rows * this.row_period_s).toFixed(2)} s${trace_text}`;
  }

  tune_at(event, stage) {
    const hz = this.hz_at_fraction(this.fraction_in(event, stage));
    this.callbacks.on_tune(Math.round(hz));
  }
}
