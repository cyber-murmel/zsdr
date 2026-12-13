# flrc internals

<!-- nav-start -->
Previous: [flrc](../../apps/flrc/README.rst) · Up: [Apps](index.md) · Next: [usb_bulk_iq](../../samples/usb_bulk_iq/README.rst)
<!-- nav-end -->

The framing of the SX1280's FLRC and GFSK packet modes as measured on air for the [flrc](../../apps/flrc/README.rst) app, and the host reference that implements it. The reference is `apps/flrc/tools/flrc_ref.py`, the capture tool is `apps/flrc/tools/flrc_cap.py`, the tests are `tests/host/test_flrc_ref.py`.

## How it was measured

What was measured: FLRC coding rate 1 at 260 kb/s with BT off (and one frame with BT 0.5), GFSK `rate=250_600` (250 kb/s, h 0.5), payloads of 6 bytes, and the recordings that vary the sync word, header, CRC code and whitening. Everything else below (the field ranges, the other bit rates, BT 1.0, the preamble lengths) comes from the datasheet or from the SX1280's setting names and is not checked on air.

The T3-S3's SX1280 sends one packet per `sflrc sx sendn` at 2475 MHz and -18 dBm. An ESP32-S3 DevKitC records the raw I/Q at 16 MS/s with the signal at +4 MHz (the receiver's LO sits 4 MHz below). The payload is a big endian 16 bit sequence number followed by the bytes 02 03 04 05 and so on (byte k is k). The host mixes the 4 MHz away, low passes with a boxcar of 0.8 symbol, takes the phase difference of consecutive samples (the discriminator), recovers the symbol clock and slices at the symbol centers. The bit stream is searched for the known preamble and sync word in all four sign and alternation combinations. Whatever decodes and has a CRC that checks is the framing; the CRC polynomials were found by solving for them on the captured frames (the `crcsolve` style search over width, polynomial and initial value).

The deviation measured is 65 kHz at 260 kb/s FLRC (h = 0.5, minimum shift keying) and 62.5 kHz for GFSK `rate=250_600` (h = 0.5, 250 kb/s).

## FLRC (coding rate 1)

