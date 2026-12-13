// SPDX-License-Identifier: GPL-3.0-or-later
// Owns the WebSocket to /iq and the wasm core. Every binary message is copied into wasm memory and analysed;
// finished rows go to the main thread as transferables. Nothing is thinned silently: when the worker is more
// than LAG_DROP_MS behind the board, a message is parsed but not analysed, and its frames are counted as dropped.
const LAG_DROP_MS = 150;
// A backlog this long is no queue but a new time base on the board (a restart or a resync): measure again.
const MAX_BACKLOG_MS = 2000;
const STATS_PERIOD_MS = 500;
const RETRY_MS = 1000;
const REPLACED_CODE = 4001;
const STAT_NAMES = ["packets", "bytes", "samples", "gaps", "loss", "parse_errors", "frames_analysed",
  "frames_dropped", "rows", "rows_lost", "samples_gated", "epoch", "freq_hz", "rate_hz", "gain_db", "failed",
  "contexts", "samples_discarded"];

let core = null;
let settings = { fft_size: 1024, window: 1, rows_per_s: 30 };
let socket = null;
let url = null;
let want_open = false;
let retry_timer = null;
let busy_ms = 0;
let last_stats_ms = performance.now();
let last_samples = 0;
let messages_dropped = 0;
let messages_oversize = 0;
let stream_clock = null;       // {start_ms, start_samples}: the wall time at which the sample count began
let analysis_delay_ms = 0;     // test only, see the "delay" command

async function load_core(wasm_url) {
  const bytes = await (await fetch(wasm_url)).arrayBuffer();
  const { instance } = await WebAssembly.instantiate(bytes, {});
  const exports = instance.exports;
  if (exports.zsdr_stat_count() !== STAT_NAMES.length) throw new Error("core and worker disagree on the counters");
  return { exports, memory: exports.memory, input_ptr: exports.zsdr_input_buffer(),
    capacity: exports.zsdr_input_capacity_bytes() };
}

// The core keeps its last good configuration when it refuses; the worker then keeps those settings too.
function configure_core(requested, rate_hz) {
  const status = core.exports.zsdr_configure(requested.fft_size, requested.window, requested.rows_per_s, rate_hz);
  if (status !== 0) {
    postMessage({ type: "error", text: `core refused fft ${requested.fft_size}, window ${requested.window}, ` +
      `${requested.rows_per_s} rows/s: ${status}` });
    return false;
  }
  settings = requested;
  stream_clock = null;
  return true;
}

const STAT_INDEX = Object.fromEntries(STAT_NAMES.map((name, index) => [name, index]));

function view_stats() {
  return new Float64Array(core.memory.buffer, core.exports.zsdr_stats(), STAT_NAMES.length);
}

function read_stats() {
  const values = view_stats();
  return Object.fromEntries(STAT_NAMES.map((name, index) => [name, values[index]]));
}

// How far the samples received lag behind real time at the stream's rate. The event time stamp cannot tell:
// it is made when the event is delivered. The board paces the stream, so a worker that keeps up receives
// as many samples as the wall clock says; one that falls behind receives them late.
function measure_backlog_ms(now_ms) {
  const stats = view_stats();
  const samples = stats[STAT_INDEX.samples];
  const rate_hz = stats[STAT_INDEX.rate_hz];
  if (stream_clock === null) stream_clock = { start_ms: now_ms, start_samples: samples };
  if (!(rate_hz > 0)) return 0;
  const received_ms = (samples - stream_clock.start_samples) / rate_hz * 1e3;
  const backlog_ms = now_ms - stream_clock.start_ms - received_ms;
  if (backlog_ms < 0) {
    stream_clock.start_ms = now_ms - received_ms;   // data came early (a delivery burst): no backlog
    return 0;
  }
  if (backlog_ms > MAX_BACKLOG_MS) {
    stream_clock = null;
    return 0;
  }
  return backlog_ms;
}

function wait_busy(duration_ms) {
  const until_ms = performance.now() + duration_ms;
  while (performance.now() < until_ms);
}

