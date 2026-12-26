/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Long flash reads in pieces. The flash driver stops both CPUs and the cache for the whole length of one read (the HAL cuts
 * only at 16 KB), and a receive stream has to bridge that from its capture ring. Between two pieces the interrupts that
 * waited run, and so do the threads above the reader. A wrap (CMakeLists.txt) of the HAL call the flash driver makes.
 *
 * The gap between two pieces is for the other CPU: without it the next piece parks that CPU again before it has taken the
 * interrupt that waited. The 16 pieces of a 4 KB read then kept the capture ring's interrupt away for 980 us, longer than the
 * ring holds at 40 MS/s (820 us), and no stream could start during a download. With a gap it waits 116 us at most.
 *
 * A read that fails can leave its first pieces in the buffer (the HAL alone refuses a bad range before it writes any).
 * The gap needs the system timer: no read longer than a piece before the kernel starts it (the flash driver comes after).
 */

#include <zephyr/kernel.h>

#include <esp_flash.h>

esp_err_t __real_esp_flash_read(esp_flash_t *chip, void *buffer, uint32_t address, uint32_t length);

esp_err_t __wrap_esp_flash_read(esp_flash_t *chip, void *buffer, uint32_t address, uint32_t length)
{
	uint8_t *out = buffer;

	while (length > CONFIG_MULTIAPP_FLASH_PIECE_BYTES) {
		esp_err_t err = __real_esp_flash_read(chip, out, address, CONFIG_MULTIAPP_FLASH_PIECE_BYTES);

		if (err != ESP_OK) {
			return err;
		}
		out += CONFIG_MULTIAPP_FLASH_PIECE_BYTES;
		address += CONFIG_MULTIAPP_FLASH_PIECE_BYTES;
		length -= CONFIG_MULTIAPP_FLASH_PIECE_BYTES;
		k_busy_wait(CONFIG_MULTIAPP_FLASH_PIECE_GAP_US);
	}
	return __real_esp_flash_read(chip, out, address, length);
}
