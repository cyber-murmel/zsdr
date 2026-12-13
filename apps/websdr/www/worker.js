// SPDX-License-Identifier: GPL-3.0-or-later
// Owns the WebSocket to /iq: parses VRT, runs the FFT and posts spectrum rows to main.js.
import { FFT, hann } from "./fft.js";
import { parseMessage } from "./vrt.js";

const ROW_MS = 33;       // about 30 rows a second
const FRAMES_PER_ROW = 8; // FFT frames averaged per row at most (the CPU budget)
const AVG_ALPHA = 0.3;

let url = null, ws = null, wantOpen = false, retryTimer = null;
let n = 1024, fft = new FFT(n), win = hann(n), winGain = 1;
let re = new Float32Array(n), im = new Float32Array(n), fill = 0;
let power = new Float32Array(n), havePower = false, budget = FRAMES_PER_ROW, lastRow = 0;
let lastCount = -1, gaps = 0, lost = 0, packets = 0, samples = 0, bytes = 0, fftMs = 0, fftN = 0, rows = 0;
let hist = [], lastStats = 0, rate = 0;

function setSize(size) {
  n = size; fft = new FFT(n); win = hann(n);
  let s = 0; for (let i = 0; i < n; i++) s += win[i];
  winGain = 1 / (s * s);
  re = new Float32Array(n); im = new Float32Array(n); fill = 0;
  power = new Float32Array(n); havePower = false;
}
setSize(1024);

function frameDone() {
  const t0 = performance.now();
  fft.forward(re, im);
  fftMs += performance.now() - t0; fftN++;
  const a = havePower ? AVG_ALPHA : 1;
  for (let i = 0; i < n; i++) power[i] += a * ((re[i] * re[i] + im[i] * im[i]) * winGain - power[i]);
  havePower = true; budget--; fill = 0;
}

function onData(p) {
  packets++; samples += p.nsamp; bytes += p.i8.length + 24;
  if (p.lost) lost++;
  if (lastCount >= 0) gaps += (p.count - lastCount - 1) & 15;
  lastCount = p.count;
  const x = p.i8;
  let k = 0;
  while (k < p.nsamp) {
    if (budget <= 0 && fill === 0) break;
    const m = Math.min(p.nsamp - k, n - fill);
    for (let j = 0; j < m; j++, k++) {
      const w = win[fill + j];
      re[fill + j] = x[2 * k] * w / 128; im[fill + j] = x[2 * k + 1] * w / 128;
    }
    fill += m;
    if (fill === n) frameDone();
  }
}

function emitRow(now) {
  const row = new Float32Array(n), h = n >> 1; // fftshift: bin 0 is -rate/2
  for (let i = 0; i < n; i++) row[(i + h) % n] = 10 * Math.log10(power[i] + 1e-12);
  rows++; lastRow = now; budget = FRAMES_PER_ROW;
  postMessage({ type: "row", row }, [row.buffer]);
}

function stats(now) {
  hist.push([now, samples]);
  while (hist.length > 2 && now - hist[0][0] > 2000) hist.shift();
  const [t0, s0] = hist[0];
  postMessage({ type: "stats", msps: now > t0 ? (samples - s0) / (now - t0) / 1e3 : 0, gaps, lost, packets,
    samples, buffered: ws ? ws.bufferedAmount : 0, fftMs: fftN ? fftMs / fftN : 0, rows, fftN: n,
    open: !!ws && ws.readyState === 1 });
  fftMs = 0; fftN = 0; lastStats = now;
}

function onMessage(ev) {
  if (typeof ev.data === "string") {
    try { postMessage({ type: "ctl", msg: JSON.parse(ev.data) }); } catch (e) { /* ignore */ }
    return;
  }
  const bad = parseMessage(ev.data, {
    data: onData,
    context: (c) => { rate = c.rateHz || rate; postMessage({ type: "ctx", ctx: c }); },
  });
  if (bad) postMessage({ type: "ctl", msg: { op: "err", msg: `${bad} undecodable bytes` } });
  const now = performance.now();
  if (havePower && now - lastRow >= ROW_MS) emitRow(now);
  if (now - lastStats >= 500) stats(now);
}

const REPLACED_CODE = 4001;

function connect() {
  clearTimeout(retryTimer);
  if (!wantOpen) return;
  ws = new WebSocket(url);
  ws.binaryType = "arraybuffer";
  ws.onopen = () => { lastCount = -1; postMessage({ type: "open" }); };
  ws.onmessage = onMessage;
  ws.onclose = (ev) => {
    ws = null;
    // 4001: a newer client took the stream. Reconnecting would make two tabs evict each other forever.
    const replaced = ev.code === REPLACED_CODE;
    if (replaced) wantOpen = false;
    postMessage({ type: "closed", replaced });
    if (wantOpen) retryTimer = setTimeout(connect, 1000);
  };
  ws.onerror = () => {};
}

onmessage = (ev) => {
  const m = ev.data;
  switch (m.cmd) {
    case "connect": url = m.url; wantOpen = true; if (!ws) connect(); break;
    case "close": wantOpen = false; clearTimeout(retryTimer); if (ws) ws.close(); break;
    case "send": if (ws && ws.readyState === 1) ws.send(JSON.stringify(m.msg)); break;
    case "fft": setSize(m.n); break;
    case "reset": gaps = 0; lost = 0; packets = 0; samples = 0; hist = []; lastCount = -1; break;
  }
  if (ws === null && !wantOpen) stats(performance.now());
};
