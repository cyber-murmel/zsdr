/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The radio of the browser SDR, after apps/vrt_49_2's rx_radio.c without the receive modes, the cells and the
 * half duplex owner: a thread runs zsdr_diag16_run() for the wanted settings, and starts again when they change.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr.h>
#include <zsdr/zsdr_diag16.h>
#include <zsdr/zsdr_place.h>
#include <zsdr/zsdr_rx.h>

#include "pack.h"
#include "radio.h"
#include "ring.h"
#include "stream.h"
#include "verify.h"

LOG_MODULE_REGISTER(radio, LOG_LEVEL_INF);

extern bool zsdr_ready;

/*
 * A library built for the 80 MS/s start (WIDE4, which the web build has for vrt_49_2): this stack, 4096 as vrt_49_2's, and
 * the thread object stay out of the extension's bss whether or not this app offers 80 MS/s. In the bss (1920 B or
 * 4096 B alike) they hung cb1 at the first 4 MS/s stream (2026-12-19): the placement matters, not the size.
 */
#ifdef CONFIG_ZSDR_DIAG16_WIDE4
#define STACK_SIZE 4096
#else
#define STACK_SIZE 1920
#endif
#define PRIO       K_PRIO_PREEMPT(2)
#define WAKE_NODES 4U
/* the bandwidth the filter gets is the rate in MHz, not below this */
#define BW_MIN_MHZ 13U
#define POLL_MS    200U
/* the wait after a start of an 8+8 bit rate that gave no node: no clean phase, no data, not a busy loop of attempts */
#define NODELESS_RETRY_MS 50U
/* the run ends at the next node, the loops poll POLL_MS and the retry waits are shorter than this */
#define STOP_JOIN_MS 3000

/*
 * With the 80 MS/s start the stack is not in the extension's bss (TCM group 3 as the host's BANK2 heap, which a burst owns):
 * place.h puts it in PSRAM, as an object the host defines.
 */
#ifdef CONFIG_ZSDR_DIAG16_WIDE4
ZSDR_STACK_DEFINE(zsdr_web_radio_stack, STACK_SIZE);
#else
static K_THREAD_STACK_DEFINE(zsdr_web_radio_stack, STACK_SIZE);
#endif
#if defined(MULTIAPP_NAME) && defined(CONFIG_ZSDR_DIAG16_WIDE4)
/* the thread object of the bursts' caller is outside TCM group 3 (the host defines it), as its stack (place.h) */
ZSDR_RAM_BUF_DEFINE(struct k_thread, radio_thread, , __alignof__(struct k_thread));
#else
static struct k_thread radio_thread;
#endif
static K_SEM_DEFINE(kick, 0, 1);
static struct k_spinlock lock;
static atomic_t quit;
static bool thread_started;

static struct radio_state want = {
	.freq_hz = 2437000000ULL,
	.rate_sps = 1250000U,
	.gain = 0,
	.on = false,
	.gen = 1U,
};
/* what the radio holds: the tune and the gain are set again only on a change */
static struct radio_state have;
static bool have_valid;
static int gain_max;
/* the generation the running ring serves */
static uint32_t run_gen;
static bool run_first;
static uint32_t run_rate_sps;
static struct radio_state run_state;
/* log2 of the bytes of a sample (8+8 bit: 1, 4+4 bit: 0): the ring's byte index to the sample index */
static unsigned int run_shift;
/* the run is an 80 MS/s one: its first nodes wait for the check (verify.h) */
static bool run_wide;
/* the generation whose start gave up, and the starts refused in a row */
static uint32_t failed_gen;
#ifdef CONFIG_ZSDR_WEB_RX80
static struct vrt_refusals refusals = {.gen = -1};

/* The run's first node came: the refusals before it are over. */
static void note_run_flowing(void)
{
	vrt_refusals_flowed(&refusals);
}
#else
static inline void note_run_flowing(void)
{
}
#endif

int radio_lsb_window(bool agc_gain)
{
#ifdef CONFIG_ZSDR_WEB_RX80
	unsigned int margin;
	int lsb;

	return vrt_lsb_policy(agc_gain, 0, CONFIG_ZSDR_WEB_RX80_LSB_AGC, &lsb, &margin) == VRT_LSB_FROM_LEVEL ? 0 : lsb;
#else
	ARG_UNUSED(agc_gain);
	return 0;
#endif
}

int radio_ack_lsb(void)
{
	struct radio_state state;

	radio_get(&state);
	return state.rate_sps == VRT_RATE_4BIT_HZ ? radio_lsb_window(state.gain == ZSDR_RX_GAIN_AUTO) : 0;
}

