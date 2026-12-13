// SPDX-License-Identifier: GPL-3.0-or-later
// VITA 49.2 parser for the packets of apps/vrt_49_2 (big endian 32 bit words), as
// apps/vrt_49_2/gnuradio/fake_vrt.py and vrt_source.py produce and read them.
// Header: type 31..28, class id 27, trailer 26, TSI 23..22, TSF 21..20, count 19..16, size 15..0.

export const TYPE_DATA = 1, TYPE_CONTEXT = 4;
const Q20 = 1048576;

// 64 bit signed Q44.20 field to a number (Hz).
function q20(dv, off) {
  return (dv.getInt32(off) * 4294967296 + dv.getUint32(off + 4)) / Q20;
}

// CIF0 fields before bit 15, in order, as [bit, words]. Bit 31 (change) has no data.
const CIF0_FIELDS = [[30, 1], [29, 2], [28, 2], [27, 2], [26, 2], [25, 2], [24, 1], [23, 1], [22, 1],
  [21, 2], [20, 2], [19, 1], [18, 1], [17, 2], [16, 1], [15, 2]];

class Short extends Error {}

// Every read is checked against the end of its packet: a malformed packet throws Short, which
// parseMessage turns into an error count. Nothing else leaves this module.
function need(off, n, end) {
  if (off < 0 || off + n > end) throw new Short();
}

function parseContext(dv, off, end, h) {
  const c = { count: h.count, changed: false, freqHz: null, rateHz: null, bwHz: null, gain: null,
    epoch: null, failed: false, format: null };
  need(off, 4, end);
  const cif0 = dv.getUint32(off);
  off += 4;
  c.changed = !!(cif0 >>> 31);
  if (cif0 & 2) { need(off, 4, end); off += 4; } // CIF1 present: its word follows CIF0, its fields come last
  for (const [bit, words] of CIF0_FIELDS) {
    if (!((cif0 >>> bit) & 1)) continue;
    need(off, 4 * words, end);
    switch (bit) {
      case 29: c.bwHz = q20(dv, off); break;
      case 27: c.freqHz = q20(dv, off); break;
      case 23: c.gain = dv.getInt16(off + 2) / 128; break; // stage 1, Q9.7
      case 21: c.rateHz = q20(dv, off); break;
      case 16: {
        const w = dv.getUint32(off);
        c.epoch = w & 0xff;
        c.failed = !!((w >>> 30) & 1) && !((w >>> 18) & 1);
        break;
      }
      case 15: c.format = dv.getUint32(off); break;
    }
    off += 4 * words;
  }
  return c;
}

// Parse one packet at pos into an event {kind, ...}, or null for a type that is skipped.
function parsePacket(buf, dv, pos, end, hdr) {
  const type = hdr >>> 28, count = (hdr >>> 16) & 15;
  const tsi = (hdr >>> 22) & 3, tsf = (hdr >>> 20) & 3;
  let off = pos + 4;
  if (type === TYPE_DATA || type === TYPE_CONTEXT || type === 0 || type === 2 || type === 3) {
    need(off, 4, end); off += 4; // stream id
  }
  if ((hdr >>> 27) & 1) { need(off, 8, end); off += 8; } // class id
  let sec = 0, ps = 0;
  if (tsi) { need(off, 4, end); sec = dv.getUint32(off); off += 4; }
  if (tsf) { need(off, 8, end); ps = dv.getUint32(off) * 4294967296 + dv.getUint32(off + 4); off += 8; }
  if (type === TYPE_DATA || type === 0) {
    let payEnd = end, trailer = null;
    if ((hdr >>> 26) & 1) { need(off, 4, end); payEnd -= 4; trailer = dv.getUint32(payEnd); }
    if (payEnd < off) throw new Short();
    const nbytes = payEnd - off;
    return { kind: "data", d: { count, sec, ps, trailer, i8: new Int8Array(buf, off, nbytes), nsamp: nbytes >> 1,
      // sample loss indicator (bit 12) with its enable (bit 24)
      lost: trailer !== null && ((trailer >>> 24) & 1) === 1 && ((trailer >>> 12) & 1) === 1 } };
  }
  if (type === TYPE_CONTEXT) return { kind: "context", c: parseContext(dv, off, end, { count }) };
  return null;
}

// Walk the packets of one WebSocket message. handlers.data({count, sec, ps, trailer, i8, nsamp,
// lost}), handlers.context(ctx). Returns the number of bytes that did not parse (0 when clean).
// A message with a malformed packet is skipped whole (no handler runs) and counts as an error.
export function parseMessage(buf, handlers) {
  const dv = new DataView(buf);
  const events = [];
  let pos = 0;
  try {
    while (pos + 4 <= buf.byteLength) {
      const hdr = dv.getUint32(pos);
      const size = hdr & 0xffff;
      if (size < 2 || pos + 4 * size > buf.byteLength) return buf.byteLength - pos;
      const ev = parsePacket(buf, dv, pos, pos + 4 * size, hdr);
      if (ev) events.push(ev);
      pos += 4 * size;
    }
  } catch (e) {
    if (e instanceof Short) return buf.byteLength - pos;
    throw e;
  }
  if (pos < buf.byteLength) return buf.byteLength - pos; // a tail shorter than a header
  for (const ev of events) {
    if (ev.kind === "data") handlers.data(ev.d);
    else handlers.context(ev.c);
  }
  return 0;
}
