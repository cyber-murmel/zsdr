// SPDX-License-Identifier: GPL-3.0-or-later
// Owns the WebSocket to /iq and nothing else: it receives, batches and hands the batches to the DSP worker over
// a MessageChannel port, so an FFT pause there never stops the socket from being read. Binary messages (one board
// node each) are appended to a batch; the batch goes out, transferred, when it is full or FLUSH_MS old. A text
// message or a connection event flushes the batch first and is forwarded behind it, so the order of data, ack and
// context packets is the board's order.

// The DSP worker answers every batch with the bytes it handled. The bytes sent and not yet answered are bounded by
// MAX_OUTSTANDING_BYTES: a stalled DSP worker (debugger, slow machine) would otherwise queue the stream, up to
// 80 MB/s at 40 MS/s, until the tab dies. 16 MiB is 0.2 s of that stream, more than the 150 ms after which the DSP
// worker sheds data on its own anyway, and a small fraction of the memory a tab may use. Beyond it whole messages
// are discarded here and counted, so a discard is a gap in the packet counter and never a torn message.

// A batch must fit the core's input buffer (128 KiB). 64 KiB is about 0.8 ms of data at 80 MB/s (40 MS/s): at that
// rate the DSP worker gets about 1.2k batches/s instead of 20k messages/s. FLUSH_MS bounds the added latency at
// low rates, where a batch is mostly a single message.
import { LoopLoad } from "./loop_load.js";

const BATCH_BYTES = 64 * 1024;
const FLUSH_MS = 2;
// The board sends a context every second even when stopped (STREAM_CTX_PERIOD_MS), so three seconds of nothing
// mean a dead link that the socket does not know about yet (power loss, cable, a rebooted board).
const SILENCE_MS = 3000;
const LIVENESS_CHECK_MS = 500;
const STATS_PERIOD_MS = 500;
const RETRY_MS = 1000;
const REPLACED_CODE = 4001;
const MAX_OUTSTANDING_BYTES = 16 * 1024 * 1024;

let port = null;            // to the DSP worker
let socket = null;
let url = null;
let want_open = false;
let retry_timer = null;
let last_heard_ms = performance.now();
let chunks = [];            // the pending batch: ArrayBuffers in arrival order
let max_outstanding_bytes = MAX_OUTSTANDING_BYTES;   // test only, see the "limit" command
let outstanding_bytes = 0;  // sent to the DSP worker, not yet reported handled
let peak_outstanding_bytes = 0;
let discarded_messages = 0;
let discarded_bytes = 0;
let pending_bytes = 0;
let flush_timer = null;
let busy_ms = 0;
const loop_load = new LoopLoad();   // how late a timer runs: the thread's saturation, dispatch cost included
let last_stats_ms = performance.now();
let messages = 0;
let batches = 0;

function flush_batch() {
  clearTimeout(flush_timer);
  flush_timer = null;
  if (chunks.length === 0) return;
  const batch = new Uint8Array(pending_bytes);
  const lengths = new Uint32Array(chunks.length);   // the DSP worker feeds the core one message at a time
  let offset = 0;
  chunks.forEach((chunk, index) => {
    batch.set(new Uint8Array(chunk), offset);
    lengths[index] = chunk.byteLength;
    offset += chunk.byteLength;
  });
  chunks = [];
  outstanding_bytes += pending_bytes;
  peak_outstanding_bytes = Math.max(peak_outstanding_bytes, outstanding_bytes);
  pending_bytes = 0;
  batches++;
  port.postMessage({ type: "data", buffer: batch.buffer, lengths }, [batch.buffer, lengths.buffer]);
}

function add_binary(buffer) {
  messages++;
  if (outstanding_bytes + pending_bytes + buffer.byteLength > max_outstanding_bytes) {
    discarded_messages++;
    discarded_bytes += buffer.byteLength;
    return;
  }
  if (pending_bytes + buffer.byteLength > BATCH_BYTES) flush_batch();
  chunks.push(buffer);
  pending_bytes += buffer.byteLength;
  if (pending_bytes >= BATCH_BYTES) flush_batch();
  else if (flush_timer === null) flush_timer = setTimeout(flush_batch, FLUSH_MS);
}

// An event for the DSP worker that must stay in order with the data before it.
function forward(message) {
  flush_batch();
  port.postMessage(message);
}

function post_stats(now_ms) {
  const elapsed_ms = now_ms - last_stats_ms;
  port.postMessage({ type: "rx_stats", busy: Math.min(1, busy_ms / elapsed_ms), messages, batches,
    discarded_messages, discarded_bytes, outstanding_bytes, peak_outstanding_bytes, loop: loop_load.take(),
    buffered_bytes: socket ? socket.bufferedAmount : 0, open: !!socket && socket.readyState === WebSocket.OPEN });
  busy_ms = 0;
  last_stats_ms = now_ms;
}

function handle_closed(replaced) {
  socket = null;
  // 4001: a newer client took the stream. Reconnecting would make two tabs evict each other forever.
  if (replaced) want_open = false;
  forward({ type: "closed", replaced });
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
    last_heard_ms = performance.now();
    messages = 0;
    batches = 0;
    discarded_messages = 0;
    discarded_bytes = 0;
    peak_outstanding_bytes = 0;
    forward({ type: "open" });
  };
  socket.onmessage = (event) => {
    const started_ms = performance.now();
    last_heard_ms = started_ms;
    if (typeof event.data === "string") forward({ type: "text", text: event.data });
    else add_binary(event.data);
    busy_ms += performance.now() - started_ms;
  };
  socket.onclose = (event) => handle_closed(event.code === REPLACED_CODE);
}

function handle_command(command) {
  switch (command.cmd) {
    case "init":
      port = command.port;
      loop_load.start();
      port.onmessage = (event) => { outstanding_bytes -= event.data.bytes; };
      url = command.url;
      setInterval(() => post_stats(performance.now()), STATS_PERIOD_MS);
      setInterval(() => check_liveness(performance.now()), LIVENESS_CHECK_MS);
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
    case "limit":
      max_outstanding_bytes = command.bytes;
      peak_outstanding_bytes = outstanding_bytes;   // what queued up under the old limit does not count
      break;
    case "send":
      // The page rejects ops while it is not connected; one that races a close is rejected by the "closed" message.
      if (socket && socket.readyState === WebSocket.OPEN) socket.send(JSON.stringify(command.message));
      break;
  }
}

onmessage = (event) => {
  try {
    handle_command(event.data);
  } catch (error) {
    postMessage({ type: "error", text: `rx worker ${event.data.cmd}: ${error.message}` });
  }
};
