/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl.h"

const uint32_t ctl_rates[] = {640000, 800000, 1000000, 1250000, 1600000, 2000000, 2500000, 3200000, 4000000, 5000000};
const size_t ctl_rates_count = sizeof(ctl_rates) / sizeof(ctl_rates[0]);

struct scan {
	const char *p;
	const char *end;
};

static void skip_ws(struct scan *s)
{
	while (s->p < s->end && isspace((unsigned char)*s->p)) {
		s->p++;
	}
}

static bool take(struct scan *s, char c)
{
	skip_ws(s);
	if (s->p < s->end && *s->p == c) {
		s->p++;
		return true;
	}
	return false;
}

/* A string without escapes (every key and value of the protocol is plain ASCII). */
static bool take_string(struct scan *s, char *out, size_t size)
{
	size_t n = 0;

	if (!take(s, '"')) {
		return false;
	}
	while (s->p < s->end && *s->p != '"') {
		if (*s->p == '\\' || n + 1 >= size) {
			return false;
		}
		out[n++] = *s->p++;
	}
	if (s->p >= s->end) {
		return false;
	}
	s->p++;
	out[n] = '\0';
	return true;
}

/* A number as a double (integers up to 2^53 are exact), optional sign, fraction and exponent. */
static bool take_number(struct scan *s, double *out)
{
	char tmp[32];
	size_t n = 0;

	skip_ws(s);
	while (s->p < s->end && (isdigit((unsigned char)*s->p) || *s->p == '-' || *s->p == '+' ||
				 *s->p == '.' || *s->p == 'e' || *s->p == 'E')) {
		if (n + 1 >= sizeof(tmp)) {
			return false;
		}
		tmp[n++] = *s->p++;
	}
	if (n == 0) {
		return false;
	}
	tmp[n] = '\0';
	{
		char *end;

		*out = strtod(tmp, &end);
		return *end == '\0';
	}
}

int ctl_parse(const char *text, size_t len, int gain_max, struct ctl_req *out, const char **err)
{
	struct scan s = {.p = text, .end = text + len};
	char key[16], str[16];
	char op[16] = "";
	bool have_hz = false, have_sps = false, have_db = false;
	double hz = 0, sps = 0, db = 0;
	bool db_auto = false;

	memset(out, 0, sizeof(*out));

	if (!take(&s, '{')) {
		*err = "not an object";
		return -EINVAL;
	}
	if (!take(&s, '}')) {
		do {
			if (!take_string(&s, key, sizeof(key)) || !take(&s, ':')) {
				*err = "bad key";
				return -EINVAL;
			}
			skip_ws(&s);
			if (s.p < s.end && *s.p == '"') {
				if (!take_string(&s, str, sizeof(str))) {
					*err = "bad string";
					return -EINVAL;
				}
				if (strcmp(key, "op") == 0) {
					strcpy(op, str);
				} else if (strcmp(key, "db") == 0) {
					if (strcmp(str, "auto") != 0) {
						*err = "gain must be a number or auto";
						return -EINVAL;
					}
					db_auto = true;
					have_db = true;
				}
			} else {
				double v;

				if (!take_number(&s, &v)) {
					*err = "bad value";
					return -EINVAL;
				}
				if (strcmp(key, "hz") == 0) {
					hz = v;
					have_hz = true;
				} else if (strcmp(key, "sps") == 0) {
					sps = v;
					have_sps = true;
				} else if (strcmp(key, "db") == 0) {
					db = v;
					have_db = true;
				}
			}
		} while (take(&s, ','));
		if (!take(&s, '}')) {
			*err = "unterminated object";
			return -EINVAL;
		}
	}

	if (strcmp(op, "tune") == 0) {
		if (!have_hz || hz < (double)CTL_FREQ_MIN_HZ || hz > (double)CTL_FREQ_MAX_HZ) {
			*err = "frequency outside 2200 to 2900 MHz";
			return -EINVAL;
		}
		out->op = CTL_TUNE;
		out->hz = (uint64_t)(hz + 0.5);
	} else if (strcmp(op, "rate") == 0) {
		bool ok = false;

		if (have_sps) {
			for (size_t i = 0; i < ctl_rates_count; i++) {
				ok = ok || (double)ctl_rates[i] == sps;
			}
		}
		if (!ok) {
			*err = "rate not offered";
			return -EINVAL;
		}
		out->op = CTL_RATE;
		out->sps = (uint32_t)sps;
	} else if (strcmp(op, "gain") == 0) {
		if (!have_db) {
			*err = "gain missing";
			return -EINVAL;
		}
		out->op = CTL_GAIN;
		if (db_auto) {
			out->gain_auto = 1;
		} else {
			if (db < 0 || db > (double)gain_max) {
				*err = "gain out of range";
				return -EINVAL;
			}
			out->gain = (int)(db + 0.5);
		}
	} else if (strcmp(op, "start") == 0) {
		out->op = CTL_START;
	} else if (strcmp(op, "stop") == 0) {
		out->op = CTL_STOP;
	} else {
		*err = "unknown op";
		return -EINVAL;
	}

	return 0;
}

