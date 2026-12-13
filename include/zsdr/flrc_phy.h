/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Soft receiver framers for the SX1280's FLRC and GFSK packet modes (lib/flrc), on the generalised
 * GFSK modem of lib/gfsk: the 2 samples per symbol receiver (gfsk_d2.h) with its power trigger,
 * timing loop and carrier offset estimate, the sync word correlator (gfsk_sync.h) and, here, the
 * framing. The framing is the one measured on air and written down in doc/apps/flrc-internals.md;
 * apps/flrc/tools/flrc_ref.py is its executable form and the vectors of
 * tests/unit/flrc_phy/src/vectors.h are made from it.
 *
 * FLRC (coding rate 1): AGC preamble 1010..., the fixed 21 bit preamble 0x1E4D25, a 32 bit sync
 * word (up to 3 slots, or none), an optional 16 bit header (9 RFU bits and the 7 bit length), the
 * payload MSB first and a CRC of 2, 3 or 4 bytes (polynomials 0x755B, 0x5D6DCB, 0xF4ACFB13, init
 * all ones, MSB first, over sync word, header and payload). The bits go through the MSK
 * precoding (f_k = d_k ^ d_(k-1) ^ ((k + 1) & 1)), so the receiver searches the sync word in the
 * precoded stream and undoes the precoding after it. Coding rates 1/2 and 3/4 send header, payload
 * and CRC through the convolutional code of flrc_fec.h (transmit side: flrc_phy_data_bits()); the
 * receiver collects the coded bits of the frame and decodes them with a Viterbi decoder at its end
 * (more memory: flrc_phy_mem_split()).
 *
 * GFSK: preamble 0101..., a sync word of 1 to 5 bytes (up to 3 slots), an optional 9 bit header (8
 * bit length and a zero bit), the payload MSB first, a CRC of 1 or 2 bytes (0x07, 0x1021, init all
 * ones, over header and payload, not the sync word) and, when enabled, the whitening x^7 + x^4 + 1
 * (seed 0000001) over header, payload and CRC.
 *
 * Timing is the receiver's own: its loop locks on the alternating AGC preamble and follows the
 * clock through the frame (a 127 byte FLRC frame at 50 ppm drifts less than 0.1 bit; the frame
 * reports the rate the loop found). The sync word search tolerates cfg.sync_tol bit errors in the
 * precoded (FLRC) or the raw (GFSK) stream. No allocation: the caller gives the memory
 * flrc_phy_mem_size() asks for.
 *
 * Input is interleaved int16 IQ at fs_hz, 2 to 21 samples per bit (4 MS/s: 0.19 to 2 Mb/s; 2 Mb/s
 * at h = 1.0 needs more than 4 MS/s). The frame callback runs in the context of
 * flrc_phy_feed() / flrc_phy_work().
 */

#ifndef ZSDR_FLRC_PHY_H_
#define ZSDR_FLRC_PHY_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zsdr/gfsk_d2.h>
#include <zsdr/gfsk_sync.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest payload (GFSK; FLRC has 127 bytes at most). */
#define FLRC_PHY_MAX_PAYLOAD 255U
/** Sync word slots. */
#define FLRC_PHY_SYNC_SLOTS GFSK_SYNC_SLOTS
/** Input samples one flrc_phy_work() step takes at most. */
#define FLRC_PHY_BLK 64U
/** Symbols one block of FLRC_PHY_BLK samples can make at most (2 samples per bit, the loop's clamp). */
#define FLRC_PHY_SYM_CAP (FLRC_PHY_BLK + 2U)

enum flrc_phy_mode {
	FLRC_PHY_MODE_FLRC = 0,
	FLRC_PHY_MODE_GFSK = 1,
};

/** FLRC coding rate (1/2 and 3/4 need extra receiver memory). */
enum flrc_phy_cr {
	FLRC_PHY_CR_1 = 0,
	FLRC_PHY_CR_3_4 = 1,
	FLRC_PHY_CR_1_2 = 2,
};

/** A sync word: len bytes (FLRC 4, GFSK 1 to 5, 0 = the slot is unused), first byte sent first. */
struct flrc_phy_sync {
	uint8_t len;
	uint8_t word[5];
};

