/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The S3 as a LoRa transmitter: lib/lora's waveform generator (lora_tx_render()) is the sample
 * source of the transmit engine of lib/app_common (app_s3tx.c), which feeds the zsdr gapless ring
 * at 5 MS/s. What stays here: the LoRa settings and their plan (LO, IF, bandwidth), the frame
 * configuration and the `slora tx` shell commands.
 *
 * Safety: the S3 transmits only at a gain step of at most CONFIG_APP_LORA_TX_GAIN_MAX (default
 * 0, the weakest). Every frame sets the step explicitly, reads it back and refuses to go on when
 * it differs or exceeds the limit (the engine does).
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_tx.h>
#include <zsdr/lora_tx.h>

#include "app_rx.h"
#include "app_s3tx.h"
#include "app_shell.h"
#include "s3tx.h"

#define U(x) ((unsigned int)(x))

#define TX_RATE_HZ APP_S3TX_RATE_HZ
/* The DAC takes the top 10 bits of an int16: one DAC step is 64 of them. */
#define INT16_PER_DAC_STEP 64
#define DAC_PEAK_MAX 511
#define DAC_PEAK_DEFAULT 100
#define PAYLOAD_SHELL_MAX 120U
#define PAYLOAD_MAX 255U

#define PRERENDER_SAMPLES (CONFIG_APP_LORA_TX_PRERENDER_KB * 1024U / sizeof(struct zsdr_iq16))

BUILD_ASSERT(CONFIG_APP_LORA_TX_GAIN_MAX >= 0, "gain limit");

/* The generator's state (5.2 kB, read at every sample but small enough for the data cache), the
 * chunk and the pre-rendered frame are in the PSRAM: internal RAM has no room beside the receiver.
 */
ZSDR_BUF_DEFINE(BULK, struct lora_tx_state, tx_state, [1], 16, NOINIT);
ZSDR_BUF_DEFINE(BULK, struct zsdr_iq16, tx_chunk, [APP_S3TX_CHUNK_SAMPLES], 16, NOINIT);
ZSDR_BUF_DEFINE(BULK, struct zsdr_iq16, tx_frame_buf, [MAX(PRERENDER_SAMPLES, 1U)], 16,
		   NOINIT);

/* What `slora tx cfg` and `opt` set. */
struct s3tx_settings {
	uint32_t channel_khz;
	/* The bandwidth as `slora sx` takes it: 203, 406, 812 or 1625. */
	uint32_t bw_arg;
	uint8_t sf;
	uint8_t cr;
	int gain;
	bool invert;
	int32_t cfo_hz;
	uint8_t sync;
	/* Peak of the DAC words, of 511. */
	int dac_peak;
};

/* What the channel and the settings make of the radio. */
struct s3tx_plan {
	uint32_t lo_mhz;
	int32_t if_hz;
	uint32_t bw_hz;
};


static struct s3tx_settings s3tx = {
	.channel_khz = CONFIG_APP_SX_FREQ_MHZ * 1000U,
	.bw_arg = 812,
	.sf = 7,
	.cr = 1,
	.gain = 0,
	.sync = LORA_TX_SYNC_DEFAULT,
	.dac_peak = DAC_PEAK_DEFAULT,
};

bool lora_s3tx_busy(void)
{
	return app_s3tx_busy();
}

/* ---- The engine's source and hooks ---- */

static int lora_source_init(void *state, const void *cfg, const uint8_t *payload, size_t len)
{
	return lora_tx_init(state, cfg, payload, len);
}

static size_t lora_source_render(void *state, struct zsdr_iq16 *out, size_t count)
{
	return lora_tx_render(state, out, count);
}

static const struct app_s3tx_source lora_source = {
	.init = lora_source_init,
	.render = lora_source_render,
	.state = &tx_state[0],
};

static const struct app_s3tx s3tx_engine = {
	.source = &lora_source,
	.rx_running = lora_app_rx_running,
	.rx_busy_msg = "the live receiver runs: slora rx stop",
	.radio_up = lora_app_radio_up,
	.radio_restore = lora_app_radio_restore,
	.chunk = tx_chunk,
	.chunk_samples = APP_S3TX_CHUNK_SAMPLES,
	.prerender = tx_frame_buf,
	.prerender_samples = PRERENDER_SAMPLES,
	.gain_max = CONFIG_APP_LORA_TX_GAIN_MAX,
	.gain_max_name = "CONFIG_APP_LORA_TX_GAIN_MAX",
};

/* ---- Settings and plan ---- */

