/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The S3 as an FLRC (coding rate 1) and SX1280 GFSK transmitter: lib/flrc's flrc_tx (the framers
 * of flrc_phy.h on the modulator of lib/gfsk) is the sample source of the transmit engine of
 * lib/app_common (app_s3tx.c), which feeds the zsdr gapless ring at 5 MS/s. What stays here: the
 * settings and their plan (LO, IF, the signal against the stream rate), and the `sflrc tx` shell.
 *
 * Every frame is rendered whole into the PSRAM before the radio is on (the modulator is not in
 * IRAM, so it could not keep up with the ring live); a frame that does not fit
 * CONFIG_APP_FLRC_TX_PRERENDER_KB, or whose spectrum does not fit the stream, is refused with
 * the reason (flrc_tx_check()).
 *
 * Safety: the S3 transmits only at a gain step of at most CONFIG_APP_FLRC_TX_GAIN_MAX (default 0,
 * the weakest). Every frame sets the step explicitly, reads it back and refuses to go on when it
 * differs or exceeds the limit (the engine does).
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <zsdr/flrc_tx.h>
#include <zsdr/zsdr.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_tx.h>

#include "app_rx.h"
#include "app_s3tx.h"
#include "app_shell.h"
#include "modecfg.h"
#include "rx.h"
#include "s3tx.h"

#define U(x) ((unsigned int)(x))

#define TX_RATE_HZ APP_S3TX_RATE_HZ
/* The DAC takes the top 10 bits of an int16: one DAC step is 64 of them. */
#define INT16_PER_DAC_STEP 64
#define DAC_PEAK_MAX       511
#define DAC_PEAK_DEFAULT   100
#define PAYLOAD_SHELL_MAX  120U
#define PAYLOAD_MAX        255U
#define PAYLOAD_DEFAULT    64U
#define CHECK_PAYLOAD      16U
#define BAND_MIN_KHZ       2400000U
#define BAND_MAX_KHZ       2483500U
#define CFO_MAX_HZ         1000000
#define SYNC_BYTES_MAX     5U

#define PRERENDER_SAMPLES (CONFIG_APP_FLRC_TX_PRERENDER_KB * 1024U / sizeof(struct zsdr_iq16))

BUILD_ASSERT(CONFIG_APP_FLRC_TX_GAIN_MAX >= 0, "gain limit");

/* The frame's state (about 4 kB, read at every sample), the chunk and the pre-rendered frame are
 * in the PSRAM: internal RAM has no room beside the receiver.
 */
ZSDR_BUF_DEFINE(BULK, struct flrc_tx, tx_state, [1], 16, NOINIT);
ZSDR_BUF_DEFINE(BULK, struct zsdr_iq16, tx_chunk, [APP_S3TX_CHUNK_SAMPLES], 16, NOINIT);
ZSDR_BUF_DEFINE(BULK, struct zsdr_iq16, tx_frame_buf, [MAX(PRERENDER_SAMPLES, 1U)], 16, NOINIT);

/* What `sflrc tx cfg` sets. */
struct s3tx_settings {
	/* The frame (mode, rate, h, sync, header, length, crc, whitening, preamble). */
	struct flrc_phy_cfg phy;
	/* The transmit filter's BT in Q8: FLRC_TX_BT_OFF, _0_5, _1_0 or more. */
	uint16_t bt_q8;
	uint32_t channel_khz;
	int gain;
	int32_t cfo_hz;
	/* Peak of the DAC words, of 511. */
	int dac_peak;
};

/* What the channel and the settings make of the radio. */
struct s3tx_plan {
	uint32_t lo_mhz;
	int32_t if_hz;
};

static struct s3tx_settings s3tx;
static bool s3tx_configured;

bool flrc_s3tx_busy(void)
{
	return app_s3tx_busy();
}

/* ---- The engine's hooks ---- */

