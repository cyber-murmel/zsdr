// SPDX-License-Identifier: GPL-3.0-or-later
// Starts the rx worker, the DSP worker and the MessageChannel between them,
// loads the Qt app and hands every worker message to C++ (src/bridge.cpp, the embind functions zsdr_on_*).
// Messages that arrive before the Qt module is up are queued in order. C++ answers through zsdr_command().
import { run_gpu_check, gpu_without_webgl2, describe_missing_webgl2 } from "./gpu_check.js";
import { QT_WASM_BYTES } from "./qt_size.js";
import { loading_state, show_step, show_progress, show_failure, show_back_link, log, log_error, hide }
  from "./loading_screen.js";
import { LIST_PATH, probe_app_list, start_app, stop_app } from "./app_list.js";

const INFO_RETRY_FIRST_MS = 1000;
const INFO_RETRY_MAX_MS = 8000;
const DEFAULT_SETTINGS = { fft_size: 1024, window: 1, rows_per_s: 60 };
const DEFAULT_RATE_SPS = 1250000;
const SUPPORTED_MAJOR = "1";
const APP_NAME = "zsdr_web";   // the name of this page's app in the list of apps/multiapp

// /info and /iq are the page's own: next to it, whether it is served at "/" (apps/zsdr-web) or at "/zsdr-web/".
const PAGE_DIRECTORY = new URL(".", location.href);
const board_url = (name) => new URL(name, PAGE_DIRECTORY);

// What a browser test can look at, with the fields of window.zsdr; loading is the loading screen (step, percent,
// visible); qt_* is set from C++. load.main
// ({late_*, frame_*, draw_*}, the figures of the main thread) is set from C++ with every stats message; gpu is set by
// check_gpu() once the page is up.
const hook = { ready: false, stats: null, info: null, bins: 0, batches: 0, rows: 0, last_max: null,
  last_mean: null, row_listeners: [], batches_dropped: 0, batches_oversize: 0, busy: 0, rx_busy: 0, rx_messages: 0,
  rx_batches: 0, messages_handled: 0, messages_refused: 0, rx_discarded_messages: 0, rx_discarded_bytes: 0,
  rx_outstanding_bytes: 0, rx_peak_outstanding_bytes: 0, gpu: null, load: { net: null, dsp: null, main: null }, msps: 0,
  lag_ms: 0, qt_status: "", qt_freq_mhz: 0, qt_rate: 0, qt_gain: "", qt_running: false, qt_db_min: 0,
  qt_db_max: 0, qt_fft_size: 0, qt_window: 0, qt_rows_per_s: 0, qt_reduction: "", qt_band_wifi: true, qt_band_ble: true,
  qt_band_zigbee: true, qt_colormap: "turbo", qt_x_ticks: "", qt_view: "0,1", qt_y_ticks: "", qt_readout: "",
  qt_status_fields: "", qt_band_tip: "", qt_reconnect_visible: false, qt_board_name: "", qt_rates: [], qt_gains: [],
  get loading() { return loading_state; },
  get qt_failed() { return qt_failed; },   // the Qt app did not load: show_load_failure() ran
  get qt_pending() { return pending.length; },   // messages that wait for the Qt app
  qt_perf_warning: "", qt_display_hz: 0, perf_draw_cap: 0, qt_rows: 0, qt_drawn_rows: 0, qt_bins: 0,
  qt_peak_bin: -1, qt_copy_ms: 0, qt_rows_dropped: 0, qt_hold_resets: 0, qt_hold_peak: -200,
  set_analysis_delay_ms: (delay_ms) => dsp_worker.postMessage({ cmd: "delay", delay_ms }),
  set_rx_limit_bytes: (bytes) => rx_worker.postMessage({ cmd: "limit", bytes }),
  stall_worker_ms: (stall_ms) => dsp_worker.postMessage({ cmd: "stall", stall_ms }),
  // Test hook: handles a message as if a worker had posted it (fault injection, see doc/dev/zsdr-web.md).
  qt_worker_message: (message) => handle_worker_message({ data: message }),
  // The Qt page has no DOM controls to click: the hooks below do what the controls do. Until the Qt module is up
  // they are queued like the worker messages.
  qt_set_status: (text) => void call_qt("zsdr_on_error", text),   // shows a message as an error does
  qt_layout: () => JSON.parse(call_qt("zsdr_layout") || "[]"),
  set_freq_mhz: (mhz) => void call_qt("zsdr_set_freq_mhz", mhz),
  set_view: (start, end) => void call_qt("zsdr_set_view", start, end),
  set_db: (low, high) => void call_qt("zsdr_set_db", low, high),
  set_paused: (paused) => void call_qt("zsdr_set_paused", Boolean(paused)),
  set_colormap: (name) => void call_qt("zsdr_set_colormap", String(name)),
  set_reduction: (name) => void call_qt("zsdr_select_reduction", String(name)),
  set_band: (group, enabled) => void call_qt("zsdr_set_band", String(group), Boolean(enabled)),
  auto_db: () => void call_qt("zsdr_auto_db"),
  reconnect: () => void call_qt("zsdr_reconnect"),   // the Reconnect button
  configure: (options) => configure(options) };
