/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Whether the ring sink's block pack on the vector unit (zdsp_pack_planes_shr6, lib/dsp/pack) gave the same
 * bytes as its C model in the check at boot (ubt_pack.c). False before the check and when it failed:
 * the sink then runs the model.
 */

#ifndef UBT_PACK_H_
#define UBT_PACK_H_

#include <stdbool.h>

extern bool ubt_pack_vec;

#endif /* UBT_PACK_H_ */