static const struct app_s3tx_source flrc_source = {
	.init = flrc_tx_source_init,
	.render = flrc_tx_source_render,
	.state = &tx_state[0],
};

static int radio_up(const struct shell *sh)
{
	return app_rx_up(sh);
}

/* A transmission retunes the shared LO: the receiver's centre and gain back. */
static int radio_restore(const struct shell *sh)
{
	return app_rx.up ? app_rx_set(sh, app_rx.centre_khz, app_rx.gain) : 0;
}

static const struct app_s3tx s3tx_engine = {
	.source = &flrc_source,
	.rx_running = flrc_rx_running,
	.rx_busy_msg = "the live receiver runs: sflrc rx stop",
	.radio_up = radio_up,
	.radio_restore = radio_restore,
	.chunk = tx_chunk,
	.chunk_samples = APP_S3TX_CHUNK_SAMPLES,
	.prerender = tx_frame_buf,
	.prerender_samples = PRERENDER_SAMPLES,
	.gain_max = CONFIG_APP_FLRC_TX_GAIN_MAX,
	.gain_max_name = "CONFIG_APP_FLRC_TX_GAIN_MAX",
};

/* ---- Settings and plan ---- */

static void s3tx_defaults(struct s3tx_settings *set)
{
	memset(set, 0, sizeof(*set));
	flrc_phy_cfg_default(&set->phy, FLRC_PHY_MODE_FLRC, 260000U);
	set->phy.header = true;
	set->phy.crc = 1;
	set->bt_q8 = FLRC_TX_BT_0_5;
	set->channel_khz = CONFIG_APP_SX_FREQ_MHZ * 1000U;
	set->dac_peak = DAC_PEAK_DEFAULT;
}

/* The transmit configuration of the library for the settings and the plan. */
static void s3tx_fill_cfg(const struct s3tx_settings *set, const struct s3tx_plan *plan,
			  struct flrc_tx_cfg *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->phy = set->phy;
	cfg->out_hz = TX_RATE_HZ;
	cfg->bt_q8 = set->bt_q8;
	cfg->if_hz = plan->if_hz + set->cfo_hz;
	cfg->amp = (int16_t)(set->dac_peak * INT16_PER_DAC_STEP);
	/* at least one symbol, to keep the spectrum of the burst edges down */
	cfg->ramp_samples = (uint16_t)MAX(1U, DIV_ROUND_UP(TX_RATE_HZ, set->phy.rate_hz));
}

/*
 * The LO is the whole MHz one below the channel's, so the channel sits 1 to 2 MHz above it
 * (CCW rotation of I + jQ is above the LO), clear of the LO leakage; the signal's edge is checked
 * against the stream by flrc_tx_check().
 */
static int s3tx_make_plan(const struct shell *sh, const struct s3tx_settings *set,
			  struct s3tx_plan *plan)
{
	struct flrc_tx_cfg cfg;
	uint32_t half_khz;
	int64_t centre_hz;

	plan->lo_mhz = set->channel_khz / 1000U - 1U;
	plan->if_hz = (int32_t)(set->channel_khz * 1000U - plan->lo_mhz * 1000000U);
	s3tx_fill_cfg(set, plan, &cfg);
	half_khz = DIV_ROUND_UP(flrc_tx_half_bw_hz(&cfg), 1000U);
	/* The whole signal, shifted by the cfo, inside the 2400 to 2483.5 MHz ISM band. */
	centre_hz = (int64_t)set->channel_khz * 1000 + set->cfo_hz;
	if (centre_hz < (int64_t)(BAND_MIN_KHZ + half_khz) * 1000 ||
	    centre_hz > (int64_t)(BAND_MAX_KHZ - half_khz) * 1000) {
		shell_error(sh,
			    "channel %u kHz, cfo %d Hz with its %u kHz half bandwidth is outside 2400 to "
			    "2483.5 MHz", U(set->channel_khz), (int)set->cfo_hz, U(half_khz));
		return -EINVAL;
	}
	/* The LO leak and the image (LO - IF, mirrored channel) must stay in the band too. */
	if (2U * plan->lo_mhz * 1000U < set->channel_khz + BAND_MIN_KHZ + half_khz) {
		shell_error(sh, "LO %u MHz puts the image below 2400 MHz: a higher channel",
			    U(plan->lo_mhz));
		return -EINVAL;
	}
	return 0;
}

