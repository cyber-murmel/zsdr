/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Plane copy (module copy), kernels lib/dsp/copy/copy_s3pie.S (S3) and copy_p4pie.S (P4), C model copy.c.
 */

#ifndef ZDSP_COPY_H_
#define ZDSP_COPY_H_

#include <zdsp/zdsp.h>

#ifdef __cplusplus
extern "C" {
#endif

/* n blocks of 8 samples of two planes (16 byte aligned) to the history and its mirror 512 on. */
void zdsp_copy_mirror(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);

/* The C model, bit for bit the kernel (and the public name when the build has no kernel). */
void zdsp_copy_mirror_c(const int16_t *si, const int16_t *sq, int16_t *di, int16_t *dq, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif /* ZDSP_COPY_H_ */
