/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Placement of the code the MAC interrupt runs (the receive hook, the ACK matcher and the sender's ACK intake):
 * internal RAM like the driver's receive path (CONFIG_ETH_DWMAC_TX_RAMFUNC), so that an instruction cache miss never
 * adds to the time in the interrupt. It is the category PACED_EVENT (an ACK burst), which the app's rule (place.h)
 * puts in IRAM for this app's sources (ZSDR_PLACE_SCOPE). WS_ISR_FN(fn) stands before the definition of function fn.
 * Empty in the unit tests and without the ISR ACK path.
 */
#ifndef ZSDR_WEB_WS_ISR_H_
#define ZSDR_WEB_WS_ISR_H_

#if defined(CONFIG_ZSDR_WEB_RING_ISR_ACK) && defined(CONFIG_SOC_FAMILY_ESPRESSIF_ESP32)
#include <zsdr/zsdr_place.h>
#define WS_ISR_FN(fn) ZSDR_CODE(PACED_EVENT, fn)
#else
#define WS_ISR_FN(fn)
#endif

/*
 * The sender's per-frame path (rt_poll, the frame stamp, the hand-over to the link, the thread's loop): category
 * PACED_CHUNK, which the SoC's rules (lib/zsdr/place/esp32s31.h) put in IRAM. The cache misses of a flash-resident path cost per
 * frame what the 20 MS/s stream does not have to spare. WS_SEND_FN(fn) stands before the definition of function fn.
 */
#if defined(CONFIG_SOC_FAMILY_ESPRESSIF_ESP32)
#include <zsdr/zsdr_place.h>
#define WS_SEND_FN(fn) ZSDR_CODE(PACED_CHUNK, fn)
#else
#define WS_SEND_FN(fn)
#endif

#endif
