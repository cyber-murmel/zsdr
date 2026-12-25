/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The system timer lock in IRAM. k_sem_give() on a thread that waits with a timeout reprograms the system timer
 * (timer_core_arm), which takes the esp_timer lock: the receive interrupt would call into the flash there. The SoC's
 * script places this file in IRAM only with CONFIG_ESP32_PM_SLP_IRAM_OPT.
 * A list of zsdr_place_foreign(ZSDR_IRAM ...). No bare .text pattern: the file has no such section.
 */
*libzephyr.a:esp_timer_impl_common.*(.literal .literal.* .text.*)