static uint32_t s3tx_bw_hz(uint32_t bw_arg)
{
	switch (bw_arg) {
	case 203:
		return 203125U;
	case 406:
		return 406250U;
	case 812:
		return 812500U;
	case 1625:
		return 1625000U;
	default:
		return 0U;
	}
}

/*
 * The LO is the whole MHz one below the channel's, so the channel sits 1 to 2 MHz above it
 * (CCW rotation of I + jQ is above the LO), clear of the LO leakage and inside 0.45 of the rate.
 */
static int s3tx_make_plan(const struct shell *sh, const struct s3tx_settings *set,
			  struct s3tx_plan *plan)
{
	uint32_t half_bw_khz = set->bw_arg / 2U;
	int64_t edge_hz;

	/* The whole channel inside the 2400 to 2483.5 MHz ISM band, as `slora sx` checks. */
	if (set->channel_khz < 2400000U + half_bw_khz + 1U ||
	    set->channel_khz + half_bw_khz + 1U > 2483500U) {
		shell_error(sh, "channel outside 2400 to 2483.5 MHz");
		return -EINVAL;
	}
	plan->bw_hz = s3tx_bw_hz(set->bw_arg);
	plan->lo_mhz = set->channel_khz / 1000U - 1U;
	plan->if_hz = (int32_t)(set->channel_khz * 1000U - plan->lo_mhz * 1000000U);
	/* The LO leak and the image (LO - IF, mirrored channel) must stay in the band too. */
	if (2U * plan->lo_mhz * 1000U < set->channel_khz + 2400000U + half_bw_khz + 1U) {
		shell_error(sh, "LO %u MHz puts the image below 2400 MHz: a higher channel",
			    U(plan->lo_mhz));
		return -EINVAL;
	}
	edge_hz = llabs((long long)plan->if_hz + set->cfo_hz) + plan->bw_hz / 2U;
	if (edge_hz * 100 >= (int64_t)45 * TX_RATE_HZ) {
		shell_error(sh, "if %d + cfo %d Hz and bw %u Hz reach 0.45 of the %u Hz rate: a "
				"channel closer above a whole MHz, or a smaller cfo or bandwidth",
			    plan->if_hz, set->cfo_hz, U(plan->bw_hz), U(TX_RATE_HZ));
		return -EINVAL;
	}
	return 0;
}

static void s3tx_fill_cfg(const struct s3tx_settings *set, const struct s3tx_plan *plan,
			  struct lora_tx_cfg *cfg)
{
	lora_tx_cfg_defaults(cfg);
	cfg->sf = set->sf;
	cfg->cr = set->cr;
	cfg->crc = true;
	cfg->iq_invert = set->invert;
	cfg->sync = set->sync;
	cfg->preamble = (uint16_t)MIN(CONFIG_APP_SX_PREAMBLE, UINT16_MAX);
	cfg->bw_hz = plan->bw_hz;
	cfg->fs_hz = TX_RATE_HZ;
	cfg->if_hz = plan->if_hz;
	cfg->cfo_hz = set->cfo_hz;
	cfg->amp = (int16_t)(set->dac_peak * INT16_PER_DAC_STEP);
}

/* One frame, one transmission. */
static int s3tx_transmit(const struct shell *sh, const uint8_t *payload, size_t len,
			 struct app_s3tx_result *result)
{
	struct s3tx_plan plan;
	struct lora_tx_cfg cfg;
	struct app_s3tx_stream stream;
	int ret = s3tx_make_plan(sh, &s3tx, &plan);

	if (ret != 0) {
		return ret;
	}
	s3tx_fill_cfg(&s3tx, &plan, &cfg);
	stream.lo_mhz = plan.lo_mhz;
	stream.rate_hz = TX_RATE_HZ;
	stream.gain = s3tx.gain;
	return app_s3tx_transmit(sh, &s3tx_engine, &stream, &cfg, payload, len, result);
}

/* ---- Shell ---- */

/* slora tx cfg <MHz> <sf 5..12> <bw 203|406|812|1625> <cr 1..4> */
static int cmd_cfg(const struct shell *sh, size_t argc, char **argv)
{
	struct s3tx_settings next = s3tx;
	struct s3tx_plan plan;
	long spreading_factor, bandwidth, coding_rate;

	ARG_UNUSED(argc);
	if (app_parse_khz(sh, argv[1], &next.channel_khz) != 0 ||
	    app_shell_long(sh, argv[2], 5, 12, &spreading_factor) != 0 ||
	    app_shell_long(sh, argv[3], 1, 2000, &bandwidth) != 0 ||
	    app_shell_long(sh, argv[4], 1, 4, &coding_rate) != 0) {
		return -EINVAL;
	}
	next.sf = (uint8_t)spreading_factor;
	next.bw_arg = (uint32_t)bandwidth;
	next.cr = (uint8_t)coding_rate;
	if (s3tx_bw_hz(next.bw_arg) == 0U) {
		shell_error(sh, "bad bandwidth: %ld (203, 406, 812 or 1625 kHz)", bandwidth);
		return -EINVAL;
	}
	if (s3tx_make_plan(sh, &next, &plan) != 0) {
		return -EINVAL;
	}
	s3tx = next;
	return 0;
}