window.zsdr = hook;

const dsp_worker = new Worker("dsp_worker.js", { type: "module" });
const rx_worker = new Worker("rx_worker.js", { type: "module" });
const workers = { dsp: dsp_worker, rx: rx_worker };

let qt_module = null;
let qt_failed = false;
const pending = [];   // [function name, arguments] of what arrived before the Qt module
// A Qt module that never comes up must not make the queue grow without bound; only what arrives all the time
// (rows, stats) is dropped past the cap, the open, closed, ctl and error messages are rare and must reach Qt.
const PENDING_MAX = 200;
const DROPPED_WHEN_FULL = new Set(["zsdr_on_rows", "zsdr_on_stats"]);

function call_qt(name, ...args) {
  if (qt_module !== null) return qt_module[name](...args);
  if (!qt_failed && (pending.length < PENDING_MAX || !DROPPED_WHEN_FULL.has(name))) return pending.push([name, args]);
  if (name === "zsdr_on_rows") hook.qt_rows_dropped++;
}

class WebGL2UnavailableError extends Error {
  constructor() {
    super("WebGL2 is not available in this browser");
  }
}

// What failed, and for a browser without WebGL2 the way out. The element is #status-message; the text is returned.
function show_start_error(error) {
  const text = `Cannot start: ${error.message || error}`;
  const advice = error instanceof WebGL2UnavailableError ? `. ${describe_missing_webgl2(location.origin)}` : "";
  document.getElementById("status-message").textContent = text + advice;
  return text + advice;
}

// Aborts the download of the wasm when the start fails for another reason: the failure is final, no step or line of
// the download may follow it. The aborted download rejects its promise, which download_qt()'s caller has handled.
const download_abort = new AbortController();
let finish_download_of_qt;
const download_finished = new Promise((resolve) => { finish_download_of_qt = resolve; });

// Whether the board has a list of apps (apps/multiapp): then the page can start its app, stop it, and a failed load
// leads back to the list. The standalone firmware has none.
const has_app_list = probe_app_list();

function show_load_failure(error) {
  if (qt_failed) return;   // the first failure is the cause; the abort of the download below makes load_qt() fail again
  qt_failed = true;
  download_abort.abort();
  pending.length = 0;
  console.error(error);
  show_failure(show_start_error(error));
  has_app_list.then((listed) => listed && show_back_link(LIST_PATH));
}

// The options of the controls: freq_mhz, rate, gain ("auto" or dB) and running go to the board as the controls
// send them; fft_size, window and rows_per_s are the display settings of the core. C++ checks them (a value the
// core does not accept is refused with a message in the status) and configures the core.
function configure(options) {
  if (options.freq_mhz !== undefined) call_qt("zsdr_set_freq_mhz", options.freq_mhz);
  if (options.rate !== undefined) call_qt("zsdr_select_rate", options.rate);
  if (options.gain !== undefined) call_qt("zsdr_select_gain", String(options.gain));
  if (options.running !== undefined) call_qt("zsdr_set_running", Boolean(options.running));
  if (options.fft_size !== undefined) call_qt("zsdr_select_fft_size", options.fft_size);
  if (options.window !== undefined) call_qt("zsdr_select_window", options.window);
  if (options.rows_per_s !== undefined) call_qt("zsdr_select_rows_per_s", options.rows_per_s);
}

