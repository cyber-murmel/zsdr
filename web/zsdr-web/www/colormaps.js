// SPDX-License-Identifier: GPL-3.0-or-later
// Colormaps as control points; the waterfall shader looks them up in a 256 entry texture.

const STOPS = {
  turbo: [[0, 0x30, 0x12, 0x3b], [0.2, 0x40, 0x8f, 0xf8], [0.4, 0x1a, 0xe4, 0xb6], [0.6, 0xa4, 0xfc, 0x3c],
    [0.8, 0xfa, 0xba, 0x39], [0.92, 0xe3, 0x45, 0x0a], [1, 0x7a, 0x04, 0x03]],
  viridis: [[0, 0x44, 0x01, 0x54], [0.25, 0x3b, 0x52, 0x8b], [0.5, 0x21, 0x91, 0x8c], [0.75, 0x5e, 0xc9, 0x62],
    [1, 0xfd, 0xe7, 0x25]],
  fire: [[0, 0, 0, 0], [0.3, 0x60, 0x00, 0x80], [0.55, 0xd0, 0x30, 0x20], [0.8, 0xff, 0xc0, 0x20], [1, 0xff, 0xff, 0xff]],
  gray: [[0, 0, 0, 0], [1, 255, 255, 255]],
};

export const COLORMAP_NAMES = Object.keys(STOPS);
export const COLORMAP_ENTRIES = 256;

function interpolate_stops(stops, position) {
  let upper = 1;
  while (upper < stops.length - 1 && stops[upper][0] < position) upper++;
  const [lower_position, ...lower_rgb] = stops[upper - 1];
  const [upper_position, ...upper_rgb] = stops[upper];
  const blend = Math.min(1, Math.max(0, (position - lower_position) / (upper_position - lower_position)));
  return lower_rgb.map((value, i) => value + (upper_rgb[i] - value) * blend);
}

// RGBA bytes, 256 entries.
export function build_colormap(name) {
  const stops = STOPS[name] || STOPS.turbo;
  const bytes = new Uint8Array(COLORMAP_ENTRIES * 4);
  for (let i = 0; i < COLORMAP_ENTRIES; i++) {
    const rgb = interpolate_stops(stops, i / (COLORMAP_ENTRIES - 1));
    bytes.set([rgb[0], rgb[1], rgb[2], 255], 4 * i);
  }
  return bytes;
}
