/* SPDX-License-Identifier: GPL-3.0-or-later */
/* VRT 49.2 input: the packets of one WebSocket message, parsed with libvrt, into the spectrum. */
#ifndef ZSDR_VRT_IN_H
#define ZSDR_VRT_IN_H

#include <stdint.h>

enum vrt_in_mode {
	VRT_IN_ANALYSE, /* samples go to the spectrum */
	VRT_IN_DROP     /* samples are counted as dropped frames */
};

/* Handles every packet of the message. A malformed packet ends the message and counts a parse error. */
void vrt_in_process_message(const uint8_t *bytes, uint32_t length_bytes, enum vrt_in_mode mode);

/* Samples are discarded until a context packet carries this epoch (a failed start also ends the wait). */
void vrt_in_expect_epoch(uint32_t epoch);

/* A local change of the display: counters and the packet counter start over, but a wait for the epoch of an ack
 * in flight goes on, or samples of the old epoch would open the gate early. */
void vrt_in_restart_stream(void);

/* New connection: forget the packet counter and any epoch wait. */
void vrt_in_reset_stream(void);

#endif
