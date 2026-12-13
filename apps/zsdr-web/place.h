/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The placement rules of this app (zsdr_place.h), ahead of the SoC's, for its own sources (ZSDR_PLACE_SCOPE=zsdr_web).
 * What the MAC interrupt runs per frame (src/ws_isr.h: the receive hook, the ACK matcher and the sender's ACK intake)
 * stays in IRAM: an instruction cache miss would add to the time in the interrupt. The S31's rule for PACED_EVENT is
 * the flash.
 */
#define ZSDR_PLACE_zsdr_web_PACED_EVENT ZSDR_IRAM

/*
 * The stream's and the ring's big arrays (ws_psram.h). Standalone they are not cleared at boot; as an extension the host
 * defines them in PSRAM and the extension finds them by name.
 */
#ifdef MULTIAPP_NAME
#define ZSDR_PIN_DATA_bufs     ZSDR_PSRAM
#define ZSDR_PIN_DATA_slot_buf ZSDR_PSRAM
#else
#define ZSDR_PIN_DATA_bufs     ZSDR_PSRAM_NOINIT
#define ZSDR_PIN_DATA_slot_buf ZSDR_PSRAM_NOINIT
#endif