uint64_t radio_boot_index(uint32_t rate_sps)
{
	uint64_t cycles = k_cycle_get_64();
	uint32_t cycles_per_sec = sys_clock_hw_cycles_per_sec();

	/* split into whole seconds and the remainder so the product stays within 64 bits for any uptime */
	return (cycles / cycles_per_sec) * rate_sps + (cycles % cycles_per_sec) * rate_sps / cycles_per_sec;
}

int radio_gain_max(void)
{
	return gain_max;
}

void radio_get(struct radio_state *state)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	*state = want;
	if (have_valid) {
		state->freq_hz = have.freq_hz;
	}
	k_spin_unlock(&lock, key);
}

uint32_t radio_gen(void)
{
	return want.gen;
}

static uint32_t change(void (*set)(const void *), const void *value)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint32_t gen;

	set(value);
	want.gen++;
	gen = want.gen;
	k_spin_unlock(&lock, key);
	k_sem_give(&kick);
	return gen;
}

static void set_freq(const void *value)
{
	want.freq_hz = *(const uint64_t *)value;
	/* the old centre is stale until the radio tuned again */
	have_valid = false;
}

static void set_rate(const void *value)
{
	want.rate_sps = *(const uint32_t *)value;
}

static void set_gain(const void *value)
{
	want.gain = *(const int *)value;
}

static void set_on(const void *value)
{
	want.on = *(const bool *)value;
}

uint32_t radio_set_freq(uint64_t freq_hz)
{
	return change(set_freq, &freq_hz);
}

uint32_t radio_set_rate(uint32_t sps)
{
	return change(set_rate, &sps);
}

uint32_t radio_set_gain(int gain)
{
	return change(set_gain, &gain);
}

uint32_t radio_set_on(bool enabled)
{
	return change(set_on, &enabled);
}

/* Tune, gain and bandwidth for the settings; 0 or the tune's -errno. */
static int apply(const struct radio_state *state, uint64_t *centre_hz)
{
	static uint64_t tuned_hz;
	static uint64_t tuned_for_hz;
	static bool tuned_valid;
	static int gain_set = -2;
	static uint32_t bw_for_sps;
	int ret = 0;

	if (!tuned_valid || state->freq_hz != tuned_for_hz) {
		uint32_t mhz = (uint32_t)((state->freq_hz + 500000U) / 1000000U);
		int32_t rest = (int32_t)((int64_t)state->freq_hz - (int64_t)mhz * 1000000);
		int32_t khz = (rest + (rest < 0 ? -500 : 500)) / 1000;

		ret = zsdr_set_lo(mhz, khz);
		if (ret != 0) {
			LOG_ERR("%u MHz: %d, no stream", mhz, ret);
			tuned_valid = false;
			return ret;
		}
		tuned_for_hz = state->freq_hz;
		tuned_hz = (uint64_t)((int64_t)mhz * 1000000 + (int64_t)khz * 1000);
		tuned_valid = true;
	}
	if (state->gain != gain_set) {
		(void)zsdr_rx_set_gain(state->gain);
		gain_set = state->gain;
	}
	if (state->rate_sps != bw_for_sps) {
		uint32_t min_mhz, max_mhz;

		zsdr_rx_bandwidth_range(&min_mhz, &max_mhz);
		(void)zsdr_rx_set_bandwidth(CLAMP(MAX(state->rate_sps / 1000000U, BW_MIN_MHZ), min_mhz, max_mhz));
		bw_for_sps = state->rate_sps;
	}
	*centre_hz = (uint64_t)((int64_t)tuned_hz + zsdr_get_lo_residual_hz());
	return 0;
}

static bool node_valid(void *arg)
{
	return zsdr_diag16_node_valid(*(uint64_t *)arg);
}

/*
 * The first node of an 80 MS/s run waits for the check of the run (verify.h): its nodes are dropped until the answer, and a
 * run that is not the engine's is ended here (radio_entry() says so). False: this node goes no further.
 */
static bool verify_allows_first_node(void)
{
	if (!run_wide) {
		return true;
	}
	switch (ws_verify_step()) {
	case WS_VERIFY_WAIT:
		return false;
	case WS_VERIFY_STOP:
		zsdr_diag16_stop();
		return false;
	default:
		return true;
	}
}