window.zsdr_command = (target, message) => workers[target].postMessage(message);

// C++ writes the hash here: a browser limits history.replaceState (Firefox 200 and Safari 100 calls per 10 s) and
// throws a SecurityError past it, which must not unwind into the Qt event loop. The hash is only a convenience.
window.zsdr_replace_hash = (text) => {
  try {
    history.replaceState(null, "", text);
  } catch (error) {
    console.warn(`the address was not updated: ${error.message}`);
  }
};

// The dock layout of the panels (C++ DockLayout) is a personal preference kept in the localStorage. A browser may
// refuse the storage (private mode, a full quota): then the layout is the default and is not remembered.
const DOCK_KEY = "zsdr-qt.dock";
window.zsdr_dock_save = (text) => {
  try {
    localStorage.setItem(DOCK_KEY, text);
  } catch (error) {
    console.warn(`the panel layout was not saved: ${error.message}`);
  }
};
window.zsdr_dock_load = () => {
  try {
    return localStorage.getItem(DOCK_KEY) || "";
  } catch (error) {
    return "";
  }
};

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
      log("DSP worker ready");
      hook.ready = true;
      hook.bins = message.settings.fft_size;
      call_qt("zsdr_on_ready", message.settings);
      rx_worker.postMessage({ cmd: "connect" });   // the worker is up, the socket may open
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
      call_qt("zsdr_on_stats", message);
      break;
    case "ctl": call_qt("zsdr_on_ctl", message.message); break;
    case "open":
      call_qt("zsdr_on_open");   // clears the status line
      if (exit_failure) call_qt("zsdr_on_error", exit_failure);   // the page connected again: the refusal stays visible
      break;
    case "closed":
      call_qt("zsdr_on_closed", message.replaced);
      board_closed?.();
      break;
    case "error":
      log_error(message.text);
      call_qt("zsdr_on_error", message.text);
      break;
  }
}

async function fetch_info() {
  const response = await fetch(board_url("info"));
  if (!response.ok) throw new Error(`${board_url("info").pathname} answered ${response.status}`);
  const info = await response.json();
  if (String(info.proto).split(".")[0] !== SUPPORTED_MAJOR) {
    throw new Error(`board speaks protocol ${info.proto}, this page needs ${SUPPORTED_MAJOR}.x: update the firmware `
      + `(${info.fw})`);
  }
  return info;
}

async function fetch_info_until_answered() {
  let delay_ms = INFO_RETRY_FIRST_MS;
  for (;;) {
    try {
      return await fetch_info();
    } catch (error) {
      const text = `${error.message}, retrying in ${delay_ms / 1000} s`;
      log_error(`board: ${text}`);
      call_qt("zsdr_on_error", text);
      await new Promise((resolve) => setTimeout(resolve, delay_ms));
      delay_ms = Math.min(delay_ms * 2, INFO_RETRY_MAX_MS);
    }
  }
}

// The rate the DSP worker starts with: the one of the hash when the board has it,
// else the default or the first of the board.
function choose_rate(info) {
  const hash_rate = Number(new URLSearchParams(location.hash.slice(1)).get("rate"));
  if (info.rates.includes(hash_rate)) return hash_rate;
  return info.rates.includes(DEFAULT_RATE_SPS) ? DEFAULT_RATE_SPS : info.rates[0];
}