The modulation is two-level FSK with a phase that never jumps, h = 0.5 (MSK). The bandwidth-time product of the Gaussian filter is off, 0.5 or 1.0 (GMSK). The bit rates are 1.3, 1.04, 0.65, 0.52, 0.325 and 0.26 Mb/s. The coding rates 1/2 and 3/4 are convolutionally coded, see [Coding rates 1/2 and 3/4](#coding-rates-12-and-34).

### Frame

Bits are in the data domain (below), most significant bit first:

| Field | Bits | Content |
|---|---|---|
| AGC preamble | 8 to 32, steps of 4 | `1010...` (the captures use 16) |
| Preamble | 21 | `111100100110100100101` (1E4D25) |
| Sync word | 32 | default 8C432E8C; may be off (field absent) |
| Header | 16 | `var` only: 9 zero bits (RFU), then the 7 bit payload length |
| Payload | 6 to 127 bytes | |
| CRC | 0, 16, 24 or 32 | code 0 none, 1 CRC16, 2 CRC24, 3 CRC32 |

### CRC

MSB first, not reflected, initial value all ones, no final XOR. The CRC covers the sync word bytes, the header and the payload.

| Code | Width | Polynomial |
|---|---|---|
| 1 | 16 | 755B |
| 2 | 24 | 5D6DCB |
| 3 | 32 | F4ACFB13 |

Verified examples (sync 8C432E8C):

| Frame | CRC |
|---|---|
| payload 005602030405, CRC16 | C524 |
| payload 005302030405, CRC24 | E9D893 |
| payload 005102030405, CRC32 | 0C76D56C |
| header 0006, payload 00F002030405, CRC16 | 6AEE |

### Coding rates 1/2 and 3/4

Measured at 260 kb/s and -18 dBm: the SX1280 sent all-zero, single-bit and random payloads of 6, 7 and 12 bytes (fixed and variable header, CRC off and 16 bit), each three times, and the ESP32-S3 took the hard bits after the sync word with the coding-rate-1 demodulator (`rx last` dumps the whole payload, `apps/flrc/tools`). The votes of the three receptions are in `tests/host/data/flrc/coded.json`; the tests in `tests/host/test_flrc_ref.py` match every bit.

- The AGC preamble, the 21 bit preamble and the sync word are not coded. Everything after the sync word (variable header, payload, CRC) is one coded stream: the header is the 16 bit payload length (0x0006 for 6 bytes), the CRC is the same CRC16 over sync word, header and payload as at coding rate 1, bytes MSB first.
- The code is the constraint length 7 convolutional code with g1 = 133 and g2 = 171 octal (output order g1, g2). A single set bit shows as ten set coded bits within a span of 14. No scrambling and no interleaver: the all-zero payload gives all-zero coded bits (apart from a header and CRC).
- Six zero tail bits follow the last data bit (CRC or payload): the coded length is 2 (n + 6) bits at 1/2, checked by the last payload bit, whose full 14 bit span ends at coded bit 2 (n + 6) - 1.
- Coding rate 3/4 punctures the 1/2 output of every three input bits (g1 g2 g1 g2 g1 g2) with the keep pattern 1 1 1 0 0 1: g2 of the second and g1 of the third input are dropped. The tail is coded and punctured the same way, so 4 (n + 6) / 3 bits (rounded up) are sent.
- With a CRC and a first CRC bit of 1, the first coded bit (g1) of the first CRC input is inverted against the pure code, as if the newest input did not reach g1. Frames at both rates, fixed and variable header, 6, 7 and 12 bytes show it. The radio really sends it: an I/Q capture of two such frames at 260 kb/s (coding rate 1/2) has a clean full-swing discriminator magnitude around that bit (56 and 60 kHz against a median of 53 kHz and neighbours from 41 to 66 kHz), so it is no demodulator artifact. The encoders (`flrc_frame_bits`, `flrc_phy_data_bits`) reproduce it before the puncturing, and a Viterbi decoder absorbs it as one isolated bit error. The one recorded 3/4 variable header frame with that bit set shows no flip; the puncture phase of the first CRC input (t0 mod 3 = 1, g1 kept) does not explain it, so it stays an unexplained single observation.
- The soft receiver decodes the coded stream at the frame's end, see [Viterbi decoder](#viterbi-decoder).

### Viterbi decoder

The soft receiver decodes the coded stream at the frame's end with a hard decision Viterbi decoder (`lib/flrc/flrc_fec.c`, 64 states, the survivor bits in the decoder memory in the PSRAM).

- **C twin.** `trellis_steps_model()` is the reference trellis step. `tests/unit/flrc_fec` checks the decoder against a separate reference Viterbi and against the encoder.
- **PIE kernel.** With `CONFIG_ZSDR_FLRC_PIE` (default on) the step runs on the S3 vector unit (`lib/flrc/flrc_fec_pie.S`). The 64 path metrics are int16, eight states per vector, kept as the even and the odd states apart so that butterfly j joins E[j] and O[j] to the next states j and j + 32. A step is four chunks of eight butterflies: add the branch costs from a table of nine received-pair cases, minimum, compare, and pack the 64 survivor decisions to bits through the ACCX accumulator (`ee.vmulas` with lane weights). `ee.vunzip.16` restores the even and odd order for the next step.
- **Saturation.** The kernel saturates (`ee.vadds`) where the twin would wrap. They agree while a metric stays below 0x7FFF: an unreachable state starts at 0x4000 and every step adds at most 2, so a frame is bounded to 8191 steps (`MAX_STEPS`, a 127 byte frame is about 1050 steps) and a longer one is refused.
- **Self test, fail closed.** `sflrc rx fec` runs both on 200 random pieces of trellis and requires the same metrics and survivor bits, and prints the cycles. `rx start` runs the same check first (`flrc_fec_pie_check`, 20 trials); on a mismatch the receiver uses the C twin, and `sflrc rx stats` shows `fec_pie=c_twin selftest_bad=<n>`. A `SYS_INIT` hook builds the branch cost table at boot.

### MSK precoding

The data are not the frequency signs. With the discriminator's frequency bits f (1 is a positive frequency) the data bits are d(k) = d(k-1) xor f(k) xor alt(k), where alt alternates 0, 1, 0, 1. A coherent MSK receiver yields d directly. The transmitter does the inverse, f(k) = d(k) xor d(k-1) xor alt(k). Matched against the captures (the recorded slicer bits equal the precoder's output with no bit errors), the alternation is 1 at the first AGC preamble bit and the state before that bit is 0. `msk_precode` and `msk_decode` default to that (`alt=1, inv=0`); a receiver that does not know where the frame starts searches the four combinations of alternation phase and inversion, as `flrc_demod` does.