static void ring_sink(void *user, uint8_t *node, uint64_t index_bytes)
{
	uint64_t node_index_bytes;

	ARG_UNUSED(user);
	/* zsdr_diag16_run() clears a stop requested just before it starts: this ends that run. */
	if (radio_gen() != run_gen) {
		zsdr_diag16_stop();
		return;
	}
	if (run_first && !verify_allows_first_node()) {
		return;
	}
	/* index_bytes counts bytes: two to a sample (8+8 bit), one at 80 MS/s (4+4 bit) */
	if (run_first) {
		run_first = false;
		note_run_flowing();
		stream_run_start(&run_state, radio_boot_index(run_rate_sps), index_bytes >> run_shift);
	}
	node_index_bytes = index_bytes;
	stream_node(node + ZSDR_DIAG16_HOLE, node_index_bytes >> run_shift, node_valid, &node_index_bytes);
}

BUILD_ASSERT(!IS_ENABLED(CONFIG_ZSDR_WEB_PIE) || ZSDR_DIAG16_HOLE % 16U == 0U,
	     "the PIE copy needs 16 byte aligned nodes");

#ifdef CONFIG_ZSDR_WEB_RX80

static bool is_wide(const struct radio_state *state)
{
	return state->rate_sps == VRT_RATE_4BIT_HZ;
}

/*
 * 80 MS/s, 4+4 bit items as vrt_49_2 starts them: the window of the 4 bits by vrt_lsb_policy() (fixed with the automatic
 * gain, the level's choice plus a step with a fixed gain), no DC servo, the bursts of the start with the sender held still.
 */
static void configure_wide4(struct zsdr_diag16_cfg *cfg, const struct radio_state *state)
{
	unsigned int margin;
	int lsb;

	(void)vrt_lsb_policy(state->gain == ZSDR_RX_GAIN_AUTO, 0, CONFIG_ZSDR_WEB_RX80_LSB_AGC, &lsb, &margin);
	cfg->wide4 = true;
	cfg->dc_correct = false;
	cfg->lsb = (int8_t)lsb;
	cfg->lsb_margin = (uint8_t)margin;
	cfg->hold = ring_hold;
}

/*
 * A start of the 80 MS/s ring that gave no node: the wait before the next one (ms), or 0 for "gives up until a setting
 * changes". At about 6 of 90 boots the library finds no clean synchronizer edge (-EIO) up to 7 starts in a row and then
 * finds one: ZSDR_WEB_RX80_TRIES starts in all, as vrt_49_2.
 */
static uint32_t refused_wide_wait_ms(const struct radio_state *state, int ret)
{
	const unsigned int refused_run = vrt_refusals_add(&refusals, state->gen);

	if (vrt_rx80_giveup(ret, refused_run, CONFIG_ZSDR_WEB_RX80_TRIES)) {
		failed_gen = state->gen;
		LOG_ERR("ring: %u S/s did not start after %u tries (%d): off until a setting changes", state->rate_sps,
			refused_run, ret);
		return 0U;
	}
	return CONFIG_ZSDR_WEB_RX80_RETRY_MS;
}

/* The check found the run wrong: the next start tries the other edge first, and this one counts as refused. */
static int apply_verify_verdict(int ret)
{
	unsigned int edge;

	if (!ws_verify_take_wrong(&edge)) {
		return ret;
	}
	zsdr_diag16_edge_first(edge == ZSDR_DIAG16_SYNC_POS ? ZSDR_DIAG16_SYNC_NEG : ZSDR_DIAG16_SYNC_POS);
	return ret == 0 ? -EIO : ret;
}

#else

static inline bool is_wide(const struct radio_state *state)
{
	ARG_UNUSED(state);
	return false;
}

static inline void configure_wide4(struct zsdr_diag16_cfg *cfg, const struct radio_state *state)
{
	ARG_UNUSED(cfg);
	ARG_UNUSED(state);
}

static inline uint32_t refused_wide_wait_ms(const struct radio_state *state, int ret)
{
	ARG_UNUSED(state);
	ARG_UNUSED(ret);
	return 0U;
}

static inline int apply_verify_verdict(int ret)
{
	return ret;
}

#endif

/* The wait before the next start after one that gave no node (0: none, wait for a new setting). */
static uint32_t refused_wait_ms(const struct radio_state *state, int ret)
{
	return is_wide(state) ? refused_wide_wait_ms(state, ret) : NODELESS_RETRY_MS;
}

