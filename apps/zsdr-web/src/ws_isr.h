/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Placement of the code the MAC interrupt runs (the receive hook, the ACK matcher and the sender's ACK intake):
 * internal RAM like the driver's receive path (CONFIG_ETH_DWMAC_TX_RAMFUNC), so that an instruction cache miss never
 * adds to the time in the interrupt. Empty in the unit tests and without the ISR ACK path.
 */
#ifndef ZSDR_WEB_WS_ISR_H_
#define ZSDR_WEB_WS_ISR_H_

#if defined(CONFIG_ZSDR_WEB_RING_ISR_ACK) && defined(CONFIG_SOC_FAMILY_ESPRESSIF_ESP32)
#include <esp_attr.h>
#define WS_ISR_FN IRAM_ATTR
#else
#define WS_ISR_FN
#endif

#endif
