/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The CORDIC backend of module polar (include/zdsp/polar.h). The unit's phase function in register mode with
 * Q15 arguments and results: one write of the packed pair (i low, q high), one start, and one read of the
 * packed result (phase low, magnitude high) per sample. Measured on the board (probe, 2026-12-13):
 * - the phase result is an int16 binary angle already (angle / pi in Q15), 65536 to a turn; +pi comes as 32767;
 * - the magnitude is 16 bits and saturates at 32767: samples with a part above 23169 may have a magnitude above
 *   that, so they go in halved and the magnitude comes out doubled;
 * - 3 iterations (the unit's PRES field, 3) are enough, 4 and 5 give the same bits, 6 and more return a zero
 *   magnitude (the unit's own limit), 0 .. 2 are coarser;
 * - the phase of 0 + j0 is arbitrary (unit): the magnitude is 0 only for it, and sets the phase to 0;
 * - the ready flag (res_rdy_flag) covers both results at 3 iterations; the all-ready flag only comes in DMA mode.
 * Unit setup is once, by the first call, under the same mutex as the run.
 */

#include <stdbool.h>

#include <zephyr/kernel.h>

#include <hal/cordic_ll.h>

#include <zdsp/polar.h>

#define CORDIC_ITERATIONS 3U
/* A part of the sample above this can give a magnitude that does not fit the unit's Q15 result. */
#define CORDIC_HALVE_ABOVE 23169
#define CORDIC_MAGNITUDE_SHIFT 16U
#define CORDIC_PHASE_MASK 0xFFFFU
/* A sample takes about 100 cycles; this many polls of the flag (30 cycles each) is far beyond any healthy wait. */
#define CORDIC_POLL_LIMIT 1000U

static K_MUTEX_DEFINE(cordic_lock);
/* Set by the first call; assumes nothing else resets or reconfigures the unit (see polar.h). */
static bool cordic_configured;

static void cordic_configure(cordic_dev_t *unit)
{
	cordic_ll_enable_bus_clock(true);
	cordic_ll_enable_clock(true);
	cordic_ll_set_clock_source(CORDIC_CLK_SRC_PLL_F160M);
	cordic_ll_reset_module_register();
	cordic_ll_set_calculate_function(unit, ESP_CORDIC_FUNC_PHASE);
	cordic_ll_set_calculate_mode(unit, CORDIC_LL_MODE_REG);
	cordic_ll_set_calculate_precision(unit, CORDIC_ITERATIONS);
	cordic_ll_set_calculate_scale(unit, 0);
	/* two results (phase, magnitude) packed in the one result register, two arguments in the one argument register */
	cordic_ll_set_calculate_result_number(unit, 2);
	cordic_ll_set_calculate_argument_number(unit, 2);
	cordic_ll_set_calculate_result_format(unit, ESP_CORDIC_FORMAT_Q15);
	cordic_ll_set_calculate_argument_format(unit, ESP_CORDIC_FORMAT_Q15);
	cordic_configured = true;
}

static ALWAYS_INLINE int32_t abs_value(int32_t value)
{
	return value < 0 ? -value : value;
}

/* One sample through the unit; the halving of a large sample is the caller's, as is the doubling of its magnitude. */
static ALWAYS_INLINE bool cordic_polar(cordic_dev_t *unit, int32_t real, int32_t imag, uint32_t *result)
{
	cordic_ll_set_calculate_argument_1(unit, (uint32_t)(uint16_t)real | ((uint32_t)(uint16_t)imag << 16));
	cordic_ll_start_calculate(unit);
	for (uint32_t polls = 0; !cordic_ll_is_calculate_result_ready(unit); polls++) {
		if (polls == CORDIC_POLL_LIMIT) {
			return false;
		}
	}
	*result = cordic_ll_get_calculate_result_1(unit);
	return true;
}

/* False when the unit did not answer. */
static bool polar_sample(cordic_dev_t *unit, int32_t real, int32_t imag, int16_t *phase,
			 uint16_t *magnitude)
{
	const bool halve = abs_value(real) > CORDIC_HALVE_ABOVE || abs_value(imag) > CORDIC_HALVE_ABOVE;
	uint32_t result;
	uint32_t magnitude_raw;

	if (halve) {
		real = (real + 1) >> 1;
		imag = (imag + 1) >> 1;
	}
	if (!cordic_polar(unit, real, imag, &result)) {
		return false;
	}
	magnitude_raw = result >> CORDIC_MAGNITUDE_SHIFT;
	*magnitude = (uint16_t)(halve ? magnitude_raw << 1 : magnitude_raw);
	*phase = magnitude_raw == 0U ? 0 : (int16_t)(result & CORDIC_PHASE_MASK);
	return true;
}

/* An interrupt or a section with the interrupts off must not wait for the lock or share the unit: the model. */
static bool unit_usable_here(void)
{
	unsigned int key;
	bool unlocked;

	if (k_is_in_isr()) {
		return false;
	}
	key = arch_irq_lock();
	unlocked = arch_irq_unlocked(key);
	arch_irq_unlock(key);
	return unlocked;
}

void zdsp_polar_run(const int16_t *i, const int16_t *q, int16_t *phase, uint16_t *magnitude,
		    uint32_t sample_count)
{
	cordic_dev_t *const unit = CORDIC_LL_GET_HW();
	uint32_t done = 0;

	if (!unit_usable_here()) {
		zdsp_polar_run_c(i, q, phase, magnitude, sample_count);
		return;
	}
	k_mutex_lock(&cordic_lock, K_FOREVER);
	if (!cordic_configured) {
		cordic_configure(unit);
	}
	while (done < sample_count && polar_sample(unit, i[done], q[done], &phase[done], &magnitude[done])) {
		done++;
	}
	if (done < sample_count) {
		/* the unit stopped answering: the model finishes the block, the next call sets the unit up again */
		cordic_configured = false;
		zdsp_polar_run_c(i + done, q + done, phase + done, magnitude + done, sample_count - done);
	}
	k_mutex_unlock(&cordic_lock);
}