function post_rows(count) {
  const bins = settings.fft_size;
  const max = new Float32Array(count * bins);
  const mean = new Float32Array(count * bins);
  for (let i = 0; i < count; i++) {
    max.set(new Float32Array(core.memory.buffer, core.exports.zsdr_row_max_db(i), bins), i * bins);
    mean.set(new Float32Array(core.memory.buffer, core.exports.zsdr_row_mean_db(i), bins), i * bins);
  }
  postMessage({ type: "rows", bins, count, frames_per_row: core.exports.zsdr_frames_per_row(), max, mean },
    [max.buffer, mean.buffer]);
}

function handle_binary(buffer) {
  if (buffer.byteLength > core.capacity) {
    messages_oversize++;
    return;
  }
  new Uint8Array(core.memory.buffer, core.input_ptr, buffer.byteLength).set(new Uint8Array(buffer));
  const started_ms = performance.now();
  const behind = measure_backlog_ms(started_ms) > LAG_DROP_MS;
  if (behind) messages_dropped++;
  else wait_busy(analysis_delay_ms);
  const analyse = behind ? core.exports.zsdr_drop_vrt : core.exports.zsdr_push_vrt;
  const rows = analyse(core.input_ptr, buffer.byteLength);
  busy_ms += performance.now() - started_ms;
  if (rows > 0) post_rows(rows);
}

function handle_text(text) {
  let message;
  try {
    message = JSON.parse(text);
  } catch (error) {
    return;
  }
  // The ack arrives before the context packet it announces, so the core is told in time.
  if (message.op === "ack") {
    core.exports.zsdr_expect_epoch(message.epoch);
    stream_clock = null;   // the board may have restarted its time base
  }
  postMessage({ type: "ctl", message });
}

function post_stats(now_ms) {
  const stats = read_stats();
  const elapsed_ms = now_ms - last_stats_ms;
  postMessage({ type: "stats", stats, messages_dropped, messages_oversize,
    busy: Math.min(1, busy_ms / elapsed_ms), msps: (stats.samples - last_samples) / elapsed_ms / 1e3,
    buffered_bytes: socket ? socket.bufferedAmount : 0, open: !!socket && socket.readyState === WebSocket.OPEN });
  busy_ms = 0;
  last_stats_ms = now_ms;
  last_samples = stats.samples;
}

function connect() {
  clearTimeout(retry_timer);
  if (!want_open) return;
  socket = new WebSocket(url);
  socket.binaryType = "arraybuffer";
  socket.onopen = () => {
    core.exports.zsdr_reset_stream();
    stream_clock = null;
    postMessage({ type: "open" });
  };
  socket.onmessage = (event) => {
    if (typeof event.data === "string") handle_text(event.data);
    else handle_binary(event.data);
  };
  socket.onclose = (event) => {
    socket = null;
    // 4001: a newer client took the stream. Reconnecting would make two tabs evict each other forever.
    const replaced = event.code === REPLACED_CODE;
    if (replaced) want_open = false;
    postMessage({ type: "closed", replaced });
    if (want_open) retry_timer = setTimeout(connect, RETRY_MS);
  };
}

async function handle_command(command) {
  switch (command.cmd) {
    case "init":
      core = await load_core(command.wasm_url);
      url = command.url;
      configure_core(command.settings, command.rate_hz);
      setInterval(() => post_stats(performance.now()), STATS_PERIOD_MS);
      postMessage({ type: "ready", settings });
      break;
    case "configure": {
      if (configure_core(command.settings, read_stats().rate_hz)) last_samples = 0;
      postMessage({ type: "configured", settings });
      break;
    }
    case "delay":
      analysis_delay_ms = command.delay_ms;
      break;
    case "connect":
      want_open = true;
      if (!socket) connect();
      break;
    case "close":
      want_open = false;
      clearTimeout(retry_timer);
      if (socket) socket.close();
      break;
    case "send":
      if (socket && socket.readyState === WebSocket.OPEN) socket.send(JSON.stringify(command.message));
      break;
  }
}

onmessage = (event) => { handle_command(event.data); };