struct flrc_phy_cfg {
	/** enum flrc_phy_mode. */
	uint8_t mode;
	/** enum flrc_phy_cr (FLRC only). */
	uint8_t cr;
	/** Input sample rate and bit rate (symbol rate at coding rate 1), Hz. */
	uint32_t fs_hz;
	uint32_t rate_hz;
	/** Intermediate frequency the signal sits at, and the carrier offset known beforehand, Hz. */
	int32_t if_hz;
	int32_t cfo_prior_hz;
	/** Modulation index in Q12 (0: 0.5, 2048; FLRC is always 0.5), from 0.35 to below 2. */
	uint16_t h_q12;
	/** Receive filter BT in Q8 (0: the receiver's default, 0.7; not the transmitter's BT). */
	uint16_t bt_q8;
	/** Power trigger in dB above the noise floor (0: 5). */
	uint8_t trig_db;
	/** DC remover time constant 2^shift, 0 off (with an IF the filter's null does it), else 10 to 20.
	 * Left at 0 with if_hz == 0 the receiver uses 14. */
	uint8_t dc_shift;
	/** Input samples are shifted right by this many bits (0 to 4) before the receiver, for a front end
	 * with more than 16 bits of range or a hot input. The receiver itself needs no shift: it is
	 * level independent from about 300 to full scale (test_amplitude). power_cdb is corrected for it. */
	uint8_t in_shift;
	/** The signal's frequency sign is flipped (an IQ swap). */
	bool invert;
	/** Sync words. FLRC with all slots unused: the 21 bit preamble alone (sync word off). */
	struct flrc_phy_sync sync[FLRC_PHY_SYNC_SLOTS];
	/** Bit errors tolerated in the sync search (0 to len / 2). */
	uint8_t sync_tol;
	/** A header precedes the payload and carries its length (FLRC 16 bits, GFSK 9 bits). */
	bool header;
	/** Payload length without a header, FLRC 1 to 127, GFSK 1 to 255. */
	uint8_t length;
	/** CRC: 0 none; FLRC 1 to 3 (2, 3, 4 bytes); GFSK 1 to 2 (1, 2 bytes). */
	uint8_t crc;
	/** GFSK: whitening. */
	bool whiten;
	/** Transmit side only (flrc_phy_data_bits): AGC preamble bits, FLRC 8 to 32 in steps of 4, GFSK 4 to 32. */
	uint8_t pre_bits;
	/** Samples of the ingest ring of flrc_phy_ingest() / flrc_phy_fe_produce(), rounded up to a
	 * power of two (0: none, ingest is refused). 4 bytes a sample: 65536 samples are 16 ms at 4 MS/s,
	 * 262144 (1 MiB, a job for PSRAM, see flrc_phy_mem_split()) 64 ms. */
	uint32_t ring_samples;
};

/** A received frame. */
struct flrc_phy_frame {
	uint8_t payload[FLRC_PHY_MAX_PAYLOAD];
	uint8_t len;
	uint8_t mode;
	/** The raw header bits (FLRC 16, GFSK 9) when cfg.header. */
	bool header_present;
	uint16_t header;
	bool crc_present;
	/** The CRC matched (true if there is none). */
	bool crc_ok;
	uint32_t crc_rx;
	uint32_t crc_calc;
	/** The slot that matched and its bit errors, as the search counted them: before the offset
	 * fit that confirms a match beyond cfg.sync_tol (the confirmed count is within the
	 * tolerance). */
	uint8_t sync_slot;
	uint8_t sync_err;
	/** The bits of the marker pattern the search matched that came out wrong (bit i: the i-th
	 * sent; the pattern is the 21 bit preamble and the sync word, one bit short in FLRC), 0 if
	 * sync_err is 0 or the bits were not in the symbol history (a match behind candidates). */
	uint64_t sync_mask;
	/** Signal power at the filter output when the sync word was found, 1/100 dB re 1 LSB^2 (INT32_MIN
	 * when the receiver had none to report). */
	int32_t power_cdb;
	/** Carrier offset on top of the IF at the end of the frame, Hz (sign: the signal sits at if + cfo). */
	int32_t cfo_hz;
	/** The timing loop's clock offset (positive: the transmitter's bits are longer) in ppm, and the
	 * bit rate that follows from it, Hz. The estimate is the mean of the loop's frequency term over
	 * the frame (then a running average of 256 symbols), so it is good to 20% from about 700 symbols
	 * (a 60 byte frame at the least) and coarse on shorter ones (within 1000 ppm at 20 to 40 bytes). The term is
	 * limited to +-1465 ppm: a clock further off than that is tracked by the loop's proportional part
	 * only and reads 1465 at most. The SX1280's own is 30 ppm at most per side. */
	int32_t clock_ppm;
	uint32_t rate_hz;
	/** Input sample index of the sync word's end and of the last bit decided (since reset). */
	uint64_t sync_sample;
	uint64_t end_sample;
};

