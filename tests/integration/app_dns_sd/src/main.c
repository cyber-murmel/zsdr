/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * app_dns_sd.h: the PTR answer of a service carries the instance "<hostname>", the SRV answer the target
 * "<hostname>.local" and the port; before the hostname has its postfix the instance is the build-time name, after the
 * event it is the new one. A service that is closed (port 0) says nothing, also after a rename.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/hostname.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/ztest.h>

#include <dns_sd.h>

#include "app_dns_sd.h"

#define HTTP_PORT 80
#define VITA49_PORT 4992
#define VITA49_TXT "\x09" "txtvers=1" "\x0e" "proto=vita49.2" "\x04" "tx=0"

APP_DNS_SD_DEFINE(http_sd, "_http", "_tcp", "\x06" "path=/", HTTP_PORT);
APP_DNS_SD_DEFINE(vita49_sd, "_vita49", "_udp", VITA49_TXT, 0);

#define HEADER_BYTES 12
#define ANSWER_BYTES 512
#define EVENT_WAIT_MS 200

static const struct net_in_addr addr4 = {{{192, 0, 2, 7}}};

static bool contains_bytes(const uint8_t *buf, int len, const void *needle, size_t n)
{
	for (int i = 0; i + (int)n <= len; i++) {
		if (memcmp(&buf[i], needle, n) == 0) {
			return true;
		}
	}
	return false;
}

static bool contains(const uint8_t *buf, int len, const char *text)
{
	return contains_bytes(buf, len, text, strlen(text));
}

/* The SRV rdata: priority 0, weight 0, port big endian */
static bool contains_srv_port(const uint8_t *buf, int len, uint16_t port)
{
	const uint8_t rdata[] = {0, 0, 0, 0, port >> 8, port & 0xff};

	return contains_bytes(buf, len, rdata, sizeof(rdata));
}

/* The number of records of the pair that answer: the active one if the service is open, none if it is closed. */
static int answers_of_pair(const struct dns_sd_rec *pair[2], uint8_t *buf, bool srv, int *len_out)
{
	int answers = 0;
	int len = 0;

	for (size_t i = 0; i < 2; i++) {
		int ret;

		if (srv) {
			ret = dns_sd_handle_srv_query(NULL, pair[i], &addr4, NULL, buf,
						      ANSWER_BYTES - HEADER_BYTES);
		} else {
			ret = dns_sd_handle_ptr_query(NULL, pair[i], &addr4, NULL, buf,
						      ANSWER_BYTES - HEADER_BYTES, false);
		}

		if (ret > 0) {
			len = ret;
			answers++;
		}
	}

	*len_out = len;
	return answers;
}

static int open_answer(const struct dns_sd_rec *pair[2], uint8_t *buf, bool srv)
{
	int len;
	int answers = answers_of_pair(pair, buf, srv, &len);

	zassert_equal(answers, 1, "%d records answer", answers);
	return len;
}

static int closed_answers(const struct dns_sd_rec *pair[2], uint8_t *buf)
{
	int len;

	return answers_of_pair(pair, buf, true, &len) + answers_of_pair(pair, buf, false, &len);
}

static int http_answer(uint8_t *buf, bool srv)
{
	const struct dns_sd_rec *pair[2] = {&http_sd_0, &http_sd_1};

	return open_answer(pair, buf, srv);
}

static int vita49_answer(uint8_t *buf, bool srv)
{
	const struct dns_sd_rec *pair[2] = {&vita49_sd_0, &vita49_sd_1};

	return open_answer(pair, buf, srv);
}

static int vita49_closed_answers(uint8_t *buf)
{
	const struct dns_sd_rec *pair[2] = {&vita49_sd_0, &vita49_sd_1};

	return closed_answers(pair, buf);
}

static void rename_hostname(const uint8_t *mac, size_t size)
{
	zassert_equal(0, net_hostname_set_postfix(mac, size), "");
	k_msleep(EVENT_WAIT_MS);
}

