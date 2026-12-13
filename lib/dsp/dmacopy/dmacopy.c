/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The model of module dmacopy (include/zdsp/dmacopy.h): memcpy, done in start; wait has nothing to wait for.
 */

#include <errno.h>

#include <zdsp/dmacopy.h>

size_t zdsp_dmacopy_max_bytes_c(void)
{
	return SIZE_MAX;
}

int zdsp_dmacopy_start_c(struct zdsp_dmacopy *copy, void *dst, const void *src, size_t bytes)
{
	memcpy(dst, src, bytes);
	k_sem_init(&copy->done, 1, 1);
	copy->status = 0;
	copy->ended = false;
	return 0;
}

int zdsp_dmacopy_wait_c(struct zdsp_dmacopy *copy, k_timeout_t timeout)
{
	if (!copy->ended) {
		if (k_sem_take(&copy->done, timeout) != 0) {
			return -EAGAIN;
		}
		copy->ended = true;
	}
	return copy->status;
}

int zdsp_dmacopy_abort_c(struct zdsp_dmacopy *copy)
{
	ARG_UNUSED(copy);
	return 0;
}

int zdsp_dmacopy_run_c(void *dst, const void *src, size_t bytes)
{
	memcpy(dst, src, bytes);
	return 0;
}

#if defined(ZDSP_DMACOPY_BACKEND_C)
size_t zdsp_dmacopy_max_bytes(void) ZDSP_ALIAS_OF(zdsp_dmacopy_max_bytes_c);
int zdsp_dmacopy_start(struct zdsp_dmacopy *copy, void *dst, const void *src, size_t bytes)
	ZDSP_ALIAS_OF(zdsp_dmacopy_start_c);
int zdsp_dmacopy_wait(struct zdsp_dmacopy *copy, k_timeout_t timeout) ZDSP_ALIAS_OF(zdsp_dmacopy_wait_c);
int zdsp_dmacopy_abort(struct zdsp_dmacopy *copy) ZDSP_ALIAS_OF(zdsp_dmacopy_abort_c);
int zdsp_dmacopy_run(void *dst, const void *src, size_t bytes) ZDSP_ALIAS_OF(zdsp_dmacopy_run_c);
#endif