function start_workers(info) {
  const rate_hz = choose_rate(info);
  call_qt("zsdr_on_info", info, rate_hz);
  const socket_url = board_url("iq");
  socket_url.protocol = location.protocol === "https:" ? "wss:" : "ws:";
  // The socket's data goes from the rx worker to the dsp worker over this channel, not through this thread.
  const channel = new MessageChannel();
  rx_worker.postMessage({ cmd: "init", url: socket_url.href, port: channel.port1 },
    [channel.port1]);
  dsp_worker.postMessage({ cmd: "init", wasm_url: "zsdr_core.wasm", port: channel.port2,
    settings: DEFAULT_SETTINGS, rate_hz, info: { lsb: info.lsb } }, [channel.port2]);
}

// Qt's scene graph does not rebuild its GL resources when the browser takes the context away (a GPU reset, a tab
// that was in the background): after the restore it fails to compile its shaders again and again. So the restore
// starts the page again: the hash holds the settings, and the board streams again. The lost event is cancelled, or
// the browser never restores the context. Neither event bubbles, and Qt's canvas sits in a shadow root, so the
// listeners go on the canvas itself, from the moment it asks for its context.
const BOARD_CLOSE_WAIT_MS = 1000;
let board_closed = null;   // called when the rx worker reports its socket closed

// Closes the socket and resolves when it is closed (or after BOARD_CLOSE_WAIT_MS: there is no "closed" message when
// the socket was not open). The board sees a close, not an eviction by the next connection.
function close_board() {
  return new Promise((resolve) => {
    board_closed = resolve;
    setTimeout(resolve, BOARD_CLOSE_WAIT_MS);
    rx_worker.postMessage({ cmd: "close" });
  });
}

function restart_page() {
  close_board().then(() => location.reload());
}

// App > Exit: the app stops, the page goes back to the list. The socket is closed first: an app with a client is in
// use and is not stopped. A refusal or a failure stays on the page, in the status line, and the page connects again.
// The standalone firmware has no list and no stop: the page only starts again.
let exiting = false;
let exit_failure = "";

async function exit_app() {
  if (exiting) return;
  exiting = true;
  exit_failure = "";
  try {
    if (!(await has_app_list)) {
      location.reload();
      return;
    }
    await close_board();
    await stop_app(APP_NAME);
    location.assign(LIST_PATH);
  } catch (error) {
    exiting = false;
    log_error(`exit: ${error.message}`);
    exit_failure = `Exit: ${error.message}`;
    call_qt("zsdr_on_error", exit_failure);
    rx_worker.postMessage({ cmd: "connect" });
  }
}
window.zsdr_exit_app = exit_app;

function watch_the_context_of_canvases() {
  const get_context = HTMLCanvasElement.prototype.getContext;
  const watched = new WeakSet();
  HTMLCanvasElement.prototype.getContext = function (kind, ...rest) {
    if (kind === "webgl2" && !watched.has(this)) {
      watched.add(this);
      this.addEventListener("webglcontextlost", (event) => event.preventDefault());
      this.addEventListener("webglcontextrestored", restart_page);
    }
    return get_context.call(this, kind, ...rest);
  };
}

// Downloads the wasm of the Qt app, counting the bytes for the progress bar, and compiles it while it arrives.
// The size comes from the build (qt_size.js): Content-Length is the gzip size when the board compresses.
async function download_qt() {
  const started_ms = performance.now();
  let received_bytes = 0;
  const finish_download = () => {
    if (download_abort.signal.aborted) return;
    if (received_bytes < QT_WASM_BYTES) {   // a display value only: the compile decides whether the file is whole
      log_error(`download incomplete: ${megabytes(received_bytes)} of ${megabytes(QT_WASM_BYTES)} MB`);
    } else {
      log(`download finished, ${megabytes(received_bytes)} MB in ${seconds_since(started_ms)} s`);
    }
    show_step("Compiling");
    finish_download_of_qt();
  };
  const counter = new TransformStream({
    transform(chunk, controller) {
      received_bytes += chunk.byteLength;
      show_progress(received_bytes, QT_WASM_BYTES);
      controller.enqueue(chunk);
    },
    flush: finish_download });
  show_step("Downloading the app");
  show_progress(0, QT_WASM_BYTES);
  log("download started");
  const response = await fetch("zsdr_qt.wasm", { signal: download_abort.signal });
  if (!response.ok) throw new Error(`zsdr_qt.wasm answered ${response.status}`);
  const body = new Response(response.body.pipeThrough(counter), { headers: { "Content-Type": "application/wasm" } });
  const module = await WebAssembly.compileStreaming(body);
  download_abort.signal.throwIfAborted();   // the start failed meanwhile: nothing after the error
  log(`compiled, ${seconds_since(started_ms)} s after the start of the download`);
  show_step("Starting");
  return module;
}

