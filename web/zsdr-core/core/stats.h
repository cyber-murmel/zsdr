/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Counters of the core, one double each (exact to 2^53), read by the front end as a Float64Array. */
#ifndef ZSDR_STATS_H
#define ZSDR_STATS_H

enum zsdr_stat {
	ZSDR_STAT_PACKETS,
	ZSDR_STAT_BYTES,
	ZSDR_STAT_SAMPLES,         /* samples fed to the spectrum or dropped, gated ones not included. Books:
			    * samples = (frames analysed + frames dropped) * fft_size + the open partial frame + discarded */
	ZSDR_STAT_GAPS,            /* VRT data packet counter jumps (lost packets), not counted across an epoch change */
	ZSDR_STAT_LOSS,            /* data packets whose trailer flags sample loss */
	ZSDR_STAT_PARSE_ERRORS,
	ZSDR_STAT_FRAMES_ANALYSED, /* FFT frames run; times fft_size equals the samples analysed */
	ZSDR_STAT_FRAMES_DROPPED,  /* FFT frames the caller chose not to run (zsdr_drop_vrt) */
	ZSDR_STAT_ROWS,
	ZSDR_STAT_ROWS_LOST,       /* rows finished while the row queue was full */
	ZSDR_STAT_SAMPLES_GATED,   /* samples discarded while waiting for the context of a new epoch */
	ZSDR_STAT_EPOCH,           /* settings epoch of the last context, -1 before the first */
	ZSDR_STAT_FREQ_HZ,
	ZSDR_STAT_RATE_HZ,
	ZSDR_STAT_GAIN_DB,         /* negative: auto */
	ZSDR_STAT_FAILED,          /* the last context reported a failed start */
	ZSDR_STAT_CONTEXTS,
	ZSDR_STAT_SAMPLES_DISCARDED, /* samples of a partial frame thrown away by a change of settings, a reconnect or a frame
				     * break */
	ZSDR_STAT_STREAM_TIME_S,   /* time stamp of the last data packet that passed the epoch gate: the stream's own
				    * clock (the board stamps sample time), 0 before the first */
	ZSDR_STAT_ITEM_BITS,       /* bits of an I or Q item in the data packets, from the last context: 8 or 4
				    * (8 before one) */
	ZSDR_STAT_FORMAT_ERRORS,   /* contexts with a payload format the core cannot read, and data packets under one */
	ZSDR_STAT_FRAME_BREAKS,    /* partial frames thrown away because the stream was discontinuous (counter gap, loss
				    * flag or time stamp jump), so that no frame mixes samples from both sides of a gap */
	ZSDR_STAT_COUNT
};

extern double stats_values[ZSDR_STAT_COUNT];

static inline void stats_add(enum zsdr_stat stat, double amount)
{
	stats_values[stat] += amount;
}

static inline void stats_set(enum zsdr_stat stat, double value)
{
	stats_values[stat] = value;
}

#endif