### Time on air

The burst lasts bits / bit rate plus about 60.5 us of transmit ramp (from the earlier time-on-air matrix).

With the coding rates 1/2 and 3/4 only the part behind the sync word is coded. The bits on air are
start + coded, with start = AGC preamble + 21 + 32 (sync word) and coded = 2 K at rate 1/2 or
ceil(4 K / 3) at rate 3/4, where K = header (16 bits, variable header) + 8 L + CRC bits + 6 (tail). A
variable header frame of 6 bytes with a 16 bit CRC at 1/2 and 260 kb/s: start 69, K = 16 + 48 + 16 + 6 = 86,
coded 172, so 241 bits and 927 us plus the ramp.

## GFSK

Plain two-level GFSK with no precoding: bit 1 is the positive frequency. The index h comes from the modulation index setting (0.5 measured). Bits go out MSB first.

| Field | Bits | Content |
|---|---|---|
| Preamble | 4 to 32 bit (captures use 16) | `0101...` |
| Sync word | 8 to 40 | 1 to 5 bytes, default 2DD42DD4 |
| Header | 9 | `var` only: the 8 bit length, then one zero bit (RFU); the payload is not byte aligned on air |
| Payload | | |
| CRC | 0, 8 or 16 | code 1 CRC8, code 2 CRC16 |

The CRC is computed bit by bit, MSB first, over the header bits (if present) and the payload; the sync word is not covered. Code 1 is CRC8 with polynomial 07 and initial value FF, code 2 is CRC16 with polynomial 1021 and initial value FFFF, neither with a final XOR.

Whitening is optional. It is applied after the CRC, over header, payload and CRC bits (not preamble or sync), as an XOR with the sequence s(0..6) = 0, 0, 0, 0, 0, 0, 1 and s(i) = s(i-3) xor s(i-7) (the polynomial x^7 + x^4 + 1), bit by bit MSB first. The first bytes are 02 4D 3D C3 F8 EC.

## Host reference

`flrc_ref.py` builds frame bits, modulates them to complex baseband at any sample rate and demodulates complex I/Q.

- Burst detection: `|x|^2` goes through two single pole filters, a fast one (one symbol) and a slow one for the noise floor that is frozen inside a burst. A burst starts when their ratio exceeds 10 dB and ends below 6 dB; both are parameters. The edges are then pulled in to the -6 dB points of the one symbol power, because the fast filter lags.
- Timing: whole packet clock recovery. The edges of the discriminator output form a pulse train, the peak of its zero padded FFT near the nominal rate gives the exact rate of that burst and its angle gives the clock phase. The old search (nominal rate, the phase with the largest mean |f|) is the fallback when the peak is weak and can be chosen with `timing="search"`.
- Sync search: the marker (21 bit preamble and sync, or the last preamble bits and sync for GFSK) is correlated against the decoded stream with a number of tolerated bit errors; the result carries the CRC verdict, payload, header, marker position, CFO and deviation.

Recordings: 8 FLRC and 6 GFSK bursts in `tests/host/data/flrc` and `tests/host/data/gfsk`, each a 16 MS/s capture mixed to baseband, averaged by 4 (4 MS/s) and trimmed to the burst plus 50 us, as interleaved int16 in `.npy` files. A `manifest.json` per directory gives the configuration and the expected payload. WPCR and the phase search both decode every recording; WPCR is the more robust of the two: with a transmitter clock 1 percent off the nominal rate the search fails on a 50 byte frame while WPCR decodes it (a test checks this). The tool's `per` and `txper` subcommands measure the packet error rate of the live receiver and of the transmitter.

## Soft receiver and transmitter

The C framers are `lib/flrc/flrc_phy.c` (`include/zsdr/flrc_phy.h`). They put the framing above on the 2 samples per symbol receiver `gfsk_d2` and the sync search `gfsk_sync` of [lib/gfsk](../modem/gfsk.md). `flrc_ref.py` is their executable twin, and the unit vectors come from it. A frame leaves the receiver with its CRC verdict, payload, header, rate found and carrier offset.

