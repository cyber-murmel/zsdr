/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The web build (CONFIG_MULTIAPP_WEB) has no osmosdr and no USB class of the SDR (its USB device is the network only): what the host asks the SDR's USB class
 * (src/osmosdr.c) answers "no class, no transfers". A ring that runs is then always a stream (src/netsvc.c).
 */

#include <stdbool.h>
#include <stdint.h>

#include "apps.h"

bool usb_sdr_enabled(void);

int multiapp_osmosdr_drop(void)
{
	return 0;
}

uint32_t multiapp_osmosdr_last_in_ms(void)
{
	return 0;
}

uint32_t multiapp_osmosdr_last_ctl_ms(void)
{
	return 0;
}

bool usb_sdr_enabled(void)
{
	return false;
}