/* Why a frame was refused, with the numbers the user can change. */
static void s3tx_say_check(const struct shell *sh, const struct flrc_tx_cfg *cfg, int ret)
{
	switch (ret) {
	case -ERANGE:
		shell_error(sh, "signal reaches %d + %u Hz at the %u Hz stream (limit %u%% of it): a "
				"lower rate or h, or a channel closer above a whole MHz",
			    (int)cfg->if_hz, U(flrc_tx_half_bw_hz(cfg)), U(TX_RATE_HZ),
			    U(FLRC_TX_EDGE_PERCENT));
		break;
	case -ENOSPC:
		shell_error(sh, "frame longer than the pre-render buffer (%u samples, "
				"CONFIG_APP_FLRC_TX_PRERENDER_KB): a shorter payload or a higher rate",
			    U(PRERENDER_SAMPLES));
		break;
	case -ENOTSUP:
		shell_error(sh, "only coding rate 1 (uncoded) is transmitted");
		break;
	default:
		shell_error(sh, "frame refused: %d (payload length, preamble bits or sync for the mode)",
			    ret);
		break;
	}
}

/* The frame of the settings and a payload checked and encoded: the samples, or the error said. */
static int s3tx_check(const struct shell *sh, const struct s3tx_settings *set,
		      const struct s3tx_plan *plan, const uint8_t *payload, size_t len)
{
	struct flrc_tx_cfg cfg;
	int ret;

	s3tx_fill_cfg(set, plan, &cfg);
	ret = flrc_tx_check(&tx_state[0], &cfg, payload, len, PRERENDER_SAMPLES);
	if (ret < 0) {
		s3tx_say_check(sh, &cfg, ret);
	}
	return ret;
}

/* The payload length `sendn`, `bench` and the check of `cfg` use when none is given. */
static size_t s3tx_default_len(const struct s3tx_settings *set)
{
	return set->phy.header ? PAYLOAD_DEFAULT : set->phy.length;
}

/* Frame i: the sequence number big endian, then byte k is k (what `sflrc sx sendn` sends). */
static void s3tx_fill_payload(uint8_t *payload, size_t len, uint16_t seq)
{
	for (size_t k = 0; k < len; k++) {
		payload[k] = (uint8_t)k;
	}
	if (len >= 2U) {
		sys_put_be16(seq, payload);
	}
}

/* One frame, one transmission. */
static int s3tx_transmit(const struct shell *sh, const uint8_t *payload, size_t len,
			 struct app_s3tx_result *result)
{
	struct s3tx_plan plan;
	struct flrc_tx_cfg cfg;
	struct app_s3tx_stream stream;
	int ret = s3tx_make_plan(sh, &s3tx, &plan);

	if (ret == 0) {
		ret = s3tx_check(sh, &s3tx, &plan, payload, len);
	}
	if (ret < 0) {
		return ret;
	}
	s3tx_fill_cfg(&s3tx, &plan, &cfg);
	stream.lo_mhz = plan.lo_mhz;
	stream.rate_hz = TX_RATE_HZ;
	stream.gain = s3tx.gain;
	return app_s3tx_transmit(sh, &s3tx_engine, &stream, &cfg, payload, len, result);
}

/* ---- Shell ---- */

#define CFG_USAGE                                                                                  \
	"usage: sflrc tx cfg flrc <kb/s> <bt off|0.5..> [opt..] | "                              \
	"gfsk <kb/s> <h> <bt off|0.5..> [white] [opt..]"

