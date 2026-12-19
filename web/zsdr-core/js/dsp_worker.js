// SPDX-License-Identifier: GPL-3.0-or-later
// Owns the wasm core. The rx worker owns the WebSocket and sends batches of binary messages (several board nodes
// back to back, which the core parses packet after packet) over a port, with text messages and connection events
// in between in the board's order. Every batch is copied into wasm memory and analysed; finished rows go to the
// main thread as transferables. Nothing is thinned silently: when the worker is more than LAG_DROP_MS behind the
// board, a batch is parsed but not analysed, and its frames are counted as dropped.
import { LagMeter } from "./lag.js";
import { LoopLoad } from "./loop_load.js";

const LAG_DROP_MS = 150;
const STATS_PERIOD_MS = 500;
const STAT_NAMES = ["packets", "bytes", "samples", "gaps", "loss", "parse_errors", "frames_analysed",
  "frames_dropped", "rows", "rows_lost", "samples_gated", "epoch", "freq_hz", "rate_hz", "gain_db", "failed",
  "contexts", "samples_discarded", "stream_time_s", "item_bits", "format_errors", "frame_breaks"];

let core = null;
let settings = { fft_size: 1024, window: 1, rows_per_s: 30 };
let rx = { busy: 0, messages: 0, batches: 0, discarded_messages: 0, discarded_bytes: 0,
  outstanding_bytes: 0, peak_outstanding_bytes: 0, buffered_bytes: 0, open: false };   // the rx worker's last report
let busy_ms = 0;
let last_stats_ms = performance.now();
let last_samples = 0;
let batches_dropped = 0;
let messages_refused = 0;     // messages in batches too big for the core
let messages_handled = 0;     // messages given to the core, so the rx worker's count balances against it
let rx_port = null;
let batches_oversize = 0;
const rx_loop = new LoopLoad();     // the rx worker's reports since the last stats, merged (never started here)
const loop_load = new LoopLoad();   // how late a timer runs: the thread's saturation, dispatch cost included
const lag = new LagMeter();    // how far behind the board's stream the last message was handled
let stall_ms = 0;              // test only, see the "stall" command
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
  batches_dropped = 0;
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
  lag.reset();
}

// Called after a message that carried samples, with the wall time at which it arrived. A radio restart after
// a change or samples the board shed itself move the stream time too, so neither looks like lag.
function update_backlog(arrival_ms, stats) {
  lag.update(arrival_ms, stats[STAT_INDEX.stream_time_s], stats[STAT_INDEX.epoch]);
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

// The core takes one board message at a time: a message that does not parse costs only itself.
function push_messages(lengths, analyse) {
  let offset_bytes = 0;
  for (const length_bytes of lengths) {
    const rows = analyse(core.input_ptr + offset_bytes, length_bytes);
    offset_bytes += length_bytes;
    if (rows > 0) post_rows(rows);
  }
  messages_handled += lengths.length;
}

// A batch is one or more messages back to back; `lengths` says where each one ends.
function handle_binary(buffer, lengths) {
  wait_busy(stall_ms);   // a stall is the browser being busy: it hits the next batch, refused or not
  stall_ms = 0;
  if (buffer.byteLength > core.capacity) {
    batches_oversize++;
    messages_refused += lengths.length;
    return;
  }
  new Uint8Array(core.memory.buffer, core.input_ptr, buffer.byteLength).set(new Uint8Array(buffer));
  const started_ms = performance.now();
  const behind = lag.lag_ms > LAG_DROP_MS;
  const samples_before = view_stats()[STAT_INDEX.samples];
  if (!behind) wait_busy(analysis_delay_ms);
  push_messages(lengths, behind ? core.exports.zsdr_drop_vrt : core.exports.zsdr_push_vrt);
  const stats = view_stats();
  if (stats[STAT_INDEX.samples] > samples_before) {
    if (behind) batches_dropped++;
    update_backlog(started_ms, stats);
  }
  busy_ms += performance.now() - started_ms;
}

// 4+4 data: the window of the 4 bits in the receiver's 10, in the /info or the ack of a start. Absent: the board did
// not tell (with a fixed gain it picks the window itself at the start), the levels of 4+4 data are in dB of the 4 bit
// full scale. An ack without it is never "unchanged": it must not leave the window of an earlier ack in force.
function set_lsb_from(source) {
  core.exports.zsdr_set_lsb(Number.isInteger(source.lsb) ? source.lsb : 0);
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
    set_lsb_from(message);
    restart_lag_measure();   // the board may have restarted its time base
  }
  postMessage({ type: "ctl", message });
}

function post_stats(now_ms) {
  const stats = read_stats();
  const elapsed_ms = now_ms - last_stats_ms;
  postMessage({ type: "stats", stats, batches_dropped, batches_oversize,
    lag_ms: lag.lag_ms, busy: Math.min(1, busy_ms / elapsed_ms),
    msps: (stats.samples - last_samples) / elapsed_ms / 1e3,
    messages_handled, messages_refused, rx_busy: rx.busy, rx_messages: rx.messages, rx_batches: rx.batches,
    rx_discarded_messages: rx.discarded_messages, rx_discarded_bytes: rx.discarded_bytes,
    rx_outstanding_bytes: rx.outstanding_bytes, rx_peak_outstanding_bytes: rx.peak_outstanding_bytes,
    load: { net: rx_loop.take(), dsp: loop_load.take() },
    buffered_bytes: rx.buffered_bytes, open: rx.open });
  busy_ms = 0;
  last_stats_ms = now_ms;
  last_samples = stats.samples;
}

// Events and data from the rx worker, in the order the socket produced them.
function handle_rx_message({ data: message }) {
  if (core === null) return;   // the page connects only after "ready"
  switch (message.type) {
    case "data":
      try {
        handle_binary(message.buffer, message.lengths);
      } finally {   // a throw must not leak the batch's bytes from the rx worker's count
        rx_port.postMessage({ type: "handled", bytes: message.buffer.byteLength });   // also when it was refused
      }
      break;
    case "text": handle_text(message.text); break;
    case "rx_stats":
      rx = message;
      rx_loop.add_report(message.loop);
      break;
    case "open":
      core.exports.zsdr_reset_stream();
      restart_lag_measure();
      batches_dropped = 0;
      batches_oversize = 0;
      messages_handled = 0;
      messages_refused = 0;
      postMessage({ type: "open" });
      break;
    case "closed": postMessage({ type: "closed", replaced: message.replaced }); break;
  }
}

async function handle_init(command) {
  try {
    core = await load_core(command.wasm_url);
  } catch (error) {
    postMessage({ type: "error", text: `core failed to load: ${error.message}` });
    return;
  }
  rx_port = command.port;
  rx_port.onmessage = handle_rx_message;
  configure_core(command.settings, command.rate_hz);
  set_lsb_from(command.info);
  loop_load.start();
  setInterval(() => post_stats(performance.now()), STATS_PERIOD_MS);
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
    case "stall":
      stall_ms = command.stall_ms;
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