typedef void (*flrc_phy_frame_cb_t)(const struct flrc_phy_frame *f, void *user);

/** Counters since flrc_phy_reset(). */
struct flrc_phy_stats {
	/** Frames delivered (CRC good or not). */
	uint32_t frames;
	/** Frames with a CRC that did not match. */
	uint32_t crc_bad;
	/** Sync words found and confirmed (not rejected after the offset fit, see sync_rejected).
	 */
	uint32_t syncs;
	/** Frames cut off because the burst ended (or the sync was too late to reach the bits). */
	uint32_t aborted;
	/** Samples ingest could not take because the ring was full, and symbols the receiver dropped (the
	 * latter adds up across flrc_phy_flush(), it restarts at flrc_phy_reset()). */
	uint32_t overrun;
	uint32_t dropped_syms;
	/** Sync matches whose data aided carrier offset fit was not possible (the pattern was not in the
	 * receiver's symbol ring or has only ones or zeros); the frame is then decoded on the
	 * acquisition's estimate. */
	uint32_t refine_skipped;
	/** Sync matches beyond the tolerance (found with SEARCH_EXTRA more errors) whose bits,
	 * decided again with the fitted carrier offset, were still beyond it. */
	uint32_t sync_rejected;
};

/* receive state, see flrc_phy.c */
enum flrc_phy_state {
	FLRC_PHY_ST_SEARCH = 0,
	FLRC_PHY_ST_HEADER,
	FLRC_PHY_ST_PAYLOAD,
	FLRC_PHY_ST_CRC,
	/** The frame decoded from the first sync candidate failed its CRC while other candidates are
	 * left, and one of theirs (with a header, a longer length) is not all in the record yet: the bits
	 * keep being recorded until it is, or the burst ends. */
	FLRC_PHY_ST_ALT,
};

/** Sync candidates kept while the search waits for a sync word it cannot tell from the preamble. */
#define FLRC_PHY_CANDS 20U
/** Bits recorded for the second chance, from the earliest candidate's end: the alternation that makes
 * the candidates, and the longest frame (GFSK: 9 + 255 * 8 + 16 bits; FLRC CR 1/2: 2 * (16 + 127 * 8 + 32
 * + 6) = 2140 bits), with room for the alternation, rounded up. A run of alternation that fills it loses
 * the frame. */
#define FLRC_PHY_RAW_BITS 2304U

struct flrc_phy_cand {
	struct gfsk_sync_match m;
	uint16_t off;  /* the record bit its frame starts at (the earliest candidate's end is 0) */
	uint16_t need; /* the record bits its frame needs, once a replay found it incomplete */
};

/**
 * The ingest ring: one producer (flrc_phy_fe_produce(), any CPU) writes @c wr and the samples, one
 * consumer (flrc_phy_pump(), flrc_phy_work(), flrc_phy_reset()) writes @c rd. Both are free running
 * counters of samples (a difference is the fill), published with release and acquire accesses.
 */
struct flrc_phy_ring {
	int16_t *iq;       /* interleaved I, Q; @c mask + 1 samples */
	uint32_t mask;
	volatile uint32_t wr;
	volatile uint32_t rd;
	volatile uint32_t dropped; /* samples the producer found no room for (producer's) */
};