/* One start of the ring for `state` and its run: the library's result; *flowed is whether a node reached the stream. */
static int run_ring(const struct radio_state *state, bool *flowed)
{
	struct zsdr_diag16_cfg cfg = {
		.rate_hz = state->rate_sps,
		.wake_nodes = WAKE_NODES,
		/* Only a fixed gain has the one setting of the DC DACs to find. */
		.dc_correct = state->gain != ZSDR_RX_GAIN_AUTO,
		.phase_required = true,
		.sink = ring_sink,
		.lsb = ZSDR_DIAG16_LSB_AUTO,
	};
	struct zsdr_diag16_stats stats = {0};
	int ret;

	run_wide = is_wide(state);
	run_shift = vrt_bytes_per_sample(state->rate_sps) - 1U;
	if (run_wide) {
		configure_wide4(&cfg, state);
	}
	ws_verify_arm(run_wide);
	ret = zsdr_diag16_run(&cfg, &stats);
	ws_verify_settle();
	ret = apply_verify_verdict(ret);
	*flowed = !run_first;
	return ret;
}

/* After a refused start: the log line and the wait before the next one (none when the start gave up). */
static void wait_after_refusal(const struct radio_state *state, int ret, bool flowed)
{
	const uint32_t wait_ms = flowed ? NODELESS_RETRY_MS : refused_wait_ms(state, ret);

	LOG_WRN("ring: %u S/s refused (%d)", state->rate_sps, ret);
	if (wait_ms != 0U) {
		(void)k_sem_take(&kick, K_MSEC(wait_ms));
	}
}

static void radio_entry(void *p1, void *p2, void *p3)
{
	uint32_t backoff_ms = POLL_MS;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	ws_pack_pie_start();
	LOG_INF("radio: PIE %s", ws_pack_pie_active() ? "on (self-check passed)" : "off");
	while (atomic_get(&quit) == 0) {
		struct radio_state state;
		uint64_t centre_hz;
		bool flowed;
		int ret;

		k_sem_reset(&kick);
		radio_get(&state);
		if (!state.on || state.gen == failed_gen) {
			/* off, or the start gave up for these settings: nothing changes until a request does */
			(void)k_sem_take(&kick, K_MSEC(POLL_MS));
			continue;
		}
		ret = apply(&state, &centre_hz);
		if (ret != 0) {
			/* it cannot tune: try again, ever less often, until a request changes it */
			(void)k_sem_take(&kick, K_MSEC(backoff_ms));
			backoff_ms = MIN(backoff_ms * 2U, 2000U);
			continue;
		}
		backoff_ms = POLL_MS;
		if (radio_gen() != state.gen) {
			continue;
		}
		k_spinlock_key_t key = k_spin_lock(&lock);

		have.freq_hz = centre_hz;
		have_valid = (want.gen == state.gen);
		k_spin_unlock(&lock, key);
		state.freq_hz = centre_hz;
		run_state = state;
		run_gen = state.gen;
		run_rate_sps = state.rate_sps;
		run_first = true;
		ret = run_ring(&state, &flowed);
		stream_run_end();
		if (ret != 0) {
			wait_after_refusal(&state, ret, flowed);
		}
	}
}

int radio_init(void)
{
	int ret = zsdr_init();

	if (ret != 0) {
		LOG_ERR("radio: %d", ret);
		return ret;
	}
	atomic_set(&quit, 0);
	ret = ws_verify_start();
	if (ret != 0) {
		LOG_ERR("radio: the check of 80 MS/s runs: %d", ret);
		return ret;
	}
	gain_max = zsdr_rx_gain_max();
	LOG_INF("radio up, gain 0 to %d", gain_max);
	/* a host object: it outlives an unload, so the thread of the last load is still in it */
	memset(&radio_thread, 0, sizeof(radio_thread));
	k_thread_create(&radio_thread, zsdr_web_radio_stack, K_THREAD_STACK_SIZEOF(zsdr_web_radio_stack), radio_entry, NULL, NULL,
			NULL, PRIO, 0, K_FOREVER);
	k_thread_name_set(&radio_thread, "ws_radio");
#if IS_ENABLED(CONFIG_SCHED_CPU_MASK)
	if (k_thread_cpu_pin(&radio_thread, 1) != 0) {
		LOG_ERR("pinning the radio thread to CPU 1 failed, no PIE");
		ws_pack_pie_refuse();
	}
#else
	ws_pack_pie_refuse();
#endif
	thread_started = true;
	k_thread_start(&radio_thread);
	return 0;
}

int radio_stop(void)
{
	int ret;

	if (!thread_started) {
		return 0;
	}
	atomic_set(&quit, 1);
	/* a new generation ends the run at its next node (ring_sink); the stop and the kick end a wait or an idle poll */
	(void)radio_set_on(false);
	zsdr_diag16_stop();
	k_sem_give(&kick);
	ret = k_thread_join(&radio_thread, K_MSEC(STOP_JOIN_MS));
	if (ret != 0) {
		LOG_ERR("radio thread does not end (%d)", ret);
		return ret;
	}
	thread_started = false;
	return ws_verify_end();
}
