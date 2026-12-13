/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Phase and magnitude of a block of I/Q samples, approximate (module polar). The C model is the reference,
 * lib/dsp/polar/polar.c; on a chip with a CORDIC unit (ZDSP_CAP_CORDIC, lib/dsp/polar/polar_cordic.c) the
 * unit computes it. The two do not give the same bits: the bit exact angle of atan2.h stays the one for
 * decoders whose output must not change, this module is for estimates that tolerate the bounds below.
 *
 * Phase is a binary angle like zdsp_atan2_bangle(): 65536 to a turn, -32768 .. 32767 for -pi .. pi (pi itself
 * is -32768 in the reference and 32767 on the CORDIC unit: the same angle to one step). Magnitude is
 * sqrt(i^2 + q^2) in sample units, 0 .. 46341.
 *
 * Bounds, measured by tests/unit/zdsp_ops, suite zdsp_polar (host) and tests/bench/zdsp_kern (board), over the corners,
 * the axes and zero, every sample of the +-300 square, and random samples of the whole int16 plane:
 * - reference phase: at most REF_PHASE_STEPS steps from the exact angle atan2(q, i) (see below);
 * - reference magnitude: the exact sqrt rounded to the nearest integer;
 * - CORDIC phase: at most CORDIC_EXACT_PHASE_STEPS from the exact angle (zdsp_atan2_rad) and, as the bit exact
 *   atan2 is itself off, at most CORDIC_PHASE_STEPS steps from that,
 *   magnitude at most CORDIC_MAGNITUDE_STEPS from the reference (CORDIC_LARGE_MAGNITUDE_STEPS when a part is
 *   above 23169, a sample the unit sees halved). The phase of 0 + j0 is 0 on both.
 */

#ifndef ZDSP_POLAR_H_
#define ZDSP_POLAR_H_

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The bounds in steps (a binary angle step is 360 / 65536 degrees, a magnitude step 1), the measured worst
 * cases with a step of margin: the reference is 41.3 steps from the exact angle (the bit exact atan2's own
 * error, 0.23 degrees), the unit is within one step of the exact angle, so 42 from the bit exact one; the
 * unit's magnitude is the reference's to 0 steps below 23170 and 2 steps above (the halved samples; the bound 3).
 */
#define ZDSP_POLAR_REF_PHASE_STEPS 42
#define ZDSP_POLAR_CORDIC_PHASE_STEPS 43
#define ZDSP_POLAR_CORDIC_MAGNITUDE_STEPS 1
#define ZDSP_POLAR_CORDIC_LARGE_MAGNITUDE_STEPS 3
/* The unit's phase from the exact angle (float arctangent of atan2.h, 0.1 step): 1.45 measured, so 2. */
#define ZDSP_POLAR_CORDIC_EXACT_PHASE_STEPS 2

/*
 * The phase and the magnitude of @p sample_count samples (i[k], q[k]) into @p phase and @p magnitude (both
 * must be given). On a chip with the CORDIC unit this takes the unit, a single shared one, under a mutex for
 * the whole call: concurrent threads wait for each other and nobody else may use or reset the unit. From an
 * interrupt, or with the interrupts off (inside a zdsp_vec_begin() section, say), the call runs the C
 * reference instead (no waiting, no unit). If the unit stops answering the reference finishes the block. The unit is set up (clock, reset, function) by the first
 * call. A block amortises the per call latency; the unit's register access, not its compute, sets the cost
 * (see doc/dev/_chips/03-s31.md for the figures against the bit exact atan2).
 */
void zdsp_polar_run(const int16_t *i, const int16_t *q, int16_t *phase, uint16_t *magnitude,
		    uint32_t sample_count);

/* The reference, and the public name when the build has no CORDIC unit. */
void zdsp_polar_run_c(const int16_t *i, const int16_t *q, int16_t *phase, uint16_t *magnitude,
		      uint32_t sample_count);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_POLAR_H_ */