ZTEST(app_dns_sd, test_build_time_name_is_the_instance)
{
	static uint8_t buf[ANSWER_BYTES];
	int len = http_answer(buf, false);

	zassert_true(len > 0, "ptr %d", len);
	zassert_true(contains(buf, len, "zsdr"), "");
	zassert_true(contains(buf, len, "_http"), "");
}

ZTEST(app_dns_sd, test_postfix_renames_instance_and_srv_target)
{
	static const uint8_t mac[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab};
	static uint8_t buf[ANSWER_BYTES];
	int len;

	rename_hostname(mac, sizeof(mac));

	len = http_answer(buf, false);
	zassert_true(len > 0, "ptr %d", len);
	zassert_true(contains(buf, len, "zsdr0123456789ab"), "instance after the event");

	len = http_answer(buf, true);
	zassert_true(len > 0, "srv %d", len);
	zassert_true(contains(buf, len, "zsdr0123456789ab"), "srv target");
	zassert_true(contains(buf, len, "local"), "");
	zassert_true(contains_srv_port(buf, len, HTTP_PORT), "port");
}

/* Each test sets up its own state: the suite does not depend on the order of its tests. */
static void close_vita49(void *fixture)
{
	ARG_UNUSED(fixture);
	app_dns_sd_set_port(&vita49_sd, 0);
}

static void rename_to(uint8_t seed)
{
	const uint8_t mac[] = {seed, seed, seed, seed, seed, seed};

	rename_hostname(mac, sizeof(mac));
}

ZTEST(app_dns_sd, test_vita49_closed_service_says_nothing)
{
	static uint8_t buf[ANSWER_BYTES];

	zassert_equal(0, vita49_closed_answers(buf), "a closed service answers");
}

ZTEST(app_dns_sd, test_vita49_open_answers_with_type_port_and_txt)
{
	static uint8_t buf[ANSWER_BYTES];
	int len;

	rename_to(0x11);
	app_dns_sd_set_port(&vita49_sd, VITA49_PORT);

	len = vita49_answer(buf, false);
	zassert_true(contains(buf, len, "_vita49"), "");
	zassert_true(contains(buf, len, "_udp"), "");
	zassert_true(contains(buf, len, "zsdr111111111111"), "instance");

	len = vita49_answer(buf, true);
	zassert_true(contains_srv_port(buf, len, VITA49_PORT), "port");

	len = dns_sd_handle_txt_query(vita49_sd.active ? &vita49_sd_1 : &vita49_sd_0, &addr4, NULL, buf,
				      ANSWER_BYTES - HEADER_BYTES);
	zassert_true(len > 0, "txt %d", len);
	zassert_true(contains_bytes(buf, len, VITA49_TXT, sizeof(VITA49_TXT) - 1), "txt with its length bytes");
}

ZTEST(app_dns_sd, test_vita49_rename_while_open_moves_the_port)
{
	static uint8_t buf[ANSWER_BYTES];
	int len;

	rename_to(0x22);
	app_dns_sd_set_port(&vita49_sd, VITA49_PORT);
	rename_to(0x33);

	len = vita49_answer(buf, true);
	zassert_true(contains(buf, len, "zsdr333333333333"), "srv target");
	zassert_true(contains_srv_port(buf, len, VITA49_PORT), "port");
	/* _http moved with it, on its own port */
	len = http_answer(buf, true);
	zassert_true(contains(buf, len, "zsdr333333333333"), "");
	zassert_true(contains_srv_port(buf, len, HTTP_PORT), "");
}

ZTEST(app_dns_sd, test_vita49_rename_while_closed_stays_closed)
{
	static uint8_t buf[ANSWER_BYTES];
	int len;

	rename_to(0x44);
	app_dns_sd_set_port(&vita49_sd, VITA49_PORT);
	app_dns_sd_set_port(&vita49_sd, 0);
	rename_to(0x55);
	zassert_equal(0, vita49_closed_answers(buf), "a rename opened it");

	app_dns_sd_set_port(&vita49_sd, VITA49_PORT);
	len = vita49_answer(buf, true);
	zassert_true(contains(buf, len, "zsdr555555555555"), "opened under the new name");
}

ZTEST_SUITE(app_dns_sd, NULL, NULL, close_vita49, NULL, NULL);
