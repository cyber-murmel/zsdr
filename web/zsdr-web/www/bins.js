// SPDX-License-Identifier: GPL-3.0-or-later
// The one mapping between display bins, fractions of the span and frequency. Bin s of n spans the fractions
// [s / n, (s + 1) / n) and its centre, (s + 0.5) / n, is the frequency of that bin: (s - n / 2) * rate / n
// from the tuned frequency. The GLSL of the spectrum (vertex at the centre) and the waterfall (texel floor(f * n))
// follow the same rule.
export function bin_center_fraction(bin, bins) {
  return (bin + 0.5) / bins;
}

export function bin_at_fraction(fraction, bins) {
  return Math.min(bins - 1, Math.max(0, Math.floor(fraction * bins)));
}

// signal: {center_hz, rate_hz, bins}
export function hz_at_fraction(signal, fraction) {
  return signal.center_hz + (fraction * signal.bins - signal.bins / 2 - 0.5) * signal.rate_hz / signal.bins;
}