const megabytes = (bytes) => (bytes / 1e6).toFixed(1);
const seconds_since = (start_ms) => ((performance.now() - start_ms) / 1000).toFixed(1);
const next_animation_frame = () => new Promise((resolve) => requestAnimationFrame(resolve));

async function load_qt() {
  const screen = document.getElementById("screen");
  // index.html reports a script that did not load (its onerror); the page cannot start without it.
  if (window.zsdr_missing_script) throw new Error(`${window.zsdr_missing_script} did not load`);
  watch_the_context_of_canvases();
  const module = download_qt();
  // Qt consumes the promise when its start is far enough; its circuit breaker rejects qtLoad when the promise fails,
  // so the failure is reported there, once. This catch only keeps an early failure from being an unhandled rejection.
  module.catch(() => {});
  qt_module = await qtLoad({ qt: { entryFunction: window.zsdr_qt_entry, containerElements: [screen], module } });
  log("app started");
  for (const [name, args] of pending.splice(0)) qt_module[name](...args);
  await next_animation_frame();   // Qt has drawn its first frame under the loading screen
  hide();
}

function read_renderer(gl) {
  const info = gl.getExtension("WEBGL_debug_renderer_info");
  return (info && gl.getParameter(info.UNMASKED_RENDERER_WEBGL)) || "renderer unknown";
}

// The check reads the renderer of a WebGL2 context. Qt owns the one of its canvas, so this asks a context of its own
// (a canvas that is never added to the page) and gives it up at once; the browser gives the same GPU to both.
function check_gpu() {
  const gl = document.createElement("canvas").getContext("webgl2");
  if (gl === null) {
    hook.gpu = gpu_without_webgl2();
    throw new WebGL2UnavailableError();
  }
  log(`graphics: ${read_renderer(gl)}`);
  run_gpu_check(gl, document.getElementById("gpu-anchor"), (gpu) => { hook.gpu = gpu; });   // not awaited
  gl.getExtension("WEBGL_lose_context")?.loseContext();   // the renderer was read before run_gpu_check's first await
}

function report_worker_error(text) {
  log_error(text);
  call_qt("zsdr_on_error", text);
}

async function start() {
  try {
    check_gpu();
  } catch (error) {
    show_load_failure(error);   // nothing to start: Qt needs the context as well
    return;
  }
  dsp_worker.onmessage = handle_worker_message;
  rx_worker.onmessage = handle_worker_message;   // only errors
  dsp_worker.onerror = (event) => report_worker_error(`worker: ${event.message}`);
  rx_worker.onerror = (event) => report_worker_error(`rx worker: ${event.message}`);
  // The board starts its app first: while the wasm streams (6 to 7 s) its HTTP server answers nothing else, and a
  // failed start must not cost the download. /info is asked just before the download: it waits for it, and a board
  // that answers it badly shows that in the status while Qt loads. The workers connect when both are through.
  try {
    if (await has_app_list) {
      show_step("Starting the board app");
      await start_app(APP_NAME, log);
    }
  } catch (error) {
    show_load_failure(error);
    return;
  }
  const info_answered = fetch_info_until_answered();
  const qt_loaded = load_qt().catch(show_load_failure);
  const info = await info_answered;
  hook.info = info;
  log(`board ${info.board}, firmware ${info.fw}, protocol ${info.proto}`);
  // A failed load settles qt_loaded first; the workers start as before.
  await Promise.race([download_finished, qt_loaded]);
  start_workers(info);
  window.addEventListener("hashchange", () => call_qt("zsdr_on_hash_changed"));
  await qt_loaded;
}

start().catch((error) => console.error(error));
