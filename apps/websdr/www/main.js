// SPDX-License-Identifier: GPL-3.0-or-later
// UI: controls, status line, spectrum and waterfall. All sample work happens in worker.js.
const $ = (id) => document.getElementById(id);
const DB_MIN = -110, DB_MAX = -10;

const stats = window.websdrStats = { msps: 0, gaps: 0, lost: 0, buffered: 0, fftMs: 0, rows: 0, fftN: 1024,
  open: false, replaced: false, ctx: null, peakBin: -1, peakDb: -200, proto: null, error: null, running: true };
let info = null, worker = null, running = true, wsUrl = null;

const spec = $("spectrum"), sctx = spec.getContext("2d");
const wf = $("waterfall"), wctx = wf.getContext("2d");
const palette = new Uint8ClampedArray(256 * 3);
for (let i = 0; i < 256; i++) { // black, blue, red, yellow, white
  const t = i / 255;
  palette[3 * i] = Math.min(255, Math.max(0, (t - 0.3) * 600));
  palette[3 * i + 1] = Math.min(255, Math.max(0, (t - 0.6) * 640));
  palette[3 * i + 2] = Math.min(255, t * 400 * (t < 0.3 ? 1 : 0.6) + (t > 0.85 ? (t - 0.85) * 1700 : 0));
}

function status(text, err) {
  $("status").textContent = text;
  $("status").className = err ? "err" : "";
  stats.error = err ? text : null;
}

function showStatus() {
  const c = stats.ctx;
  const ctxText = c ? `${(c.freqHz / 1e6).toFixed(3)} MHz, ${(c.rateHz / 1e6).toFixed(3)} MS/s, gain ${c.gain === null || c.gain < 0 ? "auto" : c.gain} dB, epoch ${c.epoch}${c.failed ? " (FAILED)" : ""}` : "no context yet";
  if (stats.replaced) {
    status("stream taken over by another client", true);
    return;
  }
  status(`${stats.open ? (running ? "streaming" : "stopped") : "reconnecting"} | board ${ctxText}\n` +
    `rx ${stats.msps.toFixed(3)} MS/s | gaps ${stats.gaps} | sample loss ${stats.lost} | ws buffered ${stats.buffered} B | FFT ${stats.fftMs.toFixed(3)} ms (${stats.fftN})`, c && c.failed);
}

function drawRow(row) {
  const n = row.length, W = spec.width, H = spec.height;
  let peak = 0;
  for (let i = 1; i < n; i++) if (row[i] > row[peak]) peak = i;
  stats.peakBin = peak; stats.peakDb = row[peak]; stats.rows++;
  const yOf = (db) => H - Math.min(1, Math.max(0, (db - DB_MIN) / (DB_MAX - DB_MIN))) * H;
  sctx.fillStyle = "#000"; sctx.fillRect(0, 0, W, H);
  sctx.strokeStyle = "#3c6"; sctx.beginPath();
  const img = wctx.createImageData(wf.width, 1);
  for (let x = 0; x < W; x++) {
    const a = Math.floor(x * n / W), b = Math.max(a + 1, Math.floor((x + 1) * n / W));
    let m = -200; for (let i = a; i < b; i++) if (row[i] > m) m = row[i];
    if (x === 0) sctx.moveTo(x, yOf(m)); else sctx.lineTo(x, yOf(m));
    const idx = Math.round(255 * Math.min(1, Math.max(0, (m - DB_MIN) / (DB_MAX - DB_MIN))));
    img.data[4 * x] = palette[3 * idx]; img.data[4 * x + 1] = palette[3 * idx + 1];
    img.data[4 * x + 2] = palette[3 * idx + 2]; img.data[4 * x + 3] = 255;
  }
  sctx.stroke();
  wctx.drawImage(wf, 0, 0, wf.width, wf.height - 1, 0, 1, wf.width, wf.height - 1);
  wctx.putImageData(img, 0, 0);
}