/* The transmit filter's BT: off, or 0.5 to 4. */
static int parse_tx_bt(const struct shell *sh, const char *text, struct s3tx_settings *set)
{
	long milli;

	if (strcmp(text, "off") == 0) {
		set->bt_q8 = FLRC_TX_BT_OFF;
		return 0;
	}
	milli = flrc_modecfg_milli(text);
	if (milli < 500 || milli > 4000) {
		shell_error(sh, "bt: off or 0.5 to 4");
		return -EINVAL;
	}
	set->bt_q8 = (uint16_t)((milli * 256 + 500) / 1000);
	return 0;
}

/* The transmitter's own options behind the framing ones of modecfg.c. */
static int parse_tx_options(const struct shell *sh, size_t argc, char **argv, size_t first,
			    struct s3tx_settings *set)
{
	for (size_t idx = first; idx < argc; idx++) {
		char *val = strchr(argv[idx], '=');
		long num;
		int ret;

		if (val != NULL) {
			*val++ = '\0';
		}
		ret = flrc_modecfg_option(sh, argv[idx], val, &set->phy);
		if (ret == 0) {
			continue;
		}
		if (ret != -ENOENT) {
			return ret;
		}
		if (strcmp(argv[idx], "freq") == 0) {
			if (app_parse_khz(sh, val, &set->channel_khz) != 0) {
				return -EINVAL;
			}
		} else if (strcmp(argv[idx], "gain") == 0 && app_shell_long(sh, val, 0, 255, &num) == 0) {
			if (num > CONFIG_APP_FLRC_TX_GAIN_MAX) {
				shell_error(sh, "tx gain %ld above the limit %d (CONFIG_APP_FLRC_TX_GAIN_MAX)",
					    num, CONFIG_APP_FLRC_TX_GAIN_MAX);
				return -EPERM;
			}
			set->gain = (int)num;
		} else if (strcmp(argv[idx], "amp") == 0 &&
			   app_shell_long(sh, val, 1, DAC_PEAK_MAX, &num) == 0) {
			set->dac_peak = (int)num;
		} else if (strcmp(argv[idx], "cfo") == 0 &&
			   app_shell_long(sh, val, -CFO_MAX_HZ, CFO_MAX_HZ, &num) == 0) {
			set->cfo_hz = (int32_t)num;
		} else if (strcmp(argv[idx], "pre") == 0 && app_shell_long(sh, val, 0, 32, &num) == 0) {
			set->phy.pre_bits = (uint8_t)num;
		} else {
			shell_error(sh, "bad option: %s (sync nosync crc len hdr white freq gain amp cfo "
					"pre)", argv[idx]);
			return -EINVAL;
		}
	}
	return 0;
}

/* sflrc tx cfg flrc <kb/s> <bt> [opt..] | gfsk <kb/s> <h> <bt> [white] [opt..] */
static int cmd_cfg(const struct shell *sh, size_t argc, char **argv)
{
	struct s3tx_settings next;
	struct s3tx_plan plan;
	uint8_t payload[PAYLOAD_MAX] = {0};
	size_t bt_idx, len;
	int ret;

	s3tx_defaults(&next);
	ret = flrc_modecfg_head(sh, argc - 1U, &argv[1], CFG_USAGE, &next.phy, &bt_idx);
	if (ret == 0) {
		ret = parse_tx_bt(sh, argv[bt_idx + 1U], &next);
	}
	if (ret == 0) {
		ret = parse_tx_options(sh, argc, argv, bt_idx + 2U, &next);
	}
	if (ret != 0) {
		return ret;
	}
	if (!next.phy.header && next.phy.length == 0U) {
		shell_error(sh, "hdr=fixed needs len=<bytes>");
		return -EINVAL;
	}
	ret = s3tx_make_plan(sh, &next, &plan);
	if (ret != 0) {
		return ret;
	}
	len = s3tx_default_len(&next);
	s3tx_fill_payload(payload, len, 0);
	if (s3tx_check(sh, &next, &plan, payload, len) < 0) {
		return -EINVAL;
	}
	s3tx = next;
	s3tx_configured = true;
	return 0;
}