/* slora tx opt <gain> <inv 0|1> <cfo_hz> <sync> <amp 1..511> */
static int cmd_opt(const struct shell *sh, size_t argc, char **argv)
{
	struct s3tx_settings next = s3tx;
	struct s3tx_plan plan;
	long gain, invert, cfo_hz, sync, dac_peak;

	ARG_UNUSED(argc);
	if (app_shell_long(sh, argv[1], 0, 255, &gain) != 0 ||
	    app_shell_long(sh, argv[2], 0, 1, &invert) != 0 ||
	    app_shell_long(sh, argv[3], -1000000, 1000000, &cfo_hz) != 0 ||
	    app_shell_long(sh, argv[4], 0, 255, &sync) != 0 ||
	    app_shell_long(sh, argv[5], 1, DAC_PEAK_MAX, &dac_peak) != 0) {
		return -EINVAL;
	}
	if (gain > CONFIG_APP_LORA_TX_GAIN_MAX) {
		shell_error(sh, "tx gain %ld above the limit %d (CONFIG_APP_LORA_TX_GAIN_MAX)", gain,
			    CONFIG_APP_LORA_TX_GAIN_MAX);
		return -EPERM;
	}
	next.gain = (int)gain;
	next.invert = invert != 0;
	next.cfo_hz = (int32_t)cfo_hz;
	next.sync = (uint8_t)sync;
	next.dac_peak = (int)dac_peak;
	if (s3tx_make_plan(sh, &next, &plan) != 0) {
		return -EINVAL;
	}
	s3tx = next;
	return 0;
}

/* residual_hz: the TX LO's offset from the whole MHz asked for, latched at the end of the last
 * transmission (`none` before the first one or after a failed one; `lora_cap.py txcal` subtracts it). */
static int cmd_show(const struct shell *sh, size_t argc, char **argv)
{
	struct s3tx_plan plan = {0};
	int ret = s3tx_make_plan(sh, &s3tx, &plan);

	char residual[12] = "none";
	int32_t residual_hz;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (app_s3tx_lo_residual(&residual_hz)) {
		snprintk(residual, sizeof(residual), "%d", (int)residual_hz);
	}
	shell_print(sh, "tx: ch_khz=%u sf=%u bw=%u cr=%u pre=%u crc=1 sync=0x%02x inv=%u cfo=%d",
		    U(s3tx.channel_khz), s3tx.sf, U(s3tx.bw_arg), s3tx.cr,
		    U(MIN(CONFIG_APP_SX_PREAMBLE, UINT16_MAX)), s3tx.sync, s3tx.invert, (int)s3tx.cfo_hz);
	shell_print(sh, "tx: lo_mhz=%u if_hz=%d fs_hz=%u gain=%d gain_max=%d amp=%d amp_i16=%d "
			"prerender_samples=%u ring=%u valid=%u residual_hz=%s",
		    U(plan.lo_mhz), (int)plan.if_hz, U(TX_RATE_HZ), s3tx.gain,
		    CONFIG_APP_LORA_TX_GAIN_MAX, s3tx.dac_peak, s3tx.dac_peak * INT16_PER_DAC_STEP,
		    U(PRERENDER_SAMPLES), U(CONFIG_ZSDR_TX_DAC_RING_SAMPLES), ret == 0,
		    residual);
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
	app_s3tx_print_result(sh, len > 0U ? payload[0] : 0U, ret, &result);
	return ret;
}

/* slora tx send <hex> */
static int cmd_send(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t payload[PAYLOAD_SHELL_MAX];
	size_t hex_length = strlen(argv[1]);

	ARG_UNUSED(argc);
	if (hex_length == 0U || (hex_length & 1U) != 0U || hex_length / 2U > sizeof(payload) ||
	    hex2bin(argv[1], hex_length, payload, sizeof(payload)) != hex_length / 2U) {
		shell_error(sh, "bad payload: even number of hex digits, 1 to %u bytes",
			    U(sizeof(payload)));
		return -EINVAL;
	}
	return s3tx_send_one(sh, payload, hex_length / 2U);
}

