/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Long flash reads in pieces. The flash driver stops both CPUs and the cache for the whole length of one read (the HAL cuts
 * only at 16 KB), and a receive stream has to bridge that from its capture ring. Between two pieces the interrupts that
 * waited run, and so do the threads above the reader. A wrap (CMakeLists.txt) of the HAL call the flash driver makes.
 *
 * A read that fails can leave its first pieces in the buffer (the HAL alone refuses a bad range before it writes any).
 */

#include <zephyr/sys/util.h>

#include <esp_flash.h>

esp_err_t __real_esp_flash_read(esp_flash_t *chip, void *buffer, uint32_t address, uint32_t length);

esp_err_t __wrap_esp_flash_read(esp_flash_t *chip, void *buffer, uint32_t address, uint32_t length)
{
	uint8_t *out = buffer;
	esp_err_t err;

	do {
		const uint32_t piece_bytes = MIN(length, CONFIG_MULTIAPP_FLASH_PIECE_BYTES);

		err = __real_esp_flash_read(chip, out, address, piece_bytes);
		out += piece_bytes;
		address += piece_bytes;
		length -= piece_bytes;
	} while (err == ESP_OK && length > 0U);
	return err;
}