- The receiver locks its timing loop on the alternating AGC preamble and follows the clock through the frame.
- The sync search runs in the precoded stream for FLRC and in the raw stream for GFSK, with a tolerance of bit errors.
- Several sync candidates are tried when the first one fails its CRC: a near sync word can match at a wrong position.
- The reference builds coded frames (`flrc_frame_bits`, `fec_encode`) and decodes them with `fec_decode`; `flrc_parse` and `flrc_demod` still handle coding rate 1 only.
- `sflrc rx start ... cr=1|3/4|1/2` selects the coding rate (1 is uncoded). The receiver then decodes header, payload and CRC through the Viterbi decoder; a coded frame without header knowledge uses the open-ended decode with a best end state.
- With `CONFIG_ZSDR_FLRC_PIE` the Viterbi runs on the vector unit. `rx start` first runs the kernel against its C twin (`flrc_fec_pie_check`); on any mismatch the receiver falls back to the C twin (fail closed). `sflrc rx stats` names the decoder in use: `stats: fec_pie=pie|c_twin selftest_bad=<n>`.

### Signal gate

The app puts a level gate of `lib/sdrdsp` in front of the decoder (`apps/flrc/src/rx_burst.c`). It opens 6 dB over a slow noise floor, closes at 3 dB with a hang of 200 us and passes a pre-roll of the preamble. The burst goes through a 256 KiB PSRAM FIFO, so that the decoder lags without lapping the sample stage (`ZSDR_STAGE_WORDS`, 16240 words: 8 ms at 2 MS/s, 4 ms at 4 MS/s). An optional classifier drops bursts of the wrong length or a non-constant envelope (default: log only), and a servo can move the open threshold with the reject rate (default off). Without the gate the decoder starts on noise: about 4400 false starts in a bench run in which the gate leaves about 700 (measured on the bench, 2026-12-10).

### Cost

Measured with `sflrc rx fec` (the Viterbi) and the profile build (`prof.conf`, `sflrc rx prof`), the app on a DevKitC at 240 MHz (M):

| Part | Cycles |
|---|---|
| Viterbi, one 117 byte frame (968 data bits), CR 1/2, vector kernel | 267k |
| the same at CR 3/4 | 239k |
| the same, scalar C | 1.17M |
| demodulation in a burst, per input sample, bench 2026-12-10 | about 400 |
| idle, per input sample, bench 2026-12-10 | 80 to 140 |

The idle row is the receiver's work with the gate on: the framer does not run until the gate opens, so it covers only the stage scan and the gate.

The decoder runs at the frame's end in 1.1 ms of CPU time at 240 MHz for a 117 byte frame. The demodulator is the limit, not the decoder. At 4 MS/s the budget is 60 cycles per input sample (120 at 2 MS/s). At 1.3 Mb/s a symbol is 3.08 samples and 185 cycles, and a burst costs about 400 per sample, about 1230 per symbol. So the decoder lags the air and the gate and the FIFO carry it over the pauses between frames. Back-to-back frames at 1.3 Mb/s are therefore not sustained. On air (2026-12-11) the per-sample path costs about 313 cycles per call of the event loop, most of it the edge and mid matched filters (about 190 each) and the symbol step (about 330); bit-identical changes (inlining the edge event, a 32-bit power sum) moved this by under 1 %. Faster paths change the output (fused I/Q taps, skipping the mid filter, a lower sample rate) and are not done.

## Results

The matrices are run by `flrc_cap.py per` and `txper` (100 frames per cell for the receive tables and the coded transmit cells, 50 for the uncoded transmit rows; the SX1280 sends at -18 dBm into a load board, the S3 at gain step 0) (M). The `--matrix` option does not set the coding rate: the coded cells need `--cr` on each run. CRC errors are 0 in every cell, a miss is a frame the receiver never synchronised to. The summary tables are in the [flrc](../../apps/flrc/README.rst) README; here the reading.

