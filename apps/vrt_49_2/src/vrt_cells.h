/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The staging ring between the ring consumer and the sender: one cell per packet, [payload][room
 * for the trailer]. The consumer copies the 4080 byte nodes in, cut at packet boundaries, so a
 * packet may span two nodes; the sender takes a finished cell, adds the headers in a buffer of
 * its own and hands both to the MAC, which reads the cell in place. A cell is the consumer's
 * again once the MAC says it is sent. Whole nodes go when there is no room: a gap, the sample
 * loss of the next packet. No Zephyr in here except the atomics, so it runs on the host.
 */

#ifndef VRT_VRT_CELLS_H_
#define VRT_VRT_CELLS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/sys/atomic.h>

/*
 * The count of samples lost in the gaps is for the web build's live state (apps/multiapp/ext/vrt_ext.c); the standalone
 * image does not keep it (the host tests ask for it with -DVRT_CELLS_COUNT_LOST).
 */
#if defined(CONFIG_MULTIAPP_WEB) || defined(VRT_CELLS_COUNT_LOST)
#define VRT_CELLS_LOST_SAMPLES 1
#else
#define VRT_CELLS_LOST_SAMPLES 0
#endif

struct vrt_cell_meta {
	/** Sample index of the first sample. */
	uint64_t index;
	/** Samples were lost just before this packet. */
	bool loss;
	/** Payload bytes. */
	uint16_t bytes;
	/** Samples per second, centre frequency and gain index of what the packet holds. */
	uint32_t rate;
	uint64_t freq_hz;
	int16_t gain;
	/** Settings epoch of the run (vrt_pkt.h) and the number of the run: each start is one. */
	uint8_t epoch;
	uint32_t run;
	/** nf_sum() of the payload, when the cells sum while they copy (IPv6). */
	uint64_t sum;
	bool sum_valid;
};

struct vrt_cells {
	uint8_t *mem;
	struct vrt_cell_meta *meta;
	/** A power of two: the counters wrap at 2^32. */
	uint32_t ncells;
	/** Bytes between cells: at least a payload and the trailer. */
	uint32_t stride;
	/** Payload bytes of the cells being filled. */
	uint32_t pl;
	/** Sample rate, centre frequency and gain of what is being pushed. */
	uint32_t rate;
	/** log2 of the bytes of a sample at that rate (vrt_bytes_per_sample()): 1, two bytes a sample, or 0 at 80 MS/s. */
	uint8_t shift;
	uint64_t freq_hz;
	int16_t gain;
	uint8_t epoch;
	uint32_t run;
	/** Sum the payload words while copying (the UDP checksum over IPv6). */
	bool sum_on;
	/** Gaps: skipped nodes, nodes dropped for want of room. */
	uint32_t gaps;
#if VRT_CELLS_LOST_SAMPLES
	/** Samples lost in those gaps: the jump of the index at a ring skip, the length of a node dropped for want of
	 * room, and the part of the cell under construction that a gap throws away. */
	uint64_t lost_samples;
#endif

	/* the consumer's */
	uint32_t wr;
	uint32_t off;
	uint32_t wr_c;
	uint32_t off_c;
	uint64_t next_index;
	bool have_next;
	bool loss_pending;
	bool loss_pending_c;
	uint32_t dropped_nodes;

	/** Cells finished and kept (the sender's to take), and cells it is done with. */
	atomic_t ready;
	atomic_t released;
};

void vrt_cells_init(struct vrt_cells *cells, uint8_t *mem, struct vrt_cell_meta *meta,
		    uint32_t ncells, uint32_t stride);

/**
 * Start filling cells of `pl` payload bytes (a multiple of 4, below the stride). What was half
 * filled goes. `loss` marks the first packet as after a loss. Cells in flight are untouched.
 */
void vrt_cells_start(struct vrt_cells *cells, uint32_t plan, uint32_t rate, uint64_t freq_hz, int gain,
		     uint8_t epoch, bool sum_on, bool loss);

/**
 * Copy `len` bytes (a multiple of 4) of samples whose first sample has this index (the samples after the first are
 * one index each: two bytes, or one at 80 MS/s).
 *
 * @param keep When the sender is too far behind: false drops the node (a gap), true leaves everything as it was.
 * @return 0, -ENOSPC when the sender is too far behind and keep is false: the bytes are dropped, the half filled
 *         cell goes and the next packet carries the loss; -EAGAIN when it is too far behind and keep is true: nothing
 *         is dropped or counted, the same node may be offered again (a skip of the ring before it is handled once).
 */
int vrt_cells_put(struct vrt_cells *cells, const uint8_t *data, size_t len, uint64_t index, bool keep);

/** vrt_cells_put() that drops what does not fit. */
static inline int vrt_cells_push(struct vrt_cells *cells, const uint8_t *data, size_t len, uint64_t index)
{
	return vrt_cells_put(cells, data, len, index, false);
}

/** vrt_cells_put() that keeps what does not fit for the caller to offer again: -EAGAIN. */
static inline int vrt_cells_try(struct vrt_cells *cells, const uint8_t *data, size_t len, uint64_t index)
{
	return vrt_cells_put(cells, data, len, index, true);
}

/** The nodes pushed since the last commit are good: let the sender have the cells they finished. */
void vrt_cells_commit(struct vrt_cells *cells);

/** The nodes pushed since the last commit are not (the ring wrote over them): forget them. */
void vrt_cells_abort(struct vrt_cells *cells);

/** Cells the sender may take, counted from its own position `rd`. */
static inline uint32_t vrt_cells_avail(const struct vrt_cells *cells, uint32_t reader)
{
	return (uint32_t)atomic_get(&cells->ready) - reader;
}

static inline uint8_t *vrt_cell_ptr(const struct vrt_cells *cells, uint32_t count)
{
	return cells->mem + (size_t)(count & (cells->ncells - 1U)) * cells->stride;
}

static inline const struct vrt_cell_meta *vrt_cell_meta(const struct vrt_cells *cells, uint32_t count)
{
	return &cells->meta[count & (cells->ncells - 1U)];
}

#if VRT_CELLS_LOST_SAMPLES
/** Tries the reader of the 64 bit count makes to read it twice the same (it is torn on a 32 bit CPU). */
#define VRT_CELLS_LOST_READS 4

/**
 * The samples lost so far, for a thread other than the consumer: read again until two reads agree (a bounded number
 * of times), so that the two halves of a 64 bit value on a 32 bit CPU come from the same count. The consumer takes
 * no lock for it.
 */
static inline uint64_t vrt_cells_lost_samples(const struct vrt_cells *cells)
{
	const volatile uint64_t *count = &cells->lost_samples;
	uint64_t last = *count;

	for (int tries = 0; tries < VRT_CELLS_LOST_READS; tries++) {
		uint64_t again = *count;

		if (again == last) {
			break;
		}
		last = again;
	}
	return last;
}
#endif

/** The MAC has sent the frame of cell n (in order). */
static inline void vrt_cells_done(struct vrt_cells *cells, uint32_t count)
{
	atomic_set(&cells->released, (atomic_val_t)(count + 1U));
}

#endif /* VRT_VRT_CELLS_H_ */
