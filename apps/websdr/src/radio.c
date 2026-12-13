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
#include <zsdr/zsdr_rx.h>

#include "radio.h"
#include "stream.h"

LOG_MODULE_REGISTER(radio, LOG_LEVEL_INF);

extern bool zsdr_ready;

#define STACK_SIZE 1920
#define PRIO       K_PRIO_PREEMPT(2)
#define WAKE_NODES 4U
/* the bandwidth the filter gets is the rate in MHz, not below this */
#define BW_MIN_MHZ 13U
#define POLL_MS    200U

static K_THREAD_STACK_DEFINE(radio_stack, STACK_SIZE);
static struct k_thread radio_thread;
static K_SEM_DEFINE(kick, 0, 1);
static struct k_spinlock lock;

static struct radio_state want = {
	.freq_hz = 2437000000ULL,
	.rate_hz = 1250000U,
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
static uint32_t run_rate;
static struct radio_state run_state;

uint64_t radio_boot_index(uint32_t rate)
{
	uint64_t cycles = k_cycle_get_64();
	uint32_t cycles_per_sec = sys_clock_hw_cycles_per_sec();

	/* seconds since boot, exactly, from the cycle counter, then the rate takes over */
	return (cycles / cycles_per_sec) * rate + (cycles % cycles_per_sec) * rate / cycles_per_sec;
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
	want.rate_hz = *(const uint32_t *)value;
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
static int apply(const struct radio_state *state, uint64_t *centre)
{
	static uint64_t tuned_hz;
	static uint64_t tuned_for;
	static bool tuned_valid;
	static int gain_set = -2;
	static uint32_t bw_for;
	int ret = 0;

	if (!tuned_valid || state->freq_hz != tuned_for) {
		uint32_t mhz = (uint32_t)((state->freq_hz + 500000U) / 1000000U);
		int32_t rest = (int32_t)((int64_t)state->freq_hz - (int64_t)mhz * 1000000);
		int32_t khz = (rest + (rest < 0 ? -500 : 500)) / 1000;

		ret = zsdr_set_lo(mhz, khz);
		if (ret != 0) {
			LOG_ERR("%u MHz: %d, no stream", mhz, ret);
			tuned_valid = false;
			return ret;
		}
		tuned_for = state->freq_hz;
		tuned_hz = (uint64_t)((int64_t)mhz * 1000000 + (int64_t)khz * 1000);
		tuned_valid = true;
	}
	if (state->gain != gain_set) {
		(void)zsdr_rx_set_gain(state->gain);
		gain_set = state->gain;
	}
	if (state->rate_hz != bw_for) {
		uint32_t min_mhz, max_mhz;

		zsdr_rx_bandwidth_range(&min_mhz, &max_mhz);
		(void)zsdr_rx_set_bandwidth(CLAMP(MAX(state->rate_hz / 1000000U, BW_MIN_MHZ), min_mhz, max_mhz));
		bw_for = state->rate_hz;
	}
	*centre = (uint64_t)((int64_t)tuned_hz + zsdr_get_lo_residual_hz());
	return 0;
}

static bool node_valid(void *arg)
{
	return zsdr_diag16_node_valid(*(uint64_t *)arg);
}

static void ring_sink(void *user, uint8_t *node, uint64_t index)
{
	uint64_t node_index;

	ARG_UNUSED(user);
	/* zsdr_diag16_run() clears a stop requested just before it starts: this ends that run. */
	if (radio_gen() != run_gen) {
		zsdr_diag16_stop();
		return;
	}
	/* index counts bytes, two to a sample (8+8 bit) */
	if (run_first) {
		run_first = false;
		stream_run_start(&run_state, radio_boot_index(run_rate), index >> 1);
	}
	node_index = index;
	stream_node(node + ZSDR_DIAG16_HOLE, node_index >> 1, node_valid, &node_index);
}

static void radio_entry(void *p1, void *p2, void *p3)
{
	uint32_t backoff = POLL_MS;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		struct radio_state state;
		struct zsdr_diag16_cfg cfg = {0};
		struct zsdr_diag16_stats stats = {0};
		uint64_t centre;
		int ret;

		k_sem_reset(&kick);
		radio_get(&state);
		if (!state.on) {
			(void)k_sem_take(&kick, K_MSEC(POLL_MS));
			continue;
		}
		ret = apply(&state, &centre);
		if (ret != 0) {
			/* it cannot tune: try again, ever less often, until a request changes it */
			(void)k_sem_take(&kick, K_MSEC(backoff));
			backoff = MIN(backoff * 2U, 2000U);
			continue;
		}
		backoff = POLL_MS;
		if (radio_gen() != state.gen) {
			continue;
		}
		k_spinlock_key_t key = k_spin_lock(&lock);

		have.freq_hz = centre;
		have_valid = (want.gen == state.gen);
		k_spin_unlock(&lock, key);
		state.freq_hz = centre;
		run_state = state;
		run_gen = state.gen;
		run_rate = state.rate_hz;
		run_first = true;
		cfg.rate_hz = state.rate_hz;
		cfg.wake_nodes = WAKE_NODES;
		/* Only a fixed gain has the one setting of the DC DACs to find. */
		cfg.dc_correct = state.gain != ZSDR_RX_GAIN_AUTO;
		cfg.phase_required = true;
		cfg.sink = ring_sink;
		cfg.lsb = ZSDR_DIAG16_LSB_AUTO;
		ret = zsdr_diag16_run(&cfg, &stats);
		stream_run_end();
		if (ret != 0) {
			LOG_WRN("ring: %u S/s refused (%d)", state.rate_hz, ret);
			/* no clean phase, no data: not a busy loop of attempts */
			(void)k_sem_take(&kick, K_MSEC(50));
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
	gain_max = zsdr_rx_gain_max();
	LOG_INF("radio up, gain 0 to %d", gain_max);
	k_thread_create(&radio_thread, radio_stack, K_THREAD_STACK_SIZEOF(radio_stack), radio_entry, NULL, NULL,
			NULL, PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&radio_thread, "ws_radio");
	return 0;
}
