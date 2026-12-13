/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vector unit's begin and end without a vector unit: nothing to take, nothing to give back; and the
 * self test's model.
 */

#include <zdsp/zdsp.h>

unsigned int zdsp_vec_begin_c(void)
{
	return 0;
}

void zdsp_vec_end_c(unsigned int key)
{
	(void)key;
}

#if defined(CONFIG_ZDSP_CORE_SMOKE)
void zdsp_core_smoke_c(int16_t *out, const int16_t *input)
{
	memcpy(out, input, 8U * sizeof(int16_t));
}
#endif

#if defined(ZDSP_CORE_BACKEND_C)
unsigned int zdsp_vec_begin(void) ZDSP_ALIAS_OF(zdsp_vec_begin_c);
void zdsp_vec_end(unsigned int key) ZDSP_ALIAS_OF(zdsp_vec_end_c);
#if defined(CONFIG_ZDSP_CORE_SMOKE)
void zdsp_core_smoke(int16_t *out, const int16_t *input) ZDSP_ALIAS_OF(zdsp_core_smoke_c);
#endif
#endif