- **Uncoded FLRC**, S3 receives: 92 to 100 of 100 at all six rates, the worst cell at 520 kb/s (92).
- **GFSK**, S3 receives: h 1.0 at 250 and 1000 kb/s gets 98 to 100. h 0.5 gets 86 to 92: a one symbol differential detector loses about 2 dB to the ISI of a Gaussian pulse at h 0.5 BT 0.5, which a multi symbol or coherent detector would recover (deferred). 2 Mb/s h 1.0 needs 8 MS/s and is not supported.
- **Coded FLRC**, S3 receives, 6, 64 and 117 bytes: at CR 1/2 87 to 100 and at CR 3/4 91 to 99, the same spread as uncoded. No frame failed its CRC, so the misses are synchronisation misses, not decoder errors.
- **Coded FLRC**, S3 sends, the SX1280 receives: all 36 cells (CR 1/2 and 3/4, six rates, 6, 64 and 117 bytes) 100 of 100. The sender's frames are bit-exact.
- **Sync misses** were traced to acquisition on the short alternating preamble: with a 16 bit AGC preamble 75 percent of the bursts synchronised at first, 95 percent with 32. The receiver searches with a wider sync tolerance, refines the carrier offset on the sync word, and re-decides the sync bits at the configured tolerance, which moved the rate from 157 to 189 of 200.

### Transmitter

The S3 sends the same frames. `lib/flrc/flrc_tx.c` (`include/zsdr/flrc_tx.h`) encodes the bits with the framers' own code (`flrc_phy_air_bits()`: AGC preamble, sync word, header, payload, CRC, whitening, MSK precoding) and modulates them with `gfsk_modx` from [lib/gfsk](../modem/gfsk.md). Burst ramps and the carrier offset are options of the modulator.

- The transmit engine is shared with the LoRa app: `lib/app_common/src/app_s3tx.c` claims the radio, checks the gain, streams into the gapless ring and plays out. `apps/flrc/src/s3tx.c` holds the settings and the `sflrc tx` shell.
- The stream runs at 5 MS/s. A signal that does not fit it is refused with the reason, so GFSK at 2 Mb/s cannot be sent.
- A frame is rendered whole into PSRAM before the radio is on, because the modulator is not in IRAM. A frame that does not fit `CONFIG_APP_FLRC_TX_PRERENDER_KB` is refused.
- Gain is capped by `CONFIG_APP_FLRC_TX_GAIN_MAX`, default the weakest step. Every frame sets the step, reads it back and stops if it differs.
- The renderer is chunk invariant: any chunk size gives the same samples.

Measured on air with `flrc_cap.py txper` (the S3 sends at -18 dBm gain step 0, the SX1280 receives at about -43 dBm, 50 frames per row):

- 650 kb/s, BT 0.5, 64 bytes: 50 of 50 frames, no CRC error (M).
- The matrix of 90 rows (FLRC six rates, BT off, 0.5 and 1.0, header, 6, 64 and 117 bytes; GFSK 250, 1000 and 2000 kb/s) ran 86 rows of 50 frames: 4300 frames sent, 4249 arrived (M). Four rows (GFSK at 2 Mb/s) were refused.
- Every GFSK row was clean (M). The FLRC rows lost one to three frames each. The cause is SX1280 false syncs on noise at -89 to -101 dBm, with about 50 percent bit errors, which a fixed-length receive counted as a CRC error. The app counts them as a separate noise class now. The real frames were bit-exact, 148 of 148 at 1.3 Mb/s with BT 0.5 (M).

## Open items

- Coding rates 1/2 and 3/4: the missing flip in the one 3/4 variable header frame, and CRC24/CRC32 with coding, are not explained or measured. Lengths up to 117 bytes are verified by the PER matrices only.
- CRC coverage with the sync word off: the reference covers header and payload only, unmeasured.
- The programmable CRC polynomial and seed (registers 09C6 to 09C9) and what they do to the CRC in each mode.
- Whether the GFSK whitening seed depends on anything (it is the fixed value above in every capture so far).
- The modulation index h of the other FLRC bit rates (65 kHz deviation is measured at 260 kb/s only; the PER matrices at all six rates agree with 0.5).
- Sync word slots 2 and 3 and the errata prefixes of the sync word.
- GFSK at 2 Mb/s (the 1 Mb/s and h 1.0 rows work in the PER matrix, but their framing was not recorded).
- GFSK whitening against the BLE whitening (`le_dewhiten`): the sequence here is the one measured for GFSK; whether it equals BLE's with some seed is not compared.
- The BLE mode.

<!-- nav-start -->
Previous: [flrc](../../apps/flrc/README.rst) · Up: [Apps](index.md) · Next: [usb_bulk_iq](../../samples/usb_bulk_iq/README.rst)
<!-- nav-end -->