static int s3tx_need_cfg(const struct shell *sh)
{
	if (!s3tx_configured) {
		shell_error(sh, "not configured: sflrc tx cfg flrc|gfsk ...");
		return -ENODEV;
	}
	return 0;
}

/* sflrc tx opt <gain> <cfo_hz> <amp 1..511>: the knobs outside the packet, after `tx cfg` */
static int cmd_opt(const struct shell *sh, size_t argc, char **argv)
{
	struct s3tx_settings next = s3tx;
	struct s3tx_plan plan;
	uint8_t payload[PAYLOAD_MAX];
	long gain, cfo_hz, dac_peak;
	size_t len;

	ARG_UNUSED(argc);
	if (s3tx_need_cfg(sh) != 0 || app_shell_long(sh, argv[1], 0, 255, &gain) != 0 ||
	    app_shell_long(sh, argv[2], -CFO_MAX_HZ, CFO_MAX_HZ, &cfo_hz) != 0 ||
	    app_shell_long(sh, argv[3], 1, DAC_PEAK_MAX, &dac_peak) != 0) {
		return -EINVAL;
	}
	if (gain > CONFIG_APP_FLRC_TX_GAIN_MAX) {
		shell_error(sh, "tx gain %ld above the limit %d (CONFIG_APP_FLRC_TX_GAIN_MAX)", gain,
			    CONFIG_APP_FLRC_TX_GAIN_MAX);
		return -EPERM;
	}
	next.gain = (int)gain;
	next.cfo_hz = (int32_t)cfo_hz;
	next.dac_peak = (int)dac_peak;
	if (s3tx_make_plan(sh, &next, &plan) != 0) {
		return -EINVAL;
	}
	len = s3tx_default_len(&next);
	s3tx_fill_payload(payload, len, 0);
	if (s3tx_check(sh, &next, &plan, payload, len) < 0) {
		return -EINVAL;
	}
	s3tx = next;
	return 0;
}

/* residual_hz: the TX LO's offset from the whole MHz asked for, latched at the end of the last
 * transmission (`none` before the first one or after a failed one). */
static int cmd_show(const struct shell *sh, size_t argc, char **argv)
{
	struct s3tx_plan plan = {0};
	struct flrc_tx_cfg cfg;
	char residual[12] = "none";
	char sync[2U * SYNC_BYTES_MAX + 1U] = "";
	int32_t residual_hz;
	int ret;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (s3tx_need_cfg(sh) != 0) {
		return 0;
	}
	ret = s3tx_make_plan(sh, &s3tx, &plan);
	s3tx_fill_cfg(&s3tx, &plan, &cfg);
	if (app_s3tx_lo_residual(&residual_hz)) {
		snprintk(residual, sizeof(residual), "%d", (int)residual_hz);
	}
	bin2hex(s3tx.phy.sync[0].word, s3tx.phy.sync[0].len, sync, sizeof(sync));
	shell_print(sh, "tx: mode=%s rate_hz=%u h_q12=%u bt_q8=%u hdr=%u len=%u crc=%u white=%u "
			"pre=%u sync=0x%s sync_len=%u ch_khz=%u cfo=%d",
		    s3tx.phy.mode == FLRC_PHY_MODE_GFSK ? "gfsk" : "flrc", U(s3tx.phy.rate_hz),
		    U(s3tx.phy.h_q12), U(s3tx.bt_q8), s3tx.phy.header, U(s3tx.phy.length),
		    U(s3tx.phy.crc), s3tx.phy.whiten, U(s3tx.phy.pre_bits),
		    s3tx.phy.sync[0].len > 0U ? sync : "0", U(s3tx.phy.sync[0].len),
		    U(s3tx.channel_khz), (int)s3tx.cfo_hz);
	shell_print(sh, "tx: lo_mhz=%u if_hz=%d fs_hz=%u ramp=%u edge_hz=%u gain=%d gain_max=%d amp=%d "
			"amp_i16=%d prerender_samples=%u ring=%u valid=%u residual_hz=%s",
		    U(plan.lo_mhz), (int)plan.if_hz, U(TX_RATE_HZ), U(cfg.ramp_samples),
		    U(abs(cfg.if_hz) + flrc_tx_half_bw_hz(&cfg)), s3tx.gain,
		    CONFIG_APP_FLRC_TX_GAIN_MAX, s3tx.dac_peak, s3tx.dac_peak * INT16_PER_DAC_STEP,
		    U(PRERENDER_SAMPLES), U(CONFIG_ZSDR_TX_DAC_RING_SAMPLES), ret == 0, residual);
	return 0;
}

