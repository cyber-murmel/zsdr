/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * `sflrc cal` is app_cal.c of lib/app_common; cal.c binds it to main.c, which declares here what
 * it offers.
 */

#ifndef FLRC_CAL_H_
#define FLRC_CAL_H_

#include <stdbool.h>

/* zsdr_init() has run (the radio comes up on first use, main.c). */
bool flrc_app_radio_started(void);

#endif /* FLRC_CAL_H_ */
