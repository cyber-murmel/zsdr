/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A big array in PSRAM, placed by the pins in place.h: standalone a static array in the noinit PSRAM section. As an
 * extension of the multiapp host its bss is internal RAM (BANK2), so the host defines the array in PSRAM and the
 * extension finds it by name (multiapp/ext.h, ZSDR_PSRAM_BUF_DEFINE). The host's array is not cleared when the extension loads: nothing may
 * rely on it being zero.
 */

#ifndef ZSDR_WEB_WS_PSRAM_H_
#define ZSDR_WEB_WS_PSRAM_H_

#include <zsdr/zsdr_place.h>

#define WS_PSRAM_BUF(type, name, dims, align) ZSDR_BUF_DEFINE(BULK, type, name, dims, align, NOINIT)

#endif
