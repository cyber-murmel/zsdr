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
 * Tagged: ring_entry, ring_entry_ncm (the loops, with what the compiler inlined into them: build_burst, close_round,
 * link_send, link_tx_free, the frame build), rt_poll, rt_reap, tf_stamp, ring_ncm_send. Left out, so in the flash (the
 * .text of the module, 878 bytes together; measured on the web image): the pool functions rt_poll calls through the
 * sender->ops pointers (ops_peek, ops_pop, ops_release, ops_tx_begin, which call rs_peek, rs_pop, rs_acked,
 * rs_tx_begin), rs_tx_done (the MAC's completion), rt_set_rcv, rt_wait_ms and drop_filter (a clone, .constprop.0).
 * Each can cost a cache miss per frame once the radio thread displaced its line; whether that is worth the IRAM is
 * decided by the budget, not here.
 * Only with the USB sender (CONFIG_ZSDR_WEB_RING_NCM): the standalone image has Ethernet alone, and its build refuses
 * code in IRAM that calls the flash (scripts/place/isr_calls.py), which this path does by the choice above.
 */
#if defined(CONFIG_ZSDR_WEB_RING_NCM) && defined(CONFIG_SOC_FAMILY_ESPRESSIF_ESP32)
#include <zsdr/zsdr_place.h>
#define WS_SEND_FN(fn) ZSDR_CODE(PACED_CHUNK, fn)
#else
#define WS_SEND_FN(fn)
#endif

#endif