struct flrc_phy {
	struct flrc_phy_cfg cfg;
	flrc_phy_frame_cb_t cb;
	void *user;
	struct gfsk_d2 d2;
	struct gfsk_sync sync;
	struct flrc_phy_stats stats;
	struct flrc_phy_frame frame;
	struct gfsk_d2_sym *sym;
	struct flrc_phy_ring *ring; /* the receiver's own (ring_own) or an attached one */
	struct flrc_phy_ring ring_own;
	uint32_t drop_base;
	void (*yield)(void *ctx);
	void *yield_ctx;
	uint64_t nin;
	/* the sync patterns (precoded domain for FLRC) and the data they stand for */
	uint64_t pat[FLRC_PHY_SYNC_SLOTS];
	uint8_t pat_len[FLRC_PHY_SYNC_SLOTS];
	uint8_t marker_len[FLRC_PHY_SYNC_SLOTS];
	uint8_t marker_last[FLRC_PHY_SYNC_SLOTS];
	uint8_t tol[FLRC_PHY_SYNC_SLOTS];   /* effective sync tolerance, see flrc_phy_sync_tol() */
	uint8_t reach[FLRC_PHY_SYNC_SLOTS]; /* widest search tolerance: least distance to a false
					       word, less 1 */
	bool near[FLRC_PHY_SYNC_SLOTS];     /* the pattern lies within cfg.sync_tol of the preamble: matches are candidates */
	bool near_any;
	uint8_t cand_wait;                  /* bits behind the newest candidate before the candidates are judged */
	uint8_t ncand;
	bool rec;                           /* the bits since the earliest candidate are recorded (raw) */
	uint16_t raw_n;
	uint16_t raw_over;                  /* bits that came after the record was full */
	bool rec_lost;                      /* record or candidate list overflowed */
	uint16_t end;                       /* the record bit behind the frame resolve() found */
	uint16_t alt_at;                    /* record bits the waiting (ST_ALT) frames need at least */
	uint64_t raw_end;                   /* stream index of the earliest candidate's end: record bit 0 follows */
	uint32_t snap_t;                    /* stamp of the last recorded bit, and the estimates then (late reports) */
	int32_t snap_cfo;
	int32_t snap_ppm;
	struct flrc_phy_cand cand[FLRC_PHY_CANDS];
	uint8_t raw[(FLRC_PHY_RAW_BITS + 7U) / 8U];
	/* coding rates 1/2 and 3/4: the coded bits of the frame (one a byte) and the Viterbi
	 * survivors */
	bool coded;
	uint8_t *cbit;
	uint64_t *csurv;
	uint16_t cn;                        /* coded bits received */
	uint16_t clook;                     /* coded bits that give the header (0: known), */
	uint16_t ctotal;                    /* coded bits of the frame (0: not known yet) */
	uint16_t cinfo;                     /* its data bits */
	bool cfail;                         /* the full decode read a longer header: not a frame */
	uint32_t drop_syms_acc;             /* symbols dropped before the last flush */
	/* the frame being received */
	uint8_t nstage;
	uint8_t state;
	uint8_t slot;
	uint8_t dprev;
	uint8_t wh;
	uint8_t crc_w;
	uint8_t hdr_bits;
	uint16_t n;
	uint16_t pay_bits;
	uint32_t jidx;
	uint32_t hdr;
	uint32_t crc_reg;
	uint32_t crc_rx;
	uint32_t crc_poly;
	int32_t power_cdb;
	uint32_t blk_ns, blk_k; /* symbols of the block being framed, and the one at hand */
	bool recheck;           /* the carrier offset changed: decide the rest of the block again */
	int16_t bi[FLRC_PHY_BLK], bq[FLRC_PHY_BLK];
};

/* ------------------------------------------------------------------ framing primitives */

/** Width in bits of CRC @p code of @p mode (0 for none or an invalid code), and its polynomial. */
unsigned int flrc_phy_crc_width(enum flrc_phy_mode mode, uint8_t code);
uint32_t flrc_phy_crc_poly(enum flrc_phy_mode mode, uint8_t code);

/** One bit (MSB first, not reflected) into the CRC register of the given width. */
uint32_t flrc_phy_crc_step(uint32_t reg, unsigned int bit, unsigned int width, uint32_t poly);

/** CRC of @p len bytes, init all ones. */
uint32_t flrc_phy_crc_bytes(enum flrc_phy_mode mode, uint8_t code, const uint8_t *data, size_t len);

/** The next bit of the whitening stream (state starts at FLRC_PHY_WHITEN_SEED): 02 4d 3d c3 f8 ec ... */
#define FLRC_PHY_WHITEN_SEED 0x01U
unsigned int flrc_phy_whiten_next(uint8_t *state);

/** MSK precoding of FLRC: data bits (one per byte) to the frequency bits; @p alt is the alternation
 * phase (the measured one is 1), @p inv inverts the data first (0). The inverse needs the same. */
void flrc_phy_msk_precode(const uint8_t *d, size_t n, uint8_t *f, unsigned int alt, unsigned int inv);

/** Check @p cfg and set @p cfg's defaults aside: 0 or a negative errno (-EINVAL). */
int flrc_phy_cfg_check(const struct flrc_phy_cfg *cfg);

/** A configuration with the usual sync word (FLRC 8c432e8c, GFSK 2dd42dd4), 4 MS/s, tolerance 3, a
 * fixed length of 6 bytes, no CRC and 16 preamble bits. */
