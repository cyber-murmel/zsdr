/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Memory to memory copy that the CPU need not wait for (module dmacopy). The C model is memcpy; on a chip
 * with a GDMA channel (ZDSP_CAP_GDMA_M2M, lib/dsp/dmacopy/dmacopy_gdma.c) a copy runs on the channel while
 * the CPU does other work. A copy is started, then waited for:
 *
 *     struct zdsp_dmacopy copy;
 *     zdsp_dmacopy_start(&copy, dst, src, bytes);
 *     ... work that touches neither buffer ...
 *     zdsp_dmacopy_wait(&copy, K_FOREVER);
 *
 * Rules of the channel backend (CONFIG_ZDSP_DMACOPY_GDMA; the model has none of them: it copies in start and
 * wait returns at once):
 * - Thread context only (from an interrupt: -EPERM). One channel, one copy at a time: start of a second copy
 *   waits until the first has ended (the channel frees itself at the end, whether or not the first is waited
 *   for), at most CONFIG_ZDSP_DMACOPY_BUSY_MS, then -EBUSY.
 * - Source and destination must not overlap. Neither buffer may be touched between start and the end of the
 *   copy (the source may be read).
 * - Internal RAM only, both buffers: flash, external RAM and anything else make start fail with -EINVAL (the
 *   cache maintenance of the driver is right for internal RAM only, and the controller reaches external RAM
 *   only by a path this module does not set up). Source, destination and size need ZDSP_DMACOPY_ALIGN bytes
 *   of alignment (-EINVAL otherwise). Size is up to zdsp_dmacopy_max_bytes() (-EFBIG above it);
 *   zdsp_dmacopy_run() splits larger copies and copies the part of the size past the last multiple of
 *   ZDSP_DMACOPY_ALIGN by memcpy.
 * - Caches: the DMA driver writes the source's cache lines back before the copy and invalidates the
 *   destination's before and after it, and the edge lines the destination shares with other data are written
 *   back first. A buffer that is cache line aligned in address and size is the cheap case.
 * - Copies below ZDSP_DMACOPY_MIN_BYTES (CONFIG_ZDSP_DMACOPY_MIN_BYTES, the measured break-even) are done
 *   by memcpy in start, with the same rules for the caller.
 * - The channel pair (CONFIG_ZDSP_DMACOPY_PAIR) belongs to the module: no peripheral and not zsdr_dma or the
 *   diagnostic captures may use it (Kconfig keeps the last out). The app opts in by CONFIG_ZDSP_DMACOPY_GDMA
 *   and by enabling the controller's devicetree node.
 * A struct zdsp_dmacopy may be started again once its copy ended (wait returned something but -EAGAIN, or
 * abort returned), not before. One thread waits for a copy. A copy that has ended stays ended: later waits
 * return its result at once.
 */

#ifndef ZDSP_DMACOPY_H_
#define ZDSP_DMACOPY_H_

#include <zephyr/kernel.h>

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(CONFIG_ZDSP_DMACOPY_GDMA) && !defined(CONFIG_ZDSP_DMACOPY_FORCE_C)
#define ZDSP_DMACOPY_ON_CHANNEL 1
#define ZDSP_DMACOPY_ALIGN CONFIG_ZDSP_CAP_GDMA_M2M_ALIGN
#define ZDSP_DMACOPY_MIN_BYTES CONFIG_ZDSP_DMACOPY_MIN_BYTES
#else
#define ZDSP_DMACOPY_ON_CHANNEL 0
#define ZDSP_DMACOPY_ALIGN 1
#define ZDSP_DMACOPY_MIN_BYTES 0
#endif

/* The state of one copy; the caller owns it from start until the copy ended. */
struct zdsp_dmacopy {
	struct k_sem done;
	int status;
	bool ended;
};

/* The largest size of one zdsp_dmacopy_start(). */
size_t zdsp_dmacopy_max_bytes(void);

/* Starts the copy of @p bytes from @p src to @p dst. 0, or -EINVAL (alignment, memory), -EFBIG (size), -EPERM
 * (from an interrupt), -EBUSY (the channel did not free in time: zdsp_dmacopy_abort() its copy), or the
 * driver's error. */
int zdsp_dmacopy_start(struct zdsp_dmacopy *copy, void *dst, const void *src, size_t bytes);

/* Waits for the copy: 0 when it is done, -ECANCELED when zdsp_dmacopy_abort() ended it, -EAGAIN when @p timeout
 * passed (the copy still runs: wait again, or abort it). Returns the same result again once it has one. The
 * channel reports no errors of its own for a memory to memory copy: a copy that never ends is a timeout. */
int zdsp_dmacopy_wait(struct zdsp_dmacopy *copy, k_timeout_t timeout);

/* Stops the copy if it still runs and frees the channel: the destination holds an unknown part of the copy and
 * wait returns -ECANCELED. A copy that has ended is left alone (0 either way). Thread context only (-EPERM). */
int zdsp_dmacopy_abort(struct zdsp_dmacopy *copy);

/* The whole copy: start and wait, in pieces of zdsp_dmacopy_max_bytes(). 0 or the error of the first piece
 * (-ETIMEDOUT when a piece did not end in CONFIG_ZDSP_DMACOPY_BUSY_MS: aborted); a source or destination not
 * aligned (or outside internal RAM) fails with -EINVAL before anything is copied. */
int zdsp_dmacopy_run(void *dst, const void *src, size_t bytes);

/* The model (memcpy), and the public names when the build has no channel. */
size_t zdsp_dmacopy_max_bytes_c(void);
int zdsp_dmacopy_start_c(struct zdsp_dmacopy *copy, void *dst, const void *src, size_t bytes);
int zdsp_dmacopy_wait_c(struct zdsp_dmacopy *copy, k_timeout_t timeout);
int zdsp_dmacopy_abort_c(struct zdsp_dmacopy *copy);
int zdsp_dmacopy_run_c(void *dst, const void *src, size_t bytes);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_DMACOPY_H_ */
