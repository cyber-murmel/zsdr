/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The S3 transmit engine of the apps (app_s3tx.h): claims the radio, applies the checked gain,
 * starts the zsdr stream, feeds the gapless ring with a source's samples (rendered ahead or at
 * the pace of the ring) and plays them out.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <zsdr/zsdr.h>
#include <zsdr/zsdr_tx.h>
#include <zsdr/util/cycles.h>

#include "app_s3tx.h"

#define U(x) ((unsigned int)(x))

#define TX_CHUNK_SAMPLES APP_S3TX_CHUNK_SAMPLES
/* The player starts once the ring holds its prebuffer: write that and a chunk of zeros first, so
 * the frame does not start while the transmitter ramps up.
 */
static size_t tx_lead_samples(uint32_t rate_hz)
{
	return (rate_hz / 1000U) * (CONFIG_ZSDR_TX_DAC_PREBUF_MS + 1U) + TX_CHUNK_SAMPLES;
}
/* Zeros after the frame, 1 ms. */
static size_t tx_tail_samples(uint32_t rate_hz)
{
	return rate_hz / 1000U;
}
/* Input queued ahead of the air at most: half the ring, so a late renderer never laps it. A small ring
 * cannot spare that: the DAC's filler reads up to one block (16380 outputs, 2048 inputs at x8)
 * ahead of the air, and the queue must not lap it, so then the ring less two blocks and a chunk.
 */
#define TX_RING_HALF (CONFIG_ZSDR_TX_DAC_RING_SAMPLES / 2U)
#define TX_RING_LESS_FILL (CONFIG_ZSDR_TX_DAC_RING_SAMPLES - 2U * 2048U - TX_CHUNK_SAMPLES)
#define TX_QUEUE_MAX_SAMPLES MAX(TX_RING_HALF, TX_RING_LESS_FILL)
/* No progress for this long: the player does not run. */
#define TX_STALL_MS 2000
/* The player starts the front end before the first sample and the banks flush after the last. */
#define TX_PLAYOUT_SLACK_MS 1000
#define TX_FLUSH_MS 3
/* Above the shell's own priority, below the DAC's fillers (5 by default, a smaller number runs first). */
#define TX_PRIORITY K_PRIO_PREEMPT(6)

/* One frame on its way: rendered ahead (prerendered) or at the pace of the ring. */
struct s3tx_frame {
	size_t total_samples;
	size_t pos;
	uint32_t rate_hz;
	bool prerendered;
};

/* The TX LO's PLL residual (LO minus the whole MHz asked), latched when a frame has played
 * out, before the stop: the getter is overwritten by every later retune (the RX LO after the frame).
 * Not valid before a frame, nor after a start or playout that failed. */
static int32_t s3tx_lo_residual_hz;
static bool s3tx_lo_residual_valid;

static atomic_t s3tx_active;
static int saved_priority;

bool app_s3tx_busy(void)
{
	return atomic_get(&s3tx_active) != 0;
}

bool app_s3tx_lo_residual(int32_t *residual_hz)
{
	*residual_hz = s3tx_lo_residual_hz;
	return s3tx_lo_residual_valid;
}

/* ---- The radio ---- */

/* The transmit step: at most the configured limit, set and read back, before every frame. */
static int s3tx_apply_gain(const struct shell *sh, const struct app_s3tx *eng, int gain)
{
	int ret;

	if (gain < 0 || gain > eng->gain_max) {
		shell_error(sh, "tx gain %d above the limit %d (%s)", gain, eng->gain_max,
			    eng->gain_max_name);
		return -EPERM;
	}
	ret = zsdr_tx_set_gain(gain);
	if (ret != 0) {
		shell_error(sh, "tx gain %d refused: %d", gain, ret);
		return ret;
	}
	if (zsdr_tx_get_gain() != gain) {
		shell_error(sh, "tx gain reads back %d, not %d", zsdr_tx_get_gain(), gain);
		return -EIO;
	}
	return 0;
}

