/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * apps/multiapp/src/flash_pieces.c against a fake HAL read: a read arrives whole and in order whatever its length, no
 * call is longer than a piece, there is a gap between two calls, and an error ends the read.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/ztest.h>

#include <esp_flash.h>

#define PIECE       CONFIG_MULTIAPP_FLASH_PIECE_BYTES
#define FLASH_BYTES (8U * PIECE)
#define ADDRESS     100U
#define UNTOUCHED   0xEEU

esp_err_t __wrap_esp_flash_read(esp_flash_t *chip, void *buffer, uint32_t address, uint32_t length);

static uint8_t flash[ADDRESS + FLASH_BYTES];
static uint8_t out[FLASH_BYTES + 1U];
static unsigned int calls, fail_at_call;
static uint32_t longest_bytes;
static int64_t last_call_ticks, shortest_gap_ticks;

esp_err_t __real_esp_flash_read(esp_flash_t *chip, void *buffer, uint32_t address, uint32_t length)
{
	int64_t now_ticks = k_uptime_ticks();

	ARG_UNUSED(chip);
	calls++;
	longest_bytes = MAX(longest_bytes, length);
	if (calls > 1U) {
		shortest_gap_ticks = MIN(shortest_gap_ticks, now_ticks - last_call_ticks);
	}
	last_call_ticks = now_ticks;
	if (calls == fail_at_call) {
		return ESP_FAIL;
	}
	memcpy(buffer, &flash[address], length);
	return ESP_OK;
}

static void before_each(void *fixture)
{
	ARG_UNUSED(fixture);
	for (size_t i = 0U; i < sizeof(flash); i++) {
		flash[i] = (uint8_t)(i * 7U + i / PIECE);
	}
	memset(out, UNTOUCHED, sizeof(out));
	calls = fail_at_call = 0U;
	longest_bytes = 0U;
	shortest_gap_ticks = INT64_MAX;
}

static void check_read(uint32_t length, unsigned int want_calls)
{
	before_each(NULL);
	zassert_equal(__wrap_esp_flash_read(NULL, out, ADDRESS, length), ESP_OK);
	zassert_equal(calls, want_calls, "%u bytes: %u calls", length, calls);
	zassert_true(longest_bytes <= PIECE);
	zassert_mem_equal(out, &flash[ADDRESS], length);
	zassert_equal(out[length], UNTOUCHED, "%u bytes: wrote past the end", length);
}

ZTEST(flash_pieces, test_lengths)
{
	check_read(0U, 1U);
	check_read(1U, 1U);
	check_read(PIECE - 1U, 1U);
	check_read(PIECE, 1U);
	check_read(PIECE + 1U, 2U);
	check_read(2U * PIECE, 2U);
	check_read(FLASH_BYTES, 8U);
}

ZTEST(flash_pieces, test_gap_between_pieces)
{
	check_read(FLASH_BYTES, 8U);
	zassert_true(shortest_gap_ticks >= k_us_to_ticks_floor64(CONFIG_MULTIAPP_FLASH_PIECE_GAP_US), "gap %lld ticks",
		     (long long)shortest_gap_ticks);
}

ZTEST(flash_pieces, test_error_ends_the_read)
{
	fail_at_call = 3U;
	zassert_equal(__wrap_esp_flash_read(NULL, out, ADDRESS, FLASH_BYTES), ESP_FAIL);
	zassert_equal(calls, 3U);
	zassert_equal(out[2U * PIECE], UNTOUCHED);
}

ZTEST_SUITE(flash_pieces, NULL, NULL, before_each, NULL, NULL);
