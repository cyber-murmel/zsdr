# flrc internals

<!-- nav-start -->
Previous: [lora internals](lora-internals.md) · Up: [Apps](index.md) · Next: [usb_bulk_iq](../../samples/usb_bulk_iq/README.rst)
<!-- nav-end -->

The framing of the SX1280's FLRC and GFSK packet modes as measured on air for the [flrc](../../apps/flrc/README.rst) app, and the host reference that implements it. The reference is `apps/flrc/tools/flrc_ref.py`, the capture tool is `apps/flrc/tools/flrc_cap.py`, the tests are `tests/host/test_flrc_ref.py`.

## How it was measured

What was measured: FLRC coding rate 1 at 260 kb/s with BT off (and one frame with BT 0.5), GFSK `rate=250_600` (250 kb/s, h 0.5), payloads of 6 bytes, and the recordings that vary the sync word, header, CRC code and whitening. Everything else below (the field ranges, the other bit rates, BT 1.0, the preamble lengths) comes from the datasheet or from the SX1280's setting names and is not checked on air.

The T3-S3's SX1280 sends one packet per `sflrc sx sendn` at 2475 MHz and -18 dBm. An ESP32-S3 DevKitC records the raw I/Q at 16 MS/s with the signal at +4 MHz (the receiver's LO sits 4 MHz below). The payload is a big endian 16 bit sequence number followed by the bytes 02 03 04 05 and so on (byte k is k). The host mixes the 4 MHz away, low passes with a boxcar of 0.8 symbol, takes the phase difference of consecutive samples (the discriminator), recovers the symbol clock and slices at the symbol centers. The bit stream is searched for the known preamble and sync word in all four sign and alternation combinations. Whatever decodes and has a CRC that checks is the framing; the CRC polynomials were found by solving for them on the captured frames (the `crcsolve` style search over width, polynomial and initial value).

The deviation measured is 65 kHz at 260 kb/s FLRC (h = 0.5, minimum shift keying) and 62.5 kHz for GFSK `rate=250_600` (h = 0.5, 250 kb/s).

## FLRC (coding rate 1)

The modulation is two-level FSK with a phase that never jumps, h = 0.5 (MSK). The bandwidth-time product of the Gaussian filter is off, 0.5 or 1.0 (GMSK). The bit rates are 1.3, 1.04, 0.65, 0.52, 0.325 and 0.26 Mb/s. The coding rates 1/2 and 3/4 are coded and not known yet: the reference raises `NotImplementedError` for them.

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

### MSK precoding

The data are not the frequency signs. With the discriminator's frequency bits f (1 is a positive frequency) the data bits are d(k) = d(k-1) xor f(k) xor alt(k), where alt alternates 0, 1, 0, 1. A coherent MSK receiver yields d directly. The transmitter does the inverse, f(k) = d(k) xor d(k-1) xor alt(k). Matched against the captures (the recorded slicer bits equal the precoder's output with no bit errors), the alternation is 1 at the first AGC preamble bit and the state before that bit is 0. `msk_precode` and `msk_decode` default to that (`alt=1, inv=0`); a receiver that does not know where the frame starts searches the four combinations of alternation phase and inversion, as `flrc_demod` does.

### Time on air

The burst lasts bits / bit rate plus about 60.5 us of transmit ramp (from the earlier time-on-air matrix).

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

Recordings: 8 FLRC and 6 GFSK bursts in `tests/host/data/flrc` and `tests/host/data/gfsk`, each a 16 MS/s capture mixed to baseband, averaged by 4 (4 MS/s) and trimmed to the burst plus 50 us, as interleaved int16 in `.npy` files. A `manifest.json` per directory gives the configuration and the expected payload. WPCR and the phase search both decode every recording; WPCR is the more robust of the two: with a transmitter clock 1 percent off the nominal rate the search fails on a 50 byte frame while WPCR decodes it (a test checks this). The tool's `per` subcommand (packet error rate of the live receiver) is not part of this phase: it moves to Phase 5, because it needs the live receiver in C.

## Open items

- FLRC coding rates 1/2 and 3/4: the coded layout is not measured.
- CRC coverage with the sync word off: the reference covers header and payload only, unmeasured.
- The programmable CRC polynomial and seed (registers 09C6 to 09C9) and what they do to the CRC in each mode.
- Whether the GFSK whitening seed depends on anything (it is the fixed value above in every capture so far).
- FLRC bit rates other than 260 kb/s, and their modulation index h (65 kHz deviation is measured at 260 kb/s only; 0.5 is assumed for the rest), and BT 1.0.
- The variable FLRC header across payload lengths 6 to 127 (only 6 bytes seen).
- Sync word slots 2 and 3 and the errata prefixes of the sync word.
- GFSK at 1 and 2 Mb/s and h 1.0 (only 250 kb/s, h 0.5 measured).
- GFSK whitening against the BLE whitening (`le_dewhiten`): the sequence here is the one measured for GFSK; whether it equals BLE's with some seed is not compared.
- The BLE mode.

<!-- nav-start -->
Previous: [lora internals](lora-internals.md) · Up: [Apps](index.md) · Next: [usb_bulk_iq](../../samples/usb_bulk_iq/README.rst)
<!-- nav-end -->