/* The stream on the LO, at the checked gain, which is read again once the stream runs. */
static int s3tx_start_stream(const struct shell *sh, const struct app_s3tx *eng,
			     const struct app_s3tx_stream *stream)
{
	int ret = s3tx_apply_gain(sh, eng, stream->gain);

	if (ret != 0) {
		return ret;
	}
	/* The receiver may have left a kHz offset on the LO; the whole MHz is the transmit LO. */
	ret = zsdr_set_freq_offset(0);
	if (ret != 0 && ret != -ERANGE) {
		shell_error(sh, "lo offset failed: %d", ret);
		return ret;
	}
	s3tx_lo_residual_valid = false;
	ret = zsdr_tx_start((uint64_t)stream->lo_mhz * 1000000U, stream->rate_hz);
	if (ret != 0) {
		if (ret == -EBUSY) {
			shell_error(sh, "tx start refused: the receiver or the player is busy");
		} else {
			shell_error(sh, "tx start failed: %d (LO %u MHz)", ret, U(stream->lo_mhz));
		}
		return ret;
	}
	if (zsdr_tx_get_gain() != stream->gain || zsdr_tx_get_gain() > eng->gain_max) {
		(void)zsdr_tx_stop();
		shell_error(sh, "tx gain changed to %d at the start: stopped", zsdr_tx_get_gain());
		return -EIO;
	}
	return 0;
}

/* ---- The ring ---- */

/* One chunk into the ring once it has room; a player that does not run is an error. */
static int s3tx_write_paced(const struct zsdr_iq16 *samples, size_t count)
{
	int64_t stall_deadline_ms = k_uptime_get() + TX_STALL_MS;
	int taken;

	while (zsdr_tx_dac_queued() >= TX_QUEUE_MAX_SAMPLES) {
		if (k_uptime_get() > stall_deadline_ms) {
			return -ETIMEDOUT;
		}
		k_usleep(300);
	}
	taken = zsdr_tx_write(samples, count);
	return taken < 0 ? taken : 0;
}

static int s3tx_write_zeros(const struct app_s3tx *eng, size_t count)
{
	int ret = 0;

	memset(eng->chunk, 0, TX_CHUNK_SAMPLES * sizeof(*eng->chunk));
	for (size_t done = 0; ret == 0 && done < count; done += TX_CHUNK_SAMPLES) {
		ret = s3tx_write_paced(eng->chunk, MIN(count - done, (size_t)TX_CHUNK_SAMPLES));
	}
	return ret;
}

/* The next samples of the frame: a slice of the pre-rendered one, or rendered into the chunk. */
static size_t s3tx_next_chunk(const struct app_s3tx *eng, struct s3tx_frame *frame,
			      const struct zsdr_iq16 **chunk)
{
	size_t room = MIN(frame->total_samples - frame->pos, (size_t)TX_CHUNK_SAMPLES);
	size_t got;

	if (frame->prerendered) {
		*chunk = &eng->prerender[frame->pos];
		got = room;
	} else {
		got = eng->source->render(eng->source->state, eng->chunk, room);
		*chunk = eng->chunk;
	}
	frame->pos += got;
	return got;
}

static void s3tx_collect_stats(const struct s3tx_frame *frame, struct app_s3tx_result *result)
{
	struct zsdr_tx_dac_stats dac;

	/* Before the stream runs dry: the zeros after the tail are not under-runs of the frame. */
	zsdr_tx_dac_get_stats(&dac);
	result->samples = frame->total_samples;
	/* Every restart also counts as an error: count it once. */
	result->late = dac.underruns + dac.restarts;
	result->dropped = (uint32_t)dac.dropped;
	result->prerendered = frame->prerendered;
}

/* Lead of zeros, the frame, tail of zeros. */
static int s3tx_feed(const struct app_s3tx *eng, struct s3tx_frame *frame,
		     struct app_s3tx_result *result)
{
	int ret = s3tx_write_zeros(eng, tx_lead_samples(frame->rate_hz));