/* Transmit the payload and print the line; the radio is claimed and returned here. */
static int s3tx_send_one(const struct shell *sh, const uint8_t *payload, size_t len)
{
	struct app_s3tx_result result = {0};
	int ret = app_s3tx_claim_radio(sh, &s3tx_engine);

	if (ret != 0) {
		return ret;
	}
	ret = s3tx_transmit(sh, payload, len, &result);
	app_s3tx_release_radio(sh, &s3tx_engine);
	app_s3tx_print_result(sh, 0U, ret, &result);
	return ret;
}

/* sflrc tx send <hex>|len=<n> */
static int cmd_send(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t payload[PAYLOAD_MAX];
	size_t len;

	ARG_UNUSED(argc);
	if (s3tx_need_cfg(sh) != 0) {
		return -ENODEV;
	}
	if (strncmp(argv[1], "len=", 4) == 0) {
		long num;

		if (app_shell_long(sh, argv[1] + 4, 1, PAYLOAD_MAX, &num) != 0) {
			return -EINVAL;
		}
		len = (size_t)num;
		s3tx_fill_payload(payload, len, 0);
	} else {
		size_t digits = strlen(argv[1]);

		if (digits == 0U || (digits & 1U) != 0U || digits / 2U > PAYLOAD_SHELL_MAX ||
		    hex2bin(argv[1], digits, payload, sizeof(payload)) != digits / 2U) {
			shell_error(sh, "bad payload: an even number of hex digits, 1 to %u bytes, or "
					"len=<n>", U(PAYLOAD_SHELL_MAX));
			return -EINVAL;
		}
		len = digits / 2U;
	}
	return s3tx_send_one(sh, payload, len);
}

/* Frames of the sequence number and the counting fill, over one claim of the radio. */
static int s3tx_send_series(const struct shell *sh, long count, size_t len, long gap_ms,
			    long *sent, uint32_t *late_total)
{
	uint8_t payload[PAYLOAD_MAX];
	int ret = app_s3tx_claim_radio(sh, &s3tx_engine);

	if (ret != 0) {
		return ret;
	}
	for (long i = 0; ret == 0 && i < count; i++) {
		struct app_s3tx_result result = {0};

		s3tx_fill_payload(payload, len, (uint16_t)i);
		ret = s3tx_transmit(sh, payload, len, &result);
		app_s3tx_print_result(sh, (unsigned int)i, ret, &result);
		*sent += ret == 0 ? 1 : 0;
		*late_total += result.late + result.dropped;
		if (ret == 0 && gap_ms > 0 && i + 1 < count) {
			k_msleep(gap_ms);
		}
	}
	app_s3tx_release_radio(sh, &s3tx_engine);
	return ret;
}

