/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl.h"

const uint32_t ctl_rates[] = {640000, 800000, 1000000, 1250000, 1600000, 2000000, 2500000, 3200000, 4000000, 5000000,
	 8000000, 10000000, 16000000, 20000000, 40000000,
#ifdef CONFIG_ZSDR_DIAG16_WIDE4
	 CTL_RATE_4BIT_HZ,
#endif
};
const size_t ctl_rates_count = sizeof(ctl_rates) / sizeof(ctl_rates[0]);

struct scan {
	const char *p;
	const char *end;
};

static void skip_ws(struct scan *scan)
{
	while (scan->p < scan->end && isspace((unsigned char)*scan->p)) {
		scan->p++;
	}
}

static bool take(struct scan *scan, char expected)
{
	skip_ws(scan);
	if (scan->p < scan->end && *scan->p == expected) {
		scan->p++;
		return true;
	}
	return false;
}

/* A string without escapes (every key and value of the protocol is plain ASCII). */
static bool take_string(struct scan *scan, char *out, size_t size)
{
	size_t length_chars = 0;

	if (!take(scan, '"')) {
		return false;
	}
	while (scan->p < scan->end && *scan->p != '"') {
		if (*scan->p == '\\' || length_chars + 1 >= size) {
			return false;
		}
		out[length_chars++] = *scan->p++;
	}
	if (scan->p >= scan->end) {
		return false;
	}
	scan->p++;
	out[length_chars] = '\0';
	return true;
}

static bool is_number_char(char character)
{
	return isdigit((unsigned char)character) || character == '-' || character == '+' ||
	       character == '.' || character == 'e' || character == 'E';
}

/* A number as a double (integers up to 2^53 are exact), optional sign, fraction and exponent. */
static bool take_number(struct scan *scan, double *out)
{
	char text[32];
	size_t length_chars = 0;
	char *text_end;

	skip_ws(scan);
	while (scan->p < scan->end && is_number_char(*scan->p)) {
		if (length_chars + 1 >= sizeof(text)) {
			return false;
		}
		text[length_chars++] = *scan->p++;
	}
	if (length_chars == 0) {
		return false;
	}
	text[length_chars] = '\0';
	*out = strtod(text, &text_end);
	return *text_end == '\0';
}

/* The fields of a request object, before they are checked against the protocol. */
struct fields {
	char op[16];
	bool have_hz, have_sps, have_db;
	double hz, sps, db;
	bool db_auto;
};

static int store_string_field(struct fields *fields, const char *key, const char *value,
			      const char **err)
{
	if (strcmp(key, "op") == 0) {
		strcpy(fields->op, value);
	} else if (strcmp(key, "db") == 0) {
		if (strcmp(value, "auto") != 0) {
			*err = "gain must be a number or auto";
			return -EINVAL;
		}
		fields->db_auto = true;
		fields->have_db = true;
	}
	return 0;
}

static void store_number_field(struct fields *fields, const char *key, double value)
{
	if (strcmp(key, "hz") == 0) {
		fields->hz = value;
		fields->have_hz = true;
	} else if (strcmp(key, "sps") == 0) {
		fields->sps = value;
		fields->have_sps = true;
	} else if (strcmp(key, "db") == 0) {
		fields->db = value;
		fields->have_db = true;
	}
}

static int parse_member(struct scan *scan, struct fields *fields, const char **err)
{
	char key[16], text_value[16];
	double number_value;

	if (!take_string(scan, key, sizeof(key)) || !take(scan, ':')) {
		*err = "bad key";
		return -EINVAL;
	}
	skip_ws(scan);
	if (scan->p < scan->end && *scan->p == '"') {
		if (!take_string(scan, text_value, sizeof(text_value))) {
			*err = "bad string";
			return -EINVAL;
		}
		return store_string_field(fields, key, text_value, err);
	}
	if (!take_number(scan, &number_value)) {
		*err = "bad value";
		return -EINVAL;
	}
	store_number_field(fields, key, number_value);
	return 0;
}

static int parse_object(struct scan *scan, struct fields *fields, const char **err)
{
	int status;

	if (!take(scan, '{')) {
		*err = "not an object";
		return -EINVAL;
	}
	if (take(scan, '}')) {
		return 0;
	}
	do {
		status = parse_member(scan, fields, err);
		if (status != 0) {
			return status;
		}
	} while (take(scan, ','));
	if (!take(scan, '}')) {
		*err = "unterminated object";
		return -EINVAL;
	}
	return 0;
}

static int build_tune(const struct fields *fields, struct ctl_req *out, const char **err)
{
	if (!fields->have_hz || fields->hz < (double)CTL_FREQ_MIN_HZ ||
	    fields->hz > (double)CTL_FREQ_MAX_HZ) {
		*err = "frequency outside 2200 to 2900 MHz";
		return -EINVAL;
	}
	out->op = CTL_TUNE;
	out->hz = (uint64_t)(fields->hz + 0.5);
	return 0;
}

static int build_rate(const struct fields *fields, struct ctl_req *out, const char **err)
{
	bool offered = false;

	if (fields->have_sps) {
		for (size_t i = 0; i < ctl_rates_count; i++) {
			offered = offered || (double)ctl_rates[i] == fields->sps;
		}
	}
	if (!offered) {
		*err = "rate not offered";
		return -EINVAL;
	}
	out->op = CTL_RATE;
	out->sps = (uint32_t)fields->sps;
	return 0;
}

