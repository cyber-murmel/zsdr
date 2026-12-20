/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * app_http_sd.h: the PTR answer of _http._tcp.local carries the instance "<hostname>", the SRV answer the target
 * "<hostname>.local" and the HTTP port; before the hostname has its postfix the instance is the build-time name, after the
 * event it is the new one.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/hostname.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/ztest.h>

#include <dns_sd.h>

#define APP_HTTP_SD_PORT 80
#include "app_http_sd.h"

#define HEADER_BYTES 12
#define ANSWER_BYTES 512
#define EVENT_WAIT_MS 200

static const struct net_in_addr addr4 = {{{192, 0, 2, 7}}};

static bool contains(const uint8_t *buf, int len, const char *text)
{
	size_t n = strlen(text);

	for (int i = 0; i + (int)n <= len; i++) {
		if (memcmp(&buf[i], text, n) == 0) {
			return true;
		}
	}
	return false;
}

/* The record that answers is the active one; the idle one has port 0 and says nothing. */
static int answer_of_active_record(uint8_t *buf, bool srv)
{
	const struct dns_sd_rec *recs[] = {&app_http_sd_0, &app_http_sd_1};
	int answers = 0;
	int len = 0;

	for (size_t i = 0; i < ARRAY_SIZE(recs); i++) {
		int ret;

		if (srv) {
			ret = dns_sd_handle_srv_query(NULL, recs[i], &addr4, NULL, buf,
						      ANSWER_BYTES - HEADER_BYTES);
		} else {
			ret = dns_sd_handle_ptr_query(NULL, recs[i], &addr4, NULL, buf,
						      ANSWER_BYTES - HEADER_BYTES, false);
		}

		if (ret > 0) {
			len = ret;
			answers++;
		}
	}

	zassert_equal(answers, 1, "%d records answer", answers);
	return len;
}

static int ptr_answer(uint8_t *buf)
{
	return answer_of_active_record(buf, false);
}

static int srv_answer(uint8_t *buf)
{
	return answer_of_active_record(buf, true);
}

ZTEST(app_http_sd, test_build_time_name_is_the_instance)
{
	static uint8_t buf[ANSWER_BYTES];
	int len = ptr_answer(buf);

	zassert_true(len > 0, "ptr %d", len);
	zassert_true(contains(buf, len, "zsdr"), "");
	zassert_true(contains(buf, len, "_http"), "");
}

ZTEST(app_http_sd, test_postfix_renames_instance_and_srv_target)
{
	static const uint8_t mac[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab};
	static uint8_t buf[ANSWER_BYTES];
	int len;

	zassert_equal(0, net_hostname_set_postfix(mac, sizeof(mac)), "");
	k_msleep(EVENT_WAIT_MS);

	len = ptr_answer(buf);
	zassert_true(len > 0, "ptr %d", len);
	zassert_true(contains(buf, len, "zsdr0123456789ab"), "instance after the event");

	len = srv_answer(buf);
	zassert_true(len > 0, "srv %d", len);
	zassert_true(contains(buf, len, "zsdr0123456789ab"), "srv target");
	zassert_true(contains(buf, len, "local"), "");
	/* port 80 in the SRV rdata: priority 0, weight 0, port 0x0050 */
	zassert_true(contains(buf, len, "\x00\x00\x00\x00\x00\x50"), "port");
}

ZTEST_SUITE(app_http_sd, NULL, NULL, NULL, NULL, NULL);