/* sflrc tx sendn <n> <gap_ms> [len] */
static int cmd_sendn(const struct shell *sh, size_t argc, char **argv)
{
	long count, gap_ms, len = 0, sent = 0;
	uint32_t late_total = 0;
	int ret;

	if (s3tx_need_cfg(sh) != 0) {
		return -ENODEV;
	}
	if (app_shell_long(sh, argv[1], 1, 1000, &count) != 0 ||
	    app_shell_long(sh, argv[2], 0, 60000, &gap_ms) != 0 ||
	    (argc > 3U && app_shell_long(sh, argv[3], 2, PAYLOAD_MAX, &len) != 0)) {
		return -EINVAL;
	}
	if (argc <= 3U) {
		len = (long)s3tx_default_len(&s3tx);
	}
	ret = s3tx_send_series(sh, count, (size_t)len, gap_ms, &sent, &late_total);
	shell_print(sh, "TXN sent=%ld of %ld len=%ld late_or_dropped=%u ret=%d", sent, count, len,
		    U(late_total), ret);
	return ret;
}

/* sflrc tx bench: one second of samples through flrc_tx_render(), no RF */
static int cmd_bench(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t payload[PAYLOAD_MAX];
	struct s3tx_plan plan;
	struct flrc_tx_cfg cfg;
	const size_t len = s3tx_default_len(&s3tx);
	uint64_t cycles = 0, samples = 0;
	/* zsdr_cycles() is CCOUNT, in CPU cycles. On the Xtensa S3 the kernel clock is CCOUNT too
	 * (CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC is the cpu@0 clock-frequency), so one budget serves.
	 */
	uint32_t budget_cycles = sys_clock_hw_cycles_per_sec() / TX_RATE_HZ;
	uint32_t frames = 0;
	int ret;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (s3tx_need_cfg(sh) != 0) {
		return -ENODEV;
	}
	s3tx_fill_payload(payload, len, 0);
	if (s3tx_make_plan(sh, &s3tx, &plan) != 0 || app_s3tx_claim(sh, &s3tx_engine) != 0) {
		return -EINVAL;
	}
	s3tx_fill_cfg(&s3tx, &plan, &cfg);
	for (ret = 0; ret == 0 && samples < TX_RATE_HZ; frames++) {
		ret = app_s3tx_bench_frame(&s3tx_engine, &cfg, payload, len, &cycles, &samples);
	}
	app_s3tx_release();
	if (ret != 0 || samples == 0U) {
		shell_error(sh, "bench: frame refused: %d", ret);
		return ret != 0 ? ret : -EIO;
	}
	shell_print(sh, "bench: frames=%u samples=%u cycles_per_sample_x100=%u budget_cycles=%u "
			"load_pct=%u", U(frames), U(samples), U((cycles * 100U) / samples),
		    U(budget_cycles), U(cycles * 100U / samples / budget_cycles));
	return 0;
}

static const struct shell_static_entry s3tx_entries[] = {
	SHELL_CMD_ARG(cfg, NULL,
		      "flrc <kb/s> <bt off|0.5..> [opt..] | gfsk <kb/s> <h> <bt> [white] [opt..]: "
		      "opt sync= nosync hdr=var|fixed crc= len= pre= freq= gain= amp= cfo=",
		      cmd_cfg, 4, 14),
	SHELL_CMD_ARG(opt, NULL, "<gain> <cfo_hz> <amp 1..511>: the knobs outside the packet", cmd_opt,
		      4, 0),
	SHELL_CMD(show, NULL, "The transmitter's settings", cmd_show),
	SHELL_CMD_ARG(send, NULL, "<hex>|len=<n>: one frame", cmd_send, 2, 0),
	SHELL_CMD_ARG(sendn, NULL, "<n> <gap_ms> [len]: n frames, bytes 0 and 1 are the sequence",
		      cmd_sendn, 3, 1),
	SHELL_CMD(bench, NULL, "Cycles per sample of the renderer, no RF", cmd_bench),
	SHELL_CMD(dac, NULL, "The DAC player's statistics of the last frame", app_s3tx_cmd_dac),
	SHELL_SUBCMD_SET_END};

const union shell_cmd_entry flrc_s3tx_cmds = {.entry = s3tx_entries};
