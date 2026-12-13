// SPDX-License-Identifier: GPL-3.0-or-later
// Wires the workers (rx: socket; dsp: wasm core), the two GL views, the axes and the controls together.
import { fetch_info } from "./info.js";
import { BoardControl } from "./control.js";
import { Controls } from "./controls.js";
import { StatusBar } from "./status.js";
import { Waterfall } from "./waterfall.js";
import { SpectrumView } from "./spectrum.js";
import { ViewAxis } from "./axis.js";
import { BandOverlay } from "./bands.js";
import { bin_at_fraction } from "./bins.js";
import { LoopLoad, FrameMeter } from "./loop_load.js";
import { WebGL2UnavailableError } from "./gl.js";
import { run_gpu_check, describe_missing_webgl2, gpu_without_webgl2 } from "./gpu_check.js";

const INFO_RETRY_FIRST_MS = 1000;
const INFO_RETRY_MAX_MS = 8000;
const AUTO_DB_HEADROOM_DB = 5;
const AUTO_DB_FLOOR_MARGIN_DB = 10;
const AUTO_DB_MIN_SPAN_DB = 30;
const $ = (id) => document.getElementById(id);

// What a browser test can look at; nothing in the page reads it.
const hook = { ready: false, stats: null, info: null, bins: 0, batches: 0, rows: 0, last_max: null,
  last_mean: null, row_listeners: [], batches_dropped: 0, batches_oversize: 0, busy: 0, rx_busy: 0, rx_messages: 0,
  rx_batches: 0, messages_handled: 0, messages_refused: 0, rx_discarded_messages: 0, rx_discarded_bytes: 0,
  rx_outstanding_bytes: 0, rx_peak_outstanding_bytes: 0,
  // {webgl_renderer (null: unknown), webgl_software, secure_context, webgpu (null until answered)}, set once the
  // check after the start has run.
  gpu: null,
  // Event loop saturation per thread (see loop_load.js): timer lateness and, for main, frame interval and draw time.
  load: { net: null, dsp: null, main: null }, msps: 0,
  // Test only: the worker busy-waits this long for every batch of messages it analyses (not for one it drops).
  set_analysis_delay_ms: (delay_ms) => worker.postMessage({ cmd: "delay", delay_ms }),
  // Test only: the rx worker discards messages beyond this many bytes the DSP worker has not handled yet.
  set_rx_limit_bytes: (bytes) => rx_worker.postMessage({ cmd: "limit", bytes }),
  // Test only: the worker is busy for this long before it handles the next message, like a stalled browser.
  stall_worker_ms: (stall_ms) => worker.postMessage({ cmd: "stall", stall_ms }), lag_ms: 0 };
window.zsdr = hook;

const main_loop = new LoopLoad();
const frames = new FrameMeter();
const status_bar = new StatusBar($("status"));
const worker = new Worker("dsp_worker.js", { type: "module" });
const rx_worker = new Worker("rx_worker.js", { type: "module" });
const control = new BoardControl((message) => rx_worker.postMessage({ cmd: "send", message }),
  () => connection === "open");
let controls = null;
let waterfall = null;
let spectrum = null;
let axis = null;
let bands = null;
let last_epoch = null;
let connection = "connecting";

function refresh_axes() {
  axis.refresh();
  spectrum.set_grid(axis.grid_x, axis.grid_y);
  bands.layout(axis.low_hz(), axis.high_hz());
}

function apply_db_range() {
  const range = controls.db_range();
  waterfall.db_range = range;
  spectrum.db_range = range;
  axis.set_db_range(range);
  spectrum.set_grid(axis.grid_x, axis.grid_y);
}

// settings: what the worker's core runs, which is not always what was asked for.
function apply_display_views(settings) {
  waterfall.set_bins(settings.fft_size);
  spectrum.set_bins(settings.fft_size);
  spectrum.row_period_s = 1 / settings.rows_per_s;
  axis.row_period_s = spectrum.row_period_s;
  hook.bins = settings.fft_size;   // rows of the old size still in flight are ignored
  axis.set_signal(axis.signal.center_hz, axis.signal.rate_hz, settings.fft_size);
}

function configure_worker() {
  worker.postMessage({ cmd: "configure", settings: controls.display_settings() });
}

function report_failure(error) {
  status_bar.show_message(`board: ${error.message}`);
}

