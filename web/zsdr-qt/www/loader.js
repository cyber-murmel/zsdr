// SPDX-License-Identifier: GPL-3.0-or-later
// Starts what main.js of web/zsdr-web starts (the rx worker, the DSP worker and the MessageChannel between them),
// loads the Qt app and hands every worker message to C++ (src/bridge.cpp, the embind functions zsdr_on_*).
// Messages that arrive before the Qt module is up are queued in order. C++ answers through zsdr_command().

const INFO_RETRY_FIRST_MS = 1000;
const INFO_RETRY_MAX_MS = 8000;
const DEFAULT_SETTINGS = { fft_size: 1024, window: 1, rows_per_s: 60 };
const DEFAULT_RATE_SPS = 1250000;
const SUPPORTED_MAJOR = "1";

// What a browser test can look at, with the field names of window.zsdr in main.js; qt_* is set from C++.
const hook = { ready: false, stats: null, info: null, bins: 0, batches: 0, rows: 0, last_max: null,
  last_mean: null, row_listeners: [], batches_dropped: 0, batches_oversize: 0, busy: 0, rx_busy: 0, rx_messages: 0,
  rx_batches: 0, messages_handled: 0, messages_refused: 0, rx_discarded_messages: 0, rx_discarded_bytes: 0,
  rx_outstanding_bytes: 0, rx_peak_outstanding_bytes: 0, load: { net: null, dsp: null, main: null }, msps: 0,
  lag_ms: 0, qt_rows: 0, qt_bins: 0, qt_peak_bin: -1, qt_copy_ms: 0,
  set_analysis_delay_ms: (delay_ms) => dsp_worker.postMessage({ cmd: "delay", delay_ms }),
  set_rx_limit_bytes: (bytes) => rx_worker.postMessage({ cmd: "limit", bytes }),
  stall_worker_ms: (stall_ms) => dsp_worker.postMessage({ cmd: "stall", stall_ms }) };
window.zsdr = hook;

const dsp_worker = new Worker("dsp_worker.js", { type: "module" });
const rx_worker = new Worker("rx_worker.js", { type: "module" });
const workers = { dsp: dsp_worker, rx: rx_worker };

let qt_module = null;
const pending = [];   // [function name, arguments] of what arrived before the Qt module

function call_qt(name, ...args) {
  if (qt_module === null) pending.push([name, args]);
  else qt_module[name](...args);
}

window.zsdr_command = (target, message) => workers[target].postMessage(message);

function note_rows(message) {
  const bins = message.bins;
  const newest = (rows) => rows.subarray((message.count - 1) * bins, message.count * bins);
  hook.last_max = newest(message.max).slice();
  hook.last_mean = newest(message.mean).slice();
  hook.batches++;
  hook.rows += message.count;
  for (const listener of hook.row_listeners) listener(message);
}

const STATS_FIELDS = ["batches_dropped", "batches_oversize", "busy", "rx_busy", "rx_messages", "rx_batches",
  "messages_handled", "messages_refused", "rx_discarded_messages", "rx_discarded_bytes", "rx_outstanding_bytes",
  "rx_peak_outstanding_bytes", "lag_ms", "msps", "load"];

function note_stats(message) {
  hook.stats = message.stats;
  for (const field of STATS_FIELDS) hook[field] = message[field];
}

function handle_worker_message({ data: message }) {
  switch (message.type) {
    case "ready":
      hook.ready = true;
      hook.bins = message.settings.fft_size;
      call_qt("zsdr_on_ready", message.settings);
      break;
    case "configured":
      hook.bins = message.settings.fft_size;
      call_qt("zsdr_on_configured", message.settings);
      break;
    case "rows":
      if (message.bins !== hook.bins) break;   // rows of the old size still in flight
      note_rows(message);
      call_qt("zsdr_on_rows", message.max, message.mean, message.bins, message.count);
      break;
    case "stats":
      note_stats(message);
      call_qt("zsdr_on_stats", message.stats);
      break;
    case "ctl": call_qt("zsdr_on_ctl", message.message); break;
    case "open": call_qt("zsdr_on_open"); break;
    case "closed": call_qt("zsdr_on_closed", message.replaced); break;
    case "error": call_qt("zsdr_on_error", message.text); break;
  }
}

async function fetch_info() {
  const response = await fetch("/info");
  if (!response.ok) throw new Error(`/info answered ${response.status}`);
  const info = await response.json();
  if (String(info.proto).split(".")[0] !== SUPPORTED_MAJOR) {
    throw new Error(`board speaks protocol ${info.proto}, this page needs ${SUPPORTED_MAJOR}.x`);
  }
  return info;
}

async function fetch_info_until_answered() {
  let delay_ms = INFO_RETRY_FIRST_MS;
  for (;;) {
    try {
      return await fetch_info();
    } catch (error) {
      call_qt("zsdr_on_error", `${error.message}, retrying in ${delay_ms / 1000} s`);
      await new Promise((resolve) => setTimeout(resolve, delay_ms));
      delay_ms = Math.min(delay_ms * 2, INFO_RETRY_MAX_MS);
    }
  }
}

function start_workers(info) {
  const rate_hz = info.rates.includes(DEFAULT_RATE_SPS) ? DEFAULT_RATE_SPS : info.rates[0];
  const scheme = location.protocol === "https:" ? "wss:" : "ws:";
  // The socket's data goes from the rx worker to the dsp worker over this channel, not through this thread.
  const channel = new MessageChannel();
  rx_worker.postMessage({ cmd: "init", url: `${scheme}//${location.host}/iq`, port: channel.port1 },
    [channel.port1]);
  dsp_worker.postMessage({ cmd: "init", wasm_url: "zsdr_core.wasm", port: channel.port2,
    settings: DEFAULT_SETTINGS, rate_hz }, [channel.port2]);
}

async function load_qt() {
  const screen = document.getElementById("screen");
  const instance = await qtLoad({ qt: { entryFunction: window.zsdr_qt_entry, containerElements: [screen] } });
  qt_module = instance;
  for (const [name, args] of pending.splice(0)) qt_module[name](...args);
}

async function start() {
  dsp_worker.onmessage = handle_worker_message;
  rx_worker.onmessage = handle_worker_message;   // only errors
  dsp_worker.onerror = (event) => call_qt("zsdr_on_error", `worker: ${event.message}`);
  rx_worker.onerror = (event) => call_qt("zsdr_on_error", `rx worker: ${event.message}`);
  const qt_loaded = load_qt();
  const info = await fetch_info_until_answered();
  hook.info = info;
  call_qt("zsdr_on_info", info);
  start_workers(info);
  await qt_loaded;
}

start().catch((error) => console.error(error));