// The controls show what the board reports in its context packets (a change of the settings, or the first
// context of the connection), except the one the user is editing.
let ctxSeen = false;
function reflect(c) {
  const set = (id, v) => { const el = $(id); if (document.activeElement !== el && v !== null) el.value = v; };
  if (c.freqHz !== null) set("freq", String(+(c.freqHz / 1e6).toFixed(6)));
  if (c.rateHz !== null && [...$("rate").options].some((o) => o.value === String(Math.round(c.rateHz)))) {
    set("rate", String(Math.round(c.rateHz)));
  }
  const g = c.gain === null || c.gain < 0 ? "auto" : String(Math.round(c.gain));
  if ([...$("gain").options].some((o) => o.value === g)) set("gain", g);
}

function send(msg) { worker.postMessage({ cmd: "send", msg }); }
function sendSettings() {
  send({ op: "tune", hz: Math.round(parseFloat($("freq").value) * 1e6) });
  send({ op: "rate", sps: parseInt($("rate").value, 10) });
  const g = $("gain").value;
  send({ op: "gain", db: g === "auto" ? "auto" : parseInt(g, 10) });
}

async function init() {
  try {
    info = await (await fetch("/info")).json();
  } catch (e) { status("cannot read /info: " + e, true); return; }
  stats.proto = info.proto;
  if (String(info.proto).split(".")[0] !== "1") {
    status(`board speaks protocol ${info.proto}, this app needs 1.x: update the firmware (${info.fw})`, true);
    return;
  }
  $("board").textContent = `${info.board} fw ${info.fw}`;
  for (const r of info.rates) $("rate").add(new Option((r / 1e6) + " MS/s", r, false, r === 1250000));
  for (const g of info.gains) $("gain").add(new Option(g === "auto" ? "auto" : g + " dB", g));
  $("freq").min = info.freq_min_hz / 1e6; $("freq").max = info.freq_max_hz / 1e6;
  if (!$("rate").value || !info.rates.includes(1250000)) $("rate").selectedIndex = 0;

  worker = new Worker("worker.js", { type: "module" });
  worker.onmessage = ({ data: m }) => {
    switch (m.type) {
      case "row": drawRow(m.row); break;
      case "ctx": stats.ctx = m.ctx; if (m.ctx.changed || !ctxSeen) reflect(m.ctx); ctxSeen = true; break;
      case "stats": Object.assign(stats, { msps: m.msps, gaps: m.gaps, lost: m.lost, buffered: m.buffered,
        fftMs: m.fftMs || stats.fftMs, fftN: m.fftN, open: m.open }); showStatus(); break;
      case "open": stats.open = true; stats.replaced = false; $("reconnect").hidden = true; sendSettings(); if (running) send({ op: "start" }); break;
      case "closed": stats.open = false; ctxSeen = false; stats.replaced = m.replaced; $("reconnect").hidden = !m.replaced; showStatus(); break;
      case "ctl": if (m.msg.op === "err") status("board: " + m.msg.msg, true); break;
    }
  };
  const proto = location.protocol === "https:" ? "wss:" : "ws:";
  wsUrl = `${proto}//${location.host}/iq`;
  worker.postMessage({ cmd: "connect", url: wsUrl });
}

$("reconnect").onclick = () => worker.postMessage({ cmd: "connect", url: wsUrl });

$("freq").onchange = () => worker && send({ op: "tune", hz: Math.round(parseFloat($("freq").value) * 1e6) });
$("rate").onchange = () => { worker.postMessage({ cmd: "reset" }); send({ op: "rate", sps: parseInt($("rate").value, 10) }); };
$("gain").onchange = () => { const g = $("gain").value; send({ op: "gain", db: g === "auto" ? "auto" : parseInt(g, 10) }); };
$("fftn").onchange = () => worker.postMessage({ cmd: "fft", n: parseInt($("fftn").value, 10) });
$("startstop").onclick = () => {
  running = stats.running = !running;
  $("startstop").textContent = running ? "Stop" : "Start";
  send({ op: running ? "start" : "stop" });
};
$("startstop").textContent = "Stop";
init();