void flrc_phy_cfg_default(struct flrc_phy_cfg *cfg, enum flrc_phy_mode mode, uint32_t rate_hz);

/**
 * The bits of a frame before the modulator (one bit per byte, sent first first): for FLRC the data
 * bits (AGC preamble, 21 bit preamble, sync word of slot 0, header, payload, CRC), which
 * flrc_phy_msk_precode() turns into the frequency bits; for GFSK the bits on air.
 * @return the bit count, or a negative errno (-EINVAL, -E2BIG when @p cap is too small)
 */
int flrc_phy_data_bits(const struct flrc_phy_cfg *cfg, const uint8_t *payload, size_t len,
		       uint8_t *bits, size_t cap);

/** The bits on air (the frequency signs, 1 positive): flrc_phy_data_bits() and, for FLRC, the precoding. */
int flrc_phy_air_bits(const struct flrc_phy_cfg *cfg, const uint8_t *payload, size_t len,
		      uint8_t *bits, size_t cap);

/* ------------------------------------------------------------------ receiver */

/**
 * The sync tolerance a slot really searches with (after flrc_phy_init()). cfg.sync_tol is lowered when
 * the pattern (sync word with the 0101 tail of the preamble, or for FLRC the 21 bit marker with it) lies
 * within that many bit errors of a window of the AGC preamble, or of the preamble running into the
 * word: the search would take the preamble for the sync word and miss the true one. The SX1280 accepts
 * such words (0xD3, 0x55 ...), so this is no error: a word at distance d from the preamble searches with
 * tolerance (d - 1) / 2 at most (so that noise must flip more than half the distance to take the
 * preamble for the word). Words within cfg.sync_tol of the preamble, and every match while one is
 * pending, are not taken at once but kept as candidates (up to FLRC_PHY_CANDS: the first ones, the true
 * end among them when a preamble of at most 32 bits made them, and the newest): the preamble can reproduce the word (distance 0: 0x55, 0xAAAAAA), and
 * the header or payload can continue the alternation (a candidate two bits later). The bits behind the
 * earliest candidate are recorded from there (FLRC_PHY_RAW_BITS) and the acquisition does not extend
 * itself into the frame (gfsk_d2_hold()). The candidates are judged when no newer one has come for the
 * pattern's length and the header: with a header, those whose header is implausible (FLRC: a RFU bit set or
 * length 0; GFSK: the zero bit set or length 0) go, and the newest of the rest is decoded; without one the
 * newest. With a CRC the other candidates are decoded again from the record when the first one fails its CRC
 * (at once when their frames are complete, else when they are), so the frame is found wherever the word was
 * if it is among the kept candidates and the record: that is the guarantee. Without a CRC nothing tells the
 * candidates apart past the header check, and a word the header or payload continues the alternation after
 * (0x55 with the first payload byte 0x55, no header) can start the frame two bits late. Words that do not
 * lie near the preamble are taken at once, as before. The tolerance also stays below half the distance to
 * the frames of the other slots (their words and the windows of their streams), so a word is never taken
 * for the other's; of several matches at once the one with the fewest errors wins.
 */
uint8_t flrc_phy_sync_tol(const struct flrc_phy *rx, unsigned int slot);

/** Bytes of memory flrc_phy_init() needs for @p cfg, 0 if the configuration is invalid. */
size_t flrc_phy_mem_size(const struct flrc_phy_cfg *cfg);

/**
 * The memory as two regions, like lora_phy_mem_split(): @p hot holds what every sample touches (the
 * symbol buffer), @p ring the ingest ring (4 bytes a sample, a power of two of them), which is
 * written once and read once a sample and may sit in PSRAM. Each includes 16 bytes of alignment
 * slack and flrc_phy_mem_size() is hot + ring + flrc_phy_fec_bytes().
 * @return 0 and the two sizes, or -EINVAL.
 */
int flrc_phy_mem_split(const struct flrc_phy_cfg *cfg, size_t *hot, size_t *ring);

/**
 * Initialise a receiver.
 * @param mem At least flrc_phy_mem_size() bytes, 4 byte aligned, kept by the receiver.
 * @return 0, or a negative errno.
 */
int flrc_phy_init(struct flrc_phy *rx, const struct flrc_phy_cfg *cfg, void *mem, size_t mem_size,
		  flrc_phy_frame_cb_t cb, void *user);