// Each op stands alone and waits for its ack before the next goes out: a board that refuses one (a frequency it
// cannot reach) must not keep the others, or the start, from going out. A refusal or a close goes to the status bar.
async function send_settings() {
  const gain = controls.state.gain === "auto" ? "auto" : Number(controls.state.gain);
  const ops = [() => control.tune(controls.center_hz()), () => control.set_rate(controls.rate_hz()),
    () => control.set_gain(gain)];
  if (controls.is_running()) ops.push(() => control.start());
  for (const op of ops) {
    try {
      await op();
    } catch (error) {
      report_failure(error);
    }
  }
}

function handle_rows(message) {
  if (message.bins !== hook.bins) return;
  const bins = message.bins;
  waterfall.push_rows(message.max, message.mean, message.count);
  const newest = (rows) => rows.subarray((message.count - 1) * bins, message.count * bins);
  hook.last_max = newest(message.max).slice();
  hook.last_mean = newest(message.mean).slice();
  for (let row = 0; row < message.count; row++) {
    const first = row * bins;
    spectrum.push_row(message.max.subarray(first, first + bins), message.mean.subarray(first, first + bins));
  }
  hook.batches++;
  hook.rows += message.count;
  for (const listener of hook.row_listeners) listener(message);
}

// The board's own context is the truth: a new epoch updates the frequency and rate shown and the axis.
function handle_stats(message) {
  const stats = message.stats;
  hook.stats = stats;
  hook.batches_dropped = message.batches_dropped;
  hook.batches_oversize = message.batches_oversize;
  hook.busy = message.busy;
  hook.rx_busy = message.rx_busy;
  hook.rx_messages = message.rx_messages;
  hook.rx_batches = message.rx_batches;
  hook.messages_handled = message.messages_handled;
  hook.messages_refused = message.messages_refused;
  hook.rx_discarded_messages = message.rx_discarded_messages;
  hook.rx_discarded_bytes = message.rx_discarded_bytes;
  hook.rx_outstanding_bytes = message.rx_outstanding_bytes;
  hook.rx_peak_outstanding_bytes = message.rx_peak_outstanding_bytes;
  hook.load = { ...message.load, main: { ...main_loop.take(), ...frames.take() } };
  hook.lag_ms = message.lag_ms;
  hook.msps = message.msps;
  status_bar.update({ stats, connection, msps: message.msps, busy: message.busy, rx_busy: message.rx_busy,
    batches_dropped: message.batches_dropped, batches_oversize: message.batches_oversize,
    load: hook.load, rx_discarded_messages: message.rx_discarded_messages, rx_discarded_bytes: message.rx_discarded_bytes });
  if (stats.contexts === 0 || stats.epoch === last_epoch) return;
  last_epoch = stats.epoch;
  controls.reflect_context(stats.freq_hz, stats.rate_hz);
  axis.set_signal(stats.freq_hz, stats.rate_hz, hook.bins);
  spectrum.reset_hold();
  refresh_axes();
}

function handle_worker_message({ data: message }) {
  switch (message.type) {
    case "ready":
      hook.ready = true;
      apply_display_views(message.settings);
      rx_worker.postMessage({ cmd: "connect" });
      break;
    case "configured": apply_display_views(message.settings); break;
    case "rows": handle_rows(message); break;
    case "stats": handle_stats(message); break;
    case "ctl": control.handle_message(message.message); break;
    case "open":
      connection = "open";
      controls.show_reconnect(false);
      status_bar.show_message("");
      send_settings();
      break;
    case "closed":
      connection = message.replaced ? "replaced by another client" : "closed, retrying";
      last_epoch = null;
      control.abandon_requests();
      controls.show_reconnect(message.replaced);
      break;
    case "error": status_bar.show_message(message.text); break;
  }
}

function auto_db_range() {
  if (!hook.last_max) return;
  const sorted_mean = [...hook.last_mean].sort((a, b) => a - b);
  const floor_db = sorted_mean[sorted_mean.length >> 1] - AUTO_DB_FLOOR_MARGIN_DB;
  const peak_db = Math.max(...hook.last_max) + AUTO_DB_HEADROOM_DB;
  const low = Math.floor(floor_db / 10) * 10;
  const high = Math.max(Math.ceil(peak_db / 10) * 10, low + AUTO_DB_MIN_SPAN_DB);
  controls.set_db_range(low, high);
  apply_db_range();
}

function read_trace_db(fraction) {
  if (!hook.last_max) return null;
  return hook.last_max[bin_at_fraction(fraction, hook.bins)];
}