/* Frames of the sequence number (mod 256) and the counting fill, over one claim of the radio. */
static int s3tx_send_series(const struct shell *sh, long count, long len, long gap_ms,
			    long *sent, uint32_t *late_total)
{
	uint8_t payload[PAYLOAD_MAX];
	int ret = app_s3tx_claim_radio(sh, &s3tx_engine);

	if (ret != 0) {
		return ret;
	}
	for (long i = 0; ret == 0 && i < count; i++) {
		struct app_s3tx_result result = {0};

		payload[0] = (uint8_t)i;
		for (long k = 1; k < len; k++) {
			payload[k] = (uint8_t)k;
		}
		ret = s3tx_transmit(sh, payload, (size_t)len, &result);
		app_s3tx_print_result(sh, (uint8_t)i, ret, &result);
		*sent += ret == 0 ? 1 : 0;
		*late_total += result.late + result.dropped;
		if (ret == 0 && gap_ms > 0 && i + 1 < count) {
			k_msleep(gap_ms);
		}
	}
	app_s3tx_release_radio(sh, &s3tx_engine);
	return ret;
}

/* slora tx sendn <n> <len> <gap_ms> */
static int cmd_sendn(const struct shell *sh, size_t argc, char **argv)
{
	long count, len, gap_ms, sent = 0;
	uint32_t late_total = 0;
	int ret;

	ARG_UNUSED(argc);
	if (app_shell_long(sh, argv[1], 1, 1000, &count) != 0 ||
	    app_shell_long(sh, argv[2], 1, PAYLOAD_MAX, &len) != 0 ||
	    app_shell_long(sh, argv[3], 0, 60000, &gap_ms) != 0) {
		return -EINVAL;
	}
	ret = s3tx_send_series(sh, count, len, gap_ms, &sent, &late_total);
	shell_print(sh, "TXN sent=%ld of %ld len=%ld late_or_dropped=%u ret=%d", sent, count, len,
		    U(late_total), ret);
	return ret;
}

/* slora tx bench: one second of samples through lora_tx_render(), no RF */
static int cmd_bench(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t payload[PAYLOAD_SHELL_MAX];
	struct s3tx_plan plan;
	struct lora_tx_cfg cfg;
	uint64_t cycles = 0, samples = 0;
	uint32_t budget_cycles = sys_clock_hw_cycles_per_sec() / TX_RATE_HZ;
	uint32_t frames = 0;
	int ret;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	for (size_t k = 0; k < sizeof(payload); k++) {
		payload[k] = (uint8_t)k;
	}
	if (s3tx_make_plan(sh, &s3tx, &plan) != 0 || app_s3tx_claim(sh, &s3tx_engine) != 0) {
		return -EINVAL;
	}
	s3tx_fill_cfg(&s3tx, &plan, &cfg);
	for (ret = 0; ret == 0 && samples < TX_RATE_HZ; frames++) {
		ret = app_s3tx_bench_frame(&s3tx_engine, &cfg, payload, sizeof(payload), &cycles, &samples);
	}
	app_s3tx_release();
	if (ret != 0 || samples == 0U) {
		shell_error(sh, "bench: frame refused: %d", ret);
		return ret != 0 ? ret : -EIO;
	}
	shell_print(sh, "bench: frames=%u samples=%u cycles_per_sample_x100=%u budget_cycles=%u "
			"load_pct=%u", U(frames), U(samples), U(cycles * 100U / samples),
		    U(budget_cycles), U(cycles * 100U / samples / budget_cycles));
	return 0;
}

static const struct shell_static_entry s3tx_entries[] = {
	SHELL_CMD_ARG(cfg, NULL, "<MHz> <sf 5..12> <bw 203|406|812|1625> <cr 1..4>", cmd_cfg, 5, 0),
	SHELL_CMD_ARG(opt, NULL, "<gain> <inv 0|1> <cfo_hz> <sync> <amp 1..511>", cmd_opt, 6, 0),
	SHELL_CMD(show, NULL, "The transmitter's settings", cmd_show),
	SHELL_CMD_ARG(send, NULL, "<hex>: one frame, up to 120 bytes", cmd_send, 2, 0),
	SHELL_CMD_ARG(sendn, NULL, "<n> <len> <gap_ms>: n frames, byte 0 is the sequence", cmd_sendn,
		      4, 0),
	SHELL_CMD(bench, NULL, "Cycles per sample of the renderer, no RF", cmd_bench),
	SHELL_CMD(dac, NULL, "The DAC player's statistics of the last frame", app_s3tx_cmd_dac),
	SHELL_SUBCMD_SET_END};

const union shell_cmd_entry lora_s3tx_cmds = {.entry = s3tx_entries};
