/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The power sum of pow_s3pie.S in C, bit for bit (see rs.c).
 */

#include <zdsp/pow.h>
#include <zsdr/zsdr_place.h>

ZSDR_CODE(PACED_SAMPLE, zdsp_pow_sum_c)
uint32_t zdsp_pow_sum_c(const int16_t *spectrum, uint32_t bin_count)
{
	uint64_t power_sum = 0;

	for (uint32_t k = 0; k < 2U * bin_count; k++) {
		power_sum += (uint64_t)((int32_t)spectrum[k] * spectrum[k]);
	}
	return power_sum > 0x7FFFFFFFULL ? 0x7FFFFFFFU : (uint32_t)power_sum;
}

#if defined(ZDSP_POW_BACKEND_C)
uint32_t zdsp_pow_sum(const int16_t *x, uint32_t n) ZDSP_ALIAS_OF(zdsp_pow_sum_c);
#endif
