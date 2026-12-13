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

function parseContext(dv, off, h) {
  const c = { count: h.count, changed: false, freqHz: null, rateHz: null, bwHz: null, gain: null,
    epoch: null, failed: false, format: null };
  const cif0 = dv.getUint32(off);
  off += 4;
  c.changed = !!(cif0 >>> 31);
  if (cif0 & 2) off += 4; // CIF1 present: its word follows CIF0, its fields come last
  for (const [bit, words] of CIF0_FIELDS) {
    if (!((cif0 >>> bit) & 1)) continue;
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

// Walk the packets of one WebSocket message. handlers.data({count, sec, ps, trailer, i8, nsamp,
// lost}), handlers.context(ctx). Returns the number of bytes that did not parse (0 when clean).
export function parseMessage(buf, handlers) {
  const dv = new DataView(buf);
  let pos = 0;
  while (pos + 4 <= buf.byteLength) {
    const hdr = dv.getUint32(pos);
    const size = hdr & 0xffff;
    if (size < 2 || pos + 4 * size > buf.byteLength) return buf.byteLength - pos;
    const type = hdr >>> 28, count = (hdr >>> 16) & 15;
    const tsi = (hdr >>> 22) & 3, tsf = (hdr >>> 20) & 3;
    const end = pos + 4 * size;
    let off = pos + 4;
    if (type === TYPE_DATA || type === TYPE_CONTEXT || type === 0 || type === 2 || type === 3) off += 4; // stream id
    if ((hdr >>> 27) & 1) off += 8; // class id
    let sec = 0, ps = 0;
    if (tsi) { sec = dv.getUint32(off); off += 4; }
    if (tsf) { ps = dv.getUint32(off) * 4294967296 + dv.getUint32(off + 4); off += 8; }
    if (type === TYPE_DATA || type === 0) {
      let payEnd = end, trailer = null;
      if ((hdr >>> 26) & 1) { payEnd -= 4; trailer = dv.getUint32(payEnd); }
      const nbytes = Math.max(0, payEnd - off);
      handlers.data({ count, sec, ps, trailer, i8: new Int8Array(buf, off, nbytes), nsamp: nbytes >> 1,
        // sample loss indicator (bit 12) with its enable (bit 24)
        lost: trailer !== null && ((trailer >>> 24) & 1) === 1 && ((trailer >>> 12) & 1) === 1 });
    } else if (type === TYPE_CONTEXT) {
      handlers.context(parseContext(dv, off, { count }));
    }
    pos = end;
  }
  return buf.byteLength - pos;
}
