/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * `sflrc cal`: the crystal correction shell of lib/app_common (app_cal.c). This app has no live
 * receiver, so only show, set and clear apply.
 */

#include "app_cal.h"
#include "cal.h"

static const struct app_cal_ops flrc_cal_ops = {
	.radio_started = flrc_app_radio_started,
};

APP_CAL_BIND(&flrc_cal_ops);