/**
 * The Viterbi memory of the coding rates 1/2 and 3/4 (coded bits, data bits and survivor words of a
 * longest frame), 0 at coding rate 1. flrc_phy_init() places it behind the ring; with
 * flrc_phy_init_split() give it to flrc_phy_fec_attach() before the first sample. A receiver
 * without it reads the coded bits as data.
 */
size_t flrc_phy_fec_bytes(const struct flrc_phy_cfg *cfg);
int flrc_phy_fec_attach(struct flrc_phy *rx, void *mem, size_t size);

/** flrc_phy_init() with the two regions of flrc_phy_mem_split(), each 4 byte aligned, in any memory. */
int flrc_phy_init_split(struct flrc_phy *rx, const struct flrc_phy_cfg *cfg, void *hot_mem,
			size_t hot_size, void *ring_mem, size_t ring_size, flrc_phy_frame_cb_t cb,
			void *user);

/** Forget the stream (keeps the tables): sample 0 again. Samples in the ring are dropped. */
void flrc_phy_reset(struct flrc_phy *rx);

/** Run @p n complex samples (interleaved int16 I, Q) through the receiver now. */
void flrc_phy_feed(struct flrc_phy *rx, const int16_t *iq, size_t n);

/**
 * The samples arrive on another CPU or in an interrupt, like lora_phy_fe_produce() and
 * lora_phy_pump(): flrc_phy_fe_produce() (the producer, one of it, any CPU) puts samples into the
 * ring, flrc_phy_pump() or flrc_phy_work() (the consumer, one) run them through the receiver. The
 * frames are the same as feed() gives, whatever the sizes of the calls. Without a second CPU both
 * are plain calls of the same thread. flrc_phy_reset() belongs to the consumer.
 */
uint32_t flrc_phy_fe_produce(struct flrc_phy *rx, const int16_t *iq, uint32_t n);

/** flrc_phy_fe_produce() under its older name; returns how many were taken (the rest is stats.overrun). */
size_t flrc_phy_ingest(struct flrc_phy *rx, const int16_t *iq, size_t n);

/** Consumer: the samples in the ring. */
uint32_t flrc_phy_fe_avail(const struct flrc_phy *rx);

/** Consumer: run up to @p max samples of the ring (in blocks of FLRC_PHY_BLK, the yield function called
 * after each); returns how many were run. */
size_t flrc_phy_pump(struct flrc_phy *rx, size_t max);

/** Run the next block of the ring. Returns true if samples are left. */
bool flrc_phy_work(struct flrc_phy *rx);

/** A function flrc_phy_pump() calls after every block, for a caller that has to produce meanwhile. NULL: none. */
void flrc_phy_set_yield(struct flrc_phy *rx, void (*fn)(void *ctx), void *ctx);

/**
 * Use a ring of the caller's, @p cap samples (a power of two, 2 to 2^28) at @p iq, in place of the
 * receiver's own, for a producer that is set up elsewhere. The ring is empty after the call and the
 * receiver is reset. Call it, and flrc_phy_fe_detach(), before the producer starts and after it has
 * stopped: they change the ring the producer writes.
 * @return 0, or -EINVAL for a @p cap that is not a power of two (or 0), or a NULL @p iq.
 */
int flrc_phy_fe_attach(struct flrc_phy *rx, struct flrc_phy_ring *ring, int16_t *iq, uint32_t cap);
void flrc_phy_fe_detach(struct flrc_phy *rx);

/** Samples the ring can still take (the caller works when this is low). */
int32_t flrc_phy_slack(const struct flrc_phy *rx);

/** True while the detector follows a burst (not idle): the caller sorts its cycle counts by it. */
bool flrc_phy_in_burst(const struct flrc_phy *rx);

/** End of the stream: the samples the ring holds when it is called go through the receiver (not those
 * a producer puts in meanwhile, which a later work or pump takes), then silence long enough to push the
 * last bits out of the filter, then an unfinished frame is counted as aborted. The silence also lowers the power trigger's noise floor to
 * nothing, so the receiver then starts over (sample 0, the floor learned again; the statistics stay). */
void flrc_phy_flush(struct flrc_phy *rx);

static inline const struct flrc_phy_stats *flrc_phy_stats(const struct flrc_phy *rx)
{
	return &rx->stats;
}

/** The frames of an array of @p n samples: reset, feed in blocks of @p block samples (0: all), flush. */
size_t flrc_phy_decode_buffer(struct flrc_phy *rx, const int16_t *iq, size_t n, size_t block,
			      struct flrc_phy_frame *out, size_t max);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_FLRC_PHY_H_ */
