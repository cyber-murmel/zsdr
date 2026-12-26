/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What flash_pieces.c needs of the HAL's header of this name.
 */

#pragma once

#include <stdint.h>

typedef int esp_err_t;
typedef struct esp_flash_t esp_flash_t;

#define ESP_OK   0
#define ESP_FAIL (-1)