	while (ret == 0 && frame->pos < frame->total_samples) {
		const struct zsdr_iq16 *chunk;
		size_t chunk_samples = s3tx_next_chunk(eng, frame, &chunk);

		ret = chunk_samples == 0U ? -EIO : s3tx_write_paced(chunk, chunk_samples);
	}
	if (ret == 0) {
		ret = s3tx_write_zeros(eng, tx_tail_samples(frame->rate_hz));
	}
	s3tx_collect_stats(frame, result);
	return ret;
}

static int s3tx_wait_playout(const struct s3tx_frame *frame)
{
	int64_t deadline_ms = k_uptime_get() + frame->total_samples / (frame->rate_hz / 1000U) +
				 TX_PLAYOUT_SLACK_MS;

	while (zsdr_tx_dac_queued() > 0U) {
		if (k_uptime_get() > deadline_ms) {
			return -ETIMEDOUT;
		}
		k_usleep(500);
	}
	/* The last blocks still sit in the DAC's two banks. */
	k_msleep(TX_FLUSH_MS);
	return 0;
}

/* Encode and, if it fits the buffer, render the whole frame before the radio is on. */
static int s3tx_prepare_frame(const struct app_s3tx *eng, const void *cfg, const uint8_t *payload,
			      size_t len, struct s3tx_frame *frame)
{
	const struct app_s3tx_source *src = eng->source;
	int total = src->init(src->state, cfg, payload, len);

	if (total < 0) {
		return total;
	}
	frame->total_samples = (size_t)total;
	frame->pos = 0;
	frame->prerendered = false;
	if ((size_t)total > eng->prerender_samples) {
		return 0;
	}
	if (src->render(src->state, eng->prerender, (size_t)total) != (size_t)total) {
		return -EIO;
	}
	frame->prerendered = true;
	return 0;
}

/* The engine's buffers are what the engine writes to: a short chunk would be overflowed. */
static int s3tx_check_engine(const struct shell *sh, const struct app_s3tx *eng)
{
	if (eng->chunk == NULL || eng->chunk_samples < TX_CHUNK_SAMPLES) {
		if (sh != NULL) {
			shell_error(sh, "tx engine: chunk buffer of %u samples, %u needed",
				    eng->chunk == NULL ? 0U : U(eng->chunk_samples),
				    U(TX_CHUNK_SAMPLES));
		}
		return -EINVAL;
	}
	return 0;
}

/* The lead must fit the ring with room to spare, or the player never starts. */
static int s3tx_check_stream(const struct shell *sh, const struct app_s3tx_stream *stream)
{
	if (stream->rate_hz < 1000U) {
		shell_error(sh, "tx rate %u Hz is below 1 kS/s", U(stream->rate_hz));
		return -EINVAL;
	}
	if (tx_lead_samples(stream->rate_hz) >= TX_QUEUE_MAX_SAMPLES) {
		shell_error(sh, "the ring is too small for the prebuffer at %u Hz: "
				"ZSDR_TX_DAC_RING_SAMPLES or ..._PREBUF_MS", U(stream->rate_hz));
		return -EINVAL;
	}
	return 0;
}

int app_s3tx_transmit(const struct shell *sh, const struct app_s3tx *eng,
		      const struct app_s3tx_stream *stream, const void *cfg, const uint8_t *payload,
		      size_t len, struct app_s3tx_result *result)
{
	struct s3tx_frame frame;
	int ret = s3tx_check_engine(sh, eng);

	if (ret == 0) {
		ret = s3tx_check_stream(sh, stream);
	}
	if (ret != 0) {
		return ret;
	}
	ret = s3tx_prepare_frame(eng, cfg, payload, len, &frame);
	frame.rate_hz = stream->rate_hz;
	if (ret != 0) {
		shell_error(sh, "frame refused: %d", ret);
		return ret;
	}
	ret = s3tx_start_stream(sh, eng, stream);
	if (ret != 0) {
		return ret;
	}
	ret = s3tx_feed(eng, &frame, result);
	if (ret == 0) {
		ret = s3tx_wait_playout(&frame);
	}
	if (ret == 0) {
		/* After the player's retune (temperature model), before the stop hands the LO back. */
		s3tx_lo_residual_hz = zsdr_get_lo_residual_hz();
		s3tx_lo_residual_valid = true;
	}
	(void)zsdr_tx_stop();
	return ret;
}

