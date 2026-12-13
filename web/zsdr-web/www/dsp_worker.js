// SPDX-License-Identifier: GPL-3.0-or-later
// Owns the WebSocket to /iq and the wasm core. Every binary message is copied into wasm memory and analysed;
// finished rows go to the main thread as transferables. Nothing is thinned silently: when the worker is more
// than LAG_DROP_MS behind the board, a message is parsed but not analysed, and its frames are counted as dropped.
const LAG_DROP_MS = 150;
// A backlog this long is no queue but a new time base on the board (a restart or a resync): measure again.
const MAX_BACKLOG_MS = 2000;
// The board sends a context every second even when stopped (STREAM_CTX_PERIOD_MS), so three seconds of nothing
// mean a dead link that the socket does not know about yet (power loss, cable, a rebooted board).
const SILENCE_MS = 3000;
const LIVENESS_CHECK_MS = 500;
const STATS_PERIOD_MS = 500;
const RETRY_MS = 1000;
const REPLACED_CODE = 4001;
const STAT_NAMES = ["packets", "bytes", "samples", "gaps", "loss", "parse_errors", "frames_analysed",
  "frames_dropped", "rows", "rows_lost", "samples_gated", "epoch", "freq_hz", "rate_hz", "gain_db", "failed",
  "contexts", "samples_discarded", "stream_time_s"];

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
let lag_anchor = null;         // {wall_ms, stream_s, epoch}: wall time and stream time of one accepted message
let backlog_ms = 0;            // how far behind the board's stream the last message was handled
let last_heard_ms = performance.now();
let analysis_delay_ms = 0;     // test only, see the "delay" command

async function load_core(wasm_url) {
  const response = await fetch(wasm_url);
  if (!response.ok) throw new Error(`${wasm_url} answered ${response.status}`);
  const bytes = await response.arrayBuffer();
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
  restart_lag_measure();
  messages_dropped = 0;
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

function restart_lag_measure() {
  lag_anchor = null;
  backlog_ms = 0;
}

// How far the worker is behind the board's stream. The board stamps its data packets with sample time, and
// the stream is paced, so a worker that keeps up sees wall time and stream time advance together. Only
// delay counts: a radio restart after a change or samples the board shed itself move the stream time too,
// so neither looks like lag. The anchor is taken at the first accepted message of each epoch. Called after
// a message that carried samples, with the wall time at which it arrived.
function update_backlog(arrival_ms, stats) {
  const stream_s = stats[STAT_INDEX.stream_time_s];
  const epoch = stats[STAT_INDEX.epoch];
  const is_new_time_base = lag_anchor === null || lag_anchor.epoch !== epoch || stream_s < lag_anchor.stream_s;
  if (is_new_time_base) {
    lag_anchor = { wall_ms: arrival_ms, stream_s, epoch };
    backlog_ms = 0;
    return;
  }
  const lag_ms = arrival_ms - lag_anchor.wall_ms - (stream_s - lag_anchor.stream_s) * 1e3;
  if (lag_ms < 0) {
    lag_anchor.wall_ms = arrival_ms - (stream_s - lag_anchor.stream_s) * 1e3;   // data came early: no backlog
    backlog_ms = 0;
    return;
  }
  if (lag_ms > MAX_BACKLOG_MS) {
    lag_anchor = { wall_ms: arrival_ms, stream_s, epoch };
    backlog_ms = 0;
    return;
  }
  backlog_ms = lag_ms;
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
  const behind = backlog_ms > LAG_DROP_MS;
  const samples_before = view_stats()[STAT_INDEX.samples];
  if (!behind) wait_busy(analysis_delay_ms);
  const analyse = behind ? core.exports.zsdr_drop_vrt : core.exports.zsdr_push_vrt;
  const rows = analyse(core.input_ptr, buffer.byteLength);
  const stats = view_stats();
  if (stats[STAT_INDEX.samples] > samples_before) {
    if (behind) messages_dropped++;
    update_backlog(started_ms, stats);
  }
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
    restart_lag_measure();   // the board may have restarted its time base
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

function handle_closed(replaced) {
  socket = null;
  // 4001: a newer client took the stream. Reconnecting would make two tabs evict each other forever.
  if (replaced) want_open = false;
  postMessage({ type: "closed", replaced });
  if (want_open) retry_timer = setTimeout(connect, RETRY_MS);
}

// A socket that stays "open" while nothing arrives never calls onclose: give it up here.
function drop_silent_socket() {
  const dead = socket;
  dead.onopen = dead.onmessage = dead.onclose = dead.onerror = null;
  dead.close();
  handle_closed(false);
}

function check_liveness(now_ms) {
  if (socket && now_ms - last_heard_ms > SILENCE_MS) drop_silent_socket();
}

function connect() {
  clearTimeout(retry_timer);
  if (!want_open) return;
  last_heard_ms = performance.now();
  socket = new WebSocket(url);
  socket.binaryType = "arraybuffer";
  socket.onopen = () => {
    core.exports.zsdr_reset_stream();
    restart_lag_measure();
    messages_dropped = 0;
    messages_oversize = 0;
    last_heard_ms = performance.now();
    postMessage({ type: "open" });
  };
  socket.onmessage = (event) => {
    last_heard_ms = performance.now();
    if (typeof event.data === "string") handle_text(event.data);
    else handle_binary(event.data);
  };
  socket.onclose = (event) => handle_closed(event.code === REPLACED_CODE);
}

async function handle_init(command) {
  try {
    core = await load_core(command.wasm_url);
  } catch (error) {
    postMessage({ type: "error", text: `core failed to load: ${error.message}` });
    return;
  }
  url = command.url;
  configure_core(command.settings, command.rate_hz);
  setInterval(() => post_stats(performance.now()), STATS_PERIOD_MS);
  setInterval(() => check_liveness(performance.now()), LIVENESS_CHECK_MS);
  postMessage({ type: "ready", settings });
}

async function handle_command(command) {
  if (command.cmd === "init") return handle_init(command);
  if (core === null) return;   // init failed and said so, or the command is for a core that is not there
  switch (command.cmd) {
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
      // The page rejects ops while it is not connected; one that races a close is rejected by the "closed" message.
      if (socket && socket.readyState === WebSocket.OPEN) socket.send(JSON.stringify(command.message));
      break;
  }
}

// One command at a time, in order: a configure that arrives while the core still loads waits for it.
let command_chain = Promise.resolve();

async function run_command(command) {
  try {
    await handle_command(command);
  } catch (error) {
    postMessage({ type: "error", text: `worker ${command.cmd}: ${error.message}` });
  }
}

onmessage = (event) => { command_chain = command_chain.then(() => run_command(event.data)); };