static int build_gain(const struct fields *fields, int gain_max, struct ctl_req *out,
		      const char **err)
{
	if (!fields->have_db) {
		*err = "gain missing";
		return -EINVAL;
	}
	out->op = CTL_GAIN;
	if (fields->db_auto) {
		out->gain_auto = 1;
		return 0;
	}
	if (fields->db < 0 || fields->db > (double)gain_max) {
		*err = "gain out of range";
		return -EINVAL;
	}
	out->gain = (int)(fields->db + 0.5);
	return 0;
}

static int build_request(const struct fields *fields, int gain_max, struct ctl_req *out,
			 const char **err)
{
	if (strcmp(fields->op, "tune") == 0) {
		return build_tune(fields, out, err);
	}
	if (strcmp(fields->op, "rate") == 0) {
		return build_rate(fields, out, err);
	}
	if (strcmp(fields->op, "gain") == 0) {
		return build_gain(fields, gain_max, out, err);
	}
	if (strcmp(fields->op, "start") == 0) {
		out->op = CTL_START;
		return 0;
	}
	if (strcmp(fields->op, "stop") == 0) {
		out->op = CTL_STOP;
		return 0;
	}
	*err = "unknown op";
	return -EINVAL;
}

int ctl_parse(const char *text, size_t len, int gain_max, struct ctl_req *out, const char **err)
{
	struct scan scan = {.p = text, .end = text + len};
	struct fields fields = {.op = ""};
	int status;

	memset(out, 0, sizeof(*out));
	status = parse_object(&scan, &fields, err);
	if (status != 0) {
		return status;
	}
	return build_request(&fields, gain_max, out, err);
}

/* the window of the 4 bit items as the page reads it (info and ack): nothing when the board does not know it */
static void format_lsb(char *buf, size_t size, int lsb)
{
	buf[0] = '\0';
	if (lsb > 0) {
		(void)snprintf(buf, size, ",\"lsb\":%d", lsb);
	}
}

int ctl_ack(char *buf, size_t size, uint8_t epoch, int lsb)
{
	char lsb_field[24];
	int written_chars;

	format_lsb(lsb_field, sizeof(lsb_field), lsb);
	written_chars = snprintf(buf, size, "{\"op\":\"ack\",\"epoch\":%u%s}", (unsigned int)epoch, lsb_field);

	return (written_chars < 0 || (size_t)written_chars >= size) ? -ENOSPC : written_chars;
}

int ctl_err(char *buf, size_t size, const char *msg)
{
	size_t length_chars = 0;
	static const char head[] = "{\"op\":\"err\",\"msg\":\"";

	if (size < sizeof(head) + 3) {
		return -ENOSPC;
	}
	memcpy(buf, head, sizeof(head) - 1);
	length_chars = sizeof(head) - 1;
	for (; *msg != '\0'; msg++) {
		bool escaped = *msg == '"' || *msg == '\\';

		if (length_chars + (escaped ? 2 : 1) + 3 > size) {
			return -ENOSPC;
		}
		if (escaped) {
			buf[length_chars++] = '\\';
		}
		buf[length_chars++] = ((unsigned char)*msg < 0x20) ? ' ' : *msg;
	}
	buf[length_chars++] = '"';
	buf[length_chars++] = '}';
	buf[length_chars] = '\0';
	return (int)length_chars;
}

int ctl_info(char *buf, size_t size, const char *board, const char *firmware, int gain_max, int lsb)
{
	char lsb_field[24];
	size_t length_chars = 0;
	int written_chars;

	written_chars = snprintf(buf, size, "{\"board\":\"%s\",\"fw\":\"%s\",\"proto\":\"1.0\",\"rates\":[",
				 board, firmware);
	if (written_chars < 0 || (size_t)written_chars >= size) {
		return -ENOSPC;
	}
	length_chars = (size_t)written_chars;
	for (size_t i = 0; i < ctl_rates_count; i++) {
		written_chars = snprintf(buf + length_chars, size - length_chars, "%s%u", i ? "," : "",
					 (unsigned int)ctl_rates[i]);
		if (written_chars < 0 || (size_t)written_chars >= size - length_chars) {
			return -ENOSPC;
		}
		length_chars += (size_t)written_chars;
	}
	written_chars = snprintf(buf + length_chars, size - length_chars,
				 "],\"formats\":[" CTL_FORMATS "],\"freq_min_hz\":%llu,\"freq_max_hz\":%llu,\"gains\":[",
				 (unsigned long long)CTL_FREQ_MIN_HZ, (unsigned long long)CTL_FREQ_MAX_HZ);
	if (written_chars < 0 || (size_t)written_chars >= size - length_chars) {
		return -ENOSPC;
	}
	length_chars += (size_t)written_chars;
	for (int gain_db = 0; gain_db <= gain_max; gain_db++) {
		written_chars = snprintf(buf + length_chars, size - length_chars, "%s%d",
					 gain_db ? "," : "", gain_db);
		if (written_chars < 0 || (size_t)written_chars >= size - length_chars) {
			return -ENOSPC;
		}
		length_chars += (size_t)written_chars;
	}
	format_lsb(lsb_field, sizeof(lsb_field), lsb);
	written_chars = snprintf(buf + length_chars, size - length_chars, "%s\"auto\"]%s}",
				 gain_max >= 0 ? "," : "", lsb_field);
	if (written_chars < 0 || (size_t)written_chars >= size - length_chars) {
		return -ENOSPC;
	}
	return (int)(length_chars + (size_t)written_chars);
}