/* ---- Claiming the transmitter ---- */

int app_s3tx_claim(const struct shell *sh, const struct app_s3tx *eng)
{
	int ret = s3tx_check_engine(sh, eng);

	if (ret != 0) {
		return ret;
	}
	if (eng->rx_running()) {
		shell_error(sh, "%s", eng->rx_busy_msg);
		return -EBUSY;
	}
	if (!atomic_cas(&s3tx_active, 0, 1)) {
		shell_error(sh, "the transmitter is busy");
		return -EBUSY;
	}
	saved_priority = k_thread_priority_get(k_current_get());
	if (saved_priority > TX_PRIORITY) {
		k_thread_priority_set(k_current_get(), TX_PRIORITY);
	}
	return 0;
}

void app_s3tx_release(void)
{
	k_thread_priority_set(k_current_get(), saved_priority);
	atomic_set(&s3tx_active, 0);
}

int app_s3tx_claim_radio(const struct shell *sh, const struct app_s3tx *eng)
{
	int ret = app_s3tx_claim(sh, eng);

	if (ret != 0) {
		return ret;
	}
	ret = eng->radio_up(sh);
	if (ret != 0) {
		app_s3tx_release();
	}
	return ret;
}

void app_s3tx_release_radio(const struct shell *sh, const struct app_s3tx *eng)
{
	(void)eng->radio_restore(sh);
	app_s3tx_release();
}

/* ---- Shell helpers ---- */

void app_s3tx_print_result(const struct shell *sh, unsigned int seq, int ret,
			   const struct app_s3tx_result *result)
{
	if (ret != 0) {
		shell_print(sh, "TX %u fail err=%d", seq, ret);
		return;
	}
	shell_print(sh, "TX %u ok samples=%u late=%u drop=%u pre=%u", seq, U(result->samples),
		    U(result->late), U(result->dropped), result->prerendered);
}

int app_s3tx_bench_frame(const struct app_s3tx *eng, const void *cfg, const uint8_t *payload,
			 size_t len, uint64_t *cycles, uint64_t *samples)
{
	const struct app_s3tx_source *src = eng->source;
	size_t rendered;
	int ret = s3tx_check_engine(NULL, eng);

	if (ret != 0) {
		return ret;
	}
	ret = src->init(src->state, cfg, payload, len);
	if (ret < 0) {
		return ret;
	}
	do {
		uint32_t start_cycles = zsdr_cycles();

		rendered = src->render(src->state, eng->chunk, TX_CHUNK_SAMPLES);
		*cycles += (uint32_t)(zsdr_cycles() - start_cycles);
		*samples += rendered;
	} while (rendered == TX_CHUNK_SAMPLES);
	return 0;
}

int app_s3tx_cmd_dac(const struct shell *sh, size_t argc, char **argv)
{
	struct zsdr_tx_dac_stats dac;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	zsdr_tx_dac_get_stats(&dac);
	shell_print(sh, "dac: played=%u dropped=%u underruns=%u overruns=%u switches=%u errors=%u "
			"restarts=%u interp=%u elapsed_us=%u simd=%u/%u",
		    U(dac.played), U(dac.dropped), U(dac.underruns), U(dac.overruns),
		    U(dac.switches), U(dac.errors), U(dac.restarts), U(dac.interp),
		    U(dac.elapsed_us), dac.simd, dac.simd8);
	shell_print(sh, "dac: fill_us=%u/%u blocks=%u/%u cpu=%u/%u fill_us_max=%u slack_us_min=%d "
			"wake_late_us_max=%u idle_us_max=%u switch_us_max=%u start_margin_us=%d",
		    U(dac.fill_us[0]), U(dac.fill_us[1]), U(dac.fill_blocks[0]),
		    U(dac.fill_blocks[1]), U(dac.fill_cpu[0]), U(dac.fill_cpu[1]),
		    U(dac.fill_us_max), (int)dac.slack_us_min, U(dac.wake_late_us_max),
		    U(dac.idle_us_max), U(dac.switch_us_max), (int)dac.start_margin_us);
	return 0;
}