int ctl_ack(char *buf, size_t size, uint8_t epoch)
{
	int n = snprintf(buf, size, "{\"op\":\"ack\",\"epoch\":%u}", (unsigned int)epoch);

	return (n < 0 || (size_t)n >= size) ? -ENOSPC : n;
}

int ctl_err(char *buf, size_t size, const char *msg)
{
	size_t n = 0;
	static const char head[] = "{\"op\":\"err\",\"msg\":\"";

	if (size < sizeof(head) + 3) {
		return -ENOSPC;
	}
	memcpy(buf, head, sizeof(head) - 1);
	n = sizeof(head) - 1;
	for (; *msg != '\0'; msg++) {
		bool esc = *msg == '"' || *msg == '\\';

		if (n + (esc ? 2 : 1) + 3 > size) {
			return -ENOSPC;
		}
		if (esc) {
			buf[n++] = '\\';
		}
		buf[n++] = ((unsigned char)*msg < 0x20) ? ' ' : *msg;
	}
	buf[n++] = '"';
	buf[n++] = '}';
	buf[n] = '\0';
	return (int)n;
}

int ctl_info(char *buf, size_t size, const char *board, const char *fw, int gain_max)
{
	size_t n = 0;
	int w;

	w = snprintf(buf, size, "{\"board\":\"%s\",\"fw\":\"%s\",\"proto\":\"1.0\",\"rates\":[", board, fw);
	if (w < 0 || (size_t)w >= size) {
		return -ENOSPC;
	}
	n = (size_t)w;
	for (size_t i = 0; i < ctl_rates_count; i++) {
		w = snprintf(buf + n, size - n, "%s%u", i ? "," : "", (unsigned int)ctl_rates[i]);
		if (w < 0 || (size_t)w >= size - n) {
			return -ENOSPC;
		}
		n += (size_t)w;
	}
	w = snprintf(buf + n, size - n,
		     "],\"formats\":[\"8+8\"],\"freq_min_hz\":%llu,\"freq_max_hz\":%llu,\"gains\":[",
		     (unsigned long long)CTL_FREQ_MIN_HZ, (unsigned long long)CTL_FREQ_MAX_HZ);
	if (w < 0 || (size_t)w >= size - n) {
		return -ENOSPC;
	}
	n += (size_t)w;
	for (int g = 0; g <= gain_max; g++) {
		w = snprintf(buf + n, size - n, "%s%d", g ? "," : "", g);
		if (w < 0 || (size_t)w >= size - n) {
			return -ENOSPC;
		}
		n += (size_t)w;
	}
	w = snprintf(buf + n, size - n, "%s\"auto\"]}", gain_max >= 0 ? "," : "");
	if (w < 0 || (size_t)w >= size - n) {
		return -ENOSPC;
	}
	return (int)(n + (size_t)w);
}