function draw_frame() {
  const started_ms = frames.begin_frame(performance.now());
  waterfall.view = axis.view;
  spectrum.view = axis.view;
  waterfall.draw();
  spectrum.draw();
  frames.end_draw(started_ms, performance.now());
  requestAnimationFrame(draw_frame);
}

function build_views() {
  waterfall = new Waterfall($("waterfall"));
  spectrum = new SpectrumView($("spectrum"));
  bands = new BandOverlay($("bands"));
  axis = new ViewAxis(
    { stage_spectrum: $("stage-spectrum"), stage_waterfall: $("stage-waterfall"), x_axis: $("x-axis"),
      y_axis: $("y-axis"), readout: $("readout") },
    { on_view: (view) => { waterfall.view = view; spectrum.view = view; refresh_axes(); },
      on_tune: (hz) => controls.tune_to(hz / 1e6) });
  axis.read_db_at = read_trace_db;
}

function build_controls() {
  controls = new Controls({
    on_tune: (hz) => control.tune(hz).catch(report_failure),
    on_rate: (sps) => control.set_rate(sps).catch(report_failure),
    on_gain: (db) => control.set_gain(db).catch(report_failure),
    on_run: (running) => (running ? control.start() : control.stop()).catch(report_failure),
    on_display: configure_worker,
    on_reduction: () => { waterfall.use_mean = controls.uses_mean(); },
    on_colormap: () => waterfall.set_colormap(controls.state.colormap),
    on_db_range: apply_db_range,
    on_auto_db: auto_db_range,
    on_pause: (paused) => { waterfall.paused = paused; spectrum.paused = paused; },
    on_bands: (group, enabled) => { bands.set_group_enabled(group, enabled); refresh_axes(); },
    on_reconnect: () => rx_worker.postMessage({ cmd: "connect" }),
  });
}

// The board may still be booting or the network not up: ask again, slower each time, and say so.
async function fetch_info_until_answered() {
  let delay_ms = INFO_RETRY_FIRST_MS;
  for (;;) {
    try {
      return await fetch_info();
    } catch (error) {
      status_bar.show_message(`${error.message}, retrying in ${delay_ms / 1000} s`);
      await new Promise((resolve) => setTimeout(resolve, delay_ms));
      delay_ms = Math.min(delay_ms * 2, INFO_RETRY_MAX_MS);
    }
  }
}

async function start() {
  main_loop.start();
  try {
    build_views();
  } catch (error) {
    if (error instanceof WebGL2UnavailableError) {
      hook.gpu = gpu_without_webgl2();
      status_bar.show_message(`Cannot start: ${error.message}. ${describe_missing_webgl2(location.origin)}`);
    } else {
      status_bar.show_message(`Cannot start: ${error.message}`);
    }
    return;
  }
  build_controls();
  worker.onmessage = handle_worker_message;
  rx_worker.onmessage = handle_worker_message;   // only errors
  worker.onerror = (event) => status_bar.show_message(`worker: ${event.message}`);
  rx_worker.onerror = (event) => status_bar.show_message(`rx worker: ${event.message}`);
  const info = await fetch_info_until_answered();
  status_bar.show_message("");
  hook.info = info;
  controls.apply_info(info);
  waterfall.use_mean = controls.uses_mean();
  waterfall.set_colormap(controls.state.colormap);
  for (const group of ["wifi", "ble", "zigbee"]) bands.set_group_enabled(group, controls.state[group] === "1");
  axis.set_signal(controls.center_hz(), controls.rate_hz(), controls.display_settings().fft_size);
  apply_db_range();
  apply_display_views(controls.display_settings());
  refresh_axes();
  const scheme = location.protocol === "https:" ? "wss:" : "ws:";
  // The socket's data goes from the rx worker to the dsp worker over this channel, not through this thread.
  const channel = new MessageChannel();
  rx_worker.postMessage({ cmd: "init", url: `${scheme}//${location.host}/iq`, port: channel.port1 }, [channel.port1]);
  worker.postMessage({ cmd: "init", wasm_url: "zsdr_core.wasm", port: channel.port2,
    settings: controls.display_settings(), rate_hz: controls.rate_hz() }, [channel.port2]);
  window.addEventListener("hashchange", () => controls.reload_from_hash());
  requestAnimationFrame(draw_frame);
  run_gpu_check(waterfall.gl, $("status"), (gpu) => { hook.gpu = gpu; });   // not awaited: it must not delay anything
}

start();
