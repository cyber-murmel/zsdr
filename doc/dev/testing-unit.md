# Testing: unit tests

<!-- nav-start -->
Previous: [Testing](testing.md) · Up: [Testing](testing.md) · Next: [Testing: host tests](testing-host.md)
<!-- nav-end -->

This page lists the ztest suites by area and what each checks. Read it when you add or run a unit test. It belongs to [Testing](testing.md).

## Unit tests

### Suites

Each table lists the main ztest suites of one area and what they check. The directories under `tests/unit/` hold all of them, a few small ones not named here.

#### Radio, DSP and sample paths

| Suite | Covers |
|---|---|
| `iq_pack` | the `vrt_49_2` S3 app's I/Q packing |
| `vrt_49_2_s3` | the `vrt_49_2` S3 build (`src/s3/`): the replies and zsdr calls for command packets of the receive and transmit stream, the ignored input, and the receive stream's context and data packets, against golden bytes (`golden.h`) |
| `zsdr_diag16_edge` | the choice of the GPIO synchronizer edge at the start of the 80 MS/s mode (`lib/zsdr/src/zsdr_diag16_edge.h`): the order of the trials, the early ends, the winner and the extra trials for its last clean one, against a scripted fake of the trials |
| `diag_dsp` | the diagnostic-bus ring's box16 and CIC decimator, bit-exact against naive references |
| `dsp` | the shared signal processing helpers: the windows, sinc, the Kaiser window's I0 and beta of `zdsp/design.h` and the FFT against a direct DFT and whole-cycle tones of `zsdr_dsp.h` | <!-- term-ok -->
| `zdsp_design` | the filter design of `lib/dsp/design` (`zdsp/design.h`): every window, sinc, Kaiser and tap builder against the outputs the callers' own code gave before it moved there (CRC-32 and first and last value, floats as bit patterns), `zdsp_rs_taps_init`, and that the module reproduces the fixed 802.15.4 receive taps | <!-- term-ok -->
| `zdsp_fft16` | the int16 FFT of `lib/dsp/fft16` (`zdsp/fft16.h`): the twiddle builder and the C models against the tables and transforms the callers' own code gave before it moved there (CRC-32 and first and last value), a tone in its bin; the vector kernels (S3, P4) against the model are `tests/bench/zdsp_kern` on the board | <!-- term-ok -->
| `zdsp_ops` (suite `zdsp_atan2`) | the atan2 module of `lib/dsp/atan2` (`zdsp/atan2.h`): the binary angle (divide and reciprocal table), the fsk modem's shift down, the phase step, the Q16 angle of the GFSK receiver and the float arctangent of the rate estimate against the outputs the callers' own code gave before it moved there (CRC-32 per input magnitude); the reciprocal quotient against the divide for every 15 bit pair, the float leading zero count against the instruction | <!-- term-ok -->
| `zdsp_ops` (suite `zdsp_polar`) | the approximate phase and magnitude of `lib/dsp/polar` (`zdsp/polar.h`), the C reference against the exact angle and square root in double precision: the phase bound, the magnitude as the rounded root, the corners, axes and zero, the +-300 square and random samples of the whole int16 plane, and that the public name is the reference here |
| `zdsp_ops` (suite `zdsp_pack`) | the pack module of `lib/dsp/pack` (`zdsp/pack.h`): the block pack's C model, the int8 widening and the saturations against the outputs the callers' own code gave before it moved there (CRC-32 of both planes with guard bytes, over lengths and alignments), and the edges of the saturations; the vector kernels (S3, P4) against the model are `tests/bench/zdsp_kern` on the board | <!-- term-ok -->
| `zdsp_ops` (suite `zdsp_rotate`) | the Q15 rotation `zdsp_rotate_q15` of `zdsp/zdsp.h` (header only), against the outputs the GFSK front end's and the LoRa front end's own expressions gave before it moved there (CRC-32 over edge, random and full-circle phases), and the saturation at the extremes | <!-- term-ok -->
| `zdsp_ops` (suite `zdsp_cic`) | the CIC3 core of `lib/dsp/cic` (`zdsp/cic.h`, header only): the diag decimator through the real `zsdr_diag_dsp.h` fed in chunks and the receiver's decimator around the core, against the outputs the callers' own code gave before it moved there (CRC-32 over rates and extreme and alternating inputs) | <!-- term-ok -->
| `zdsp_ops` (suite `zdsp_fs4`) | the -fs/4 mixer of `lib/dsp/fs4` (`zdsp/fs4.h`): the block rotation's C model and the per-sample step against the ring's scalar rotation before the move (CRC-32 over group counts, patterns and phases), and the wrap of the int16 minimum; the vector kernels (S3, P4) against the model are `tests/bench/zdsp_kern` on the board | <!-- term-ok -->
| `lte` | the LTE crystal calibration's estimator and temperature model (below) |
| `chancap_dsp` | the channelized + burst-gated capture's filter bank, decimator bank and detector, against a direct floating point model: tones per channel, rejection, the decimator, the detector |
| `gapless_sort` | the C6 gapless receiver's width sorting on synthetic 80 MS/s dump words: Wi-Fi-wide noise wide; Bluetooth LE, 802.15.4 and two tones at any spacing narrow; the DC taken out; the mean frequency |
| `arb_pred` | the radio arbiter's wake predictor on synthetic Wi-Fi enable times: the period as a median (robust to an odd long awake phase), the phase, MAX modem and ESP-NOW patterns, a change of power save, staleness |
| `zsdr_seg` | the gapless block's segment codec against a model of the format, also under ASan |

`lte` checks:

- cells decoded from synthetic synchronization signals in noise;
- offsets, and the reference signals' fine offset to a few Hz;
- a 1 ms interval, and a search interval shorter than the capture;
- noise rejected;
- the ppb arithmetic;
- the points and fit of `zsdr_cal.h`.

#### IEEE 802.15.4

| Suite | Covers |
|---|---|
| `ieee154_phy` | the 802.15.4 PHY |
| `ieee154_dsp` | the driver's signal processing |

With `IEEE154_TABLES` set, both also print their sweep tables ([Sweep tables](#sweep-tables)).

#### LoRa

| Suite | Covers |
|---|---|
| `lora_phy` | the soft LoRa receiver (`lib/lora`): the coding chain against vectors of `apps/lora/tools/lora_ref.py` (`tests/unit/lora_phy/gen_vectors.py`), synthetic frames with carrier, timing and sample clock offsets and noise, and the five SX1280 recordings of `tests/host/data/lora` |

With `LORA_MATRIX_DIR` set to a directory of the 18 capture matrix recordings (`.cs16` and `.json`, not in the repository), `lora_phy` also decodes those. With `LORA_SWEEP` set it prints the frame success over SNR of one configuration, to compare with `tests/unit/lora_phy/sweep.py` (lora_ref.py's receivers).

#### Link codecs and modems

`tests/unit/link` holds the link's codecs and modems:

| Suite | Covers |
|---|---|
| `link_rs` | RS(255,223) |
| `link_bch` | BCH |
| `link_hamming` | Hamming(128,120) |
| `link_qam`, `link_ofdm` | the QAM and OFDM modems: frames through a simulated channel, decoded as the host simulators in `apps/link/tools` do |

The suites `lora_tx` and `lora_cal` (the arithmetic of `slora cal run`) are ztest suites of one image, `tests/unit/lora_tx` (`src/tx.c`, `cal.c`; scenario `unit.zsdr.lora_tx`). The suites `vrt_eth` and `vrt_vfy` (the 80 MS/s check of `apps/vrt_49_2`) are one image, `tests/unit/vrt_eth` (`src/eth.c`, `vfy.c`; scenario `unit.zsdr.vrt_eth`).

#### P4 channelizer and pcap

| Suite | Covers |
|---|---|
| `zsdr_pfb` | the P4's channelizer and burst detector of the gapless stream: the tests' float reference bank against numpy; M = 20 too (numpy reference regenerated with it) |
| `zsdr_pfbq` | the fixed-point bank and its PIE kernels against that reference; M = 20 too; on the badge also the longest interrupts-off interval of each PIE step, bounded at 20 us |
| `zsdr_link_host` (with `zsdr_link`, the codec, one image: `tests/unit/zsdr_link`, `src/link.c`, `host.c`) | the P4 apps' host side of the serial transport to the C6: requests, replies and the splitter of the radio's stream |
| `pcapng` | the pcap app's pcapng writer and records, byte for byte: blocks, the records, the comment |
| `pcap_ble` | its Bluetooth LE decoder: the ubertooth_le golden packets GFSK modulated at 2 and 4 samples a symbol, LE 1M and 2M, offsets, bad CRCs, CONNECT_IND, an SNR sweep |
| `pcap_wpan` | its 802.15.4 decoder and the PHY's receiver instances: frames through the fixed-point bank, from one bin and from two neighbors combined; the combination's signs; bad FCS; the channel mode's 2 MS/s from the C6's boxcar at three chip offsets |
| `pcap_generic` | its generic burst analysis on synthetic bursts; its sample cap |
| `pcap_chain` | the survey path end to end: Bluetooth LE packets GFSK modulated at 80 MS/s at six bins, through the bank, decoded from their bin; nothing from the mirror bin |

#### osmosdr and Ubertooth

The suites `ubertooth_core`, `ubertooth_tx` and `ubertooth_le` are ztest suites of one image, `tests/unit/ubertooth` (`src/core.c`, `tx.c`, `le.c`; scenario `unit.zsdr.ubertooth`).

| Suite | Covers |
|---|---|
| `zsdr_dev` | the osmosdr protocol's request checks, GET_INFO reply and block header check |
| `ubertooth_core` | the Ubertooth app's USB requests, clock and queue |
| `ubertooth_tx` | its GFSK modulator and packet builders |
| `ubertooth_specan` | its spectrum analyzer |
| `ubertooth_le` | its BLE packet finder and connection follower, against golden vectors of `tools/le_ref.py` |
| `ubertooth_demod` | its GFSK demodulator, BR symbol blocks, RSSI conventions and hop sequences (below) |

`ubertooth_demod` checks:

- LE and BR bursts from a generator of its own: clean, near full scale, 60 kHz off in noise;
- the squelch keeping noise out and the preamble in;
- the time stamps over a gap;
- the noise floor after a loud start and across a gap;
- the modes' floor measurement (a low percentile) on plain noise and under Wi-Fi bursts 91 % of
  the time;
- the clip guard's gain steps;
- blocks, idle fill and the status flags;
- the sweep and AFH channel orders;
- the production demodulator against the frozen reference `gfsk_ref`, symbol for symbol with
  level, floor and horizon, on 8 bit LE and BR streams, under Wi-Fi bursts and at the extremes,
  pushed in pieces of 1, 256, 3000 and random sizes, with gaps and squelch changes.

#### GFSK modem and FLRC

The suites of the generalized GFSK modem in `lib/gfsk` and of the FLRC and GFSK framers on it
(`lib/flrc`):

The suites `gfsk_rate`, `gfsk_sync` and `gfsk_modx` are ztest suites of one image, `tests/unit/gfsk` (`src/rate.c`, `sync.c`, `modx.c`; scenario `unit.zsdr.gfsk`).

| Suite | Covers |
|---|---|
| `gfsk_rate` | the rate front end: round trips over bit rates, modulation indexes and Gaussian BT, a carrier offset and its estimate from the preamble, a clock offset, noise, chunk splits, the exact rate and a long stream's position, the DC remover, the NCO, gain and saturation, the limits of `init` |
| `gfsk_d2` | the 2 samples per symbol receiver: round trips, timing and clock offset and their estimates, carrier offset (tracked, fixed, refined), a low IF, the power trigger and the sync word reach, framer detection and false syncs, the operation counts, and a sweep table |
| `gfsk_sync` | the sync word correlator: bit errors and lengths, the soft score, false hits, up to three slots, adjacent hits as one run per slot, the queue and its dropped count |
| `gfsk_modx` | the generalized modulator: the phase error against the ideal over rates and indexes up to 4, bit order, a frame length without drift, chunk split invariance, constant envelope and ramps, an IF offset |
| `flrc_phy` | the FLRC and GFSK framers: CRC, whitening and MSK precoding, frame bits, the FLRC rates and the GFSK grid, impairments, two frames in a ring, noise only, the recordings of `apps/flrc/tools`, live against fed input, and in `test_states.c` the candidate second chance (`ST_ALT`), the choice among simultaneous matches, a flush that aborts a frame, a late end stamp when a candidate is read again, a full record that delivers no frame, and a long alternating prefix (skipped while the carrier offset estimate after 400 or more alternating bits is off, finding 9); `test_acq.c` (`flrc_acq`) the acquisition at a short preamble, the half symbol retiming and the burst start cuts |
| `flrc_phy` (scenario `unit.zsdr.flrc_phy.prof`) | the same suite built with `CONFIG_ZSDR_FLRC_PROF=y`, so the per-stage cycle counters of the profile build (`sflrc rx prof`) compile and run with the framers |
| `flrc_tx` | the FLRC and GFSK transmitter (`unit.zsdr.flrc_tx`): the bits on air against `flrc_ref.py`, the I/Q against the model of `flrc_tx_vectors.py`, chunk split invariance, refused settings, and round trips through the C receiver over rates, BT, an IF, a ramp, a carrier offset and noise |
| `flrc_fec` | the code of coding rates 1/2 and 3/4: coded lengths, the impulse span, the encoder and the Viterbi decoder against the recordings, round trips and noise, the unexplained first CRC bit flip, the C twin against a separate reference decoder, erasures of the punctured bits, a noise sweep (the vector kernel runs on the board: `sflrc rx fec`) |
| `flrc_gate` | the signal gate of `lib/dsp` (`zdsp_gate`, class, servo): open and close thresholds, hysteresis, hang, pre-roll, the floor frozen while open and kept across holes, feed size invariance, the length limit and the envelope metric, overlong spans and re-baselining, the servo's rise, clamp and recovery |
| `flrc_s3tx_band` | the band edge check of the S3 transmitter (`unit.zsdr.flrc_s3tx_band`, `s3tx_band_ok`): inside, exactly at and one Hz or kHz over each edge, positive and negative carrier offset, the FLRC rates and a GFSK bandwidth |
| `flrc_rx_burst` | the burst path of `apps/flrc/src/rx_burst.c` on a host build of the stage (`unit.zsdr.flrc_rx_burst`, `rx_burst_get_stats`): a burst queued whole, the trailing reader lapped by the sink, a hole in the stream with and without a span, a scan chunk overwritten between peek and advance, the copy reader lapped (span dropped, `hole_drops`), a full FIFO and a full span queue (`overruns`), `rx_burst_stop` counting dropped spans, each with the recovery to the next burst |
| `sx128x_modes` | the SX1280 driver's FLRC, GFSK and BLE modes against an emulator: registers, frames, CRC codes, sync tolerance, preamble rules and a return to LoRa |

The frozen Ubertooth path (`gfsk_demod`, `gfsk_mod`, `gfsk_ref`) stays in the `ubertooth_*` suites above.

#### Zigbee

The Zigbee stack of `lib/zigbee` has five suites:

- `zigbee_crypto` and `zigbee_frame`, both against independent implementations (two ztest suites of one image, `tests/unit/zigbee_frame`: `src/crypto.c`, `frame.c`);
- `zigbee_znp`;
- `zigbee_mac`;
- `zigbee_stack`.

### Running

```
zsdr/scripts/run-unit-tests.sh
zsdr/scripts/run-unit-tests.sh -s unit.zsdr.link    # one test
```

- The script runs twister on `native_sim/native/64` with `NSI_OPT=-O2`.
- Plain `native_sim` is 32-bit, and this nix shell has no 32-bit glibc. `ILP32=1` (below) runs
  the suites tagged `ilp32` there, on CI and other hosts that have it.
- Scenarios marked `slow: true` are built but not run; see [Slow scenarios](#slow-scenarios).
- Without an optimization level, glibc's `_FORTIFY_SOURCE` check warns inside native_sim's own
  runtime code, and `-Werror` makes that fatal.
- `tests/unit/link` builds the link's sources with `-U__ZEPHYR__`, so their host branch is
  compiled instead of the ESP-IDF one.
- The suites draw their random input from `tests/common/include/test_rng.h` (xorshift64 and
  normal deviates), seeded before each case.

### UBSan

```
UBSAN=1 zsdr/scripts/run-unit-tests.sh
```

- A second pass over every suite with `CONFIG_UBSAN=y` and `-fno-sanitize-recover=undefined`, so
  the first finding aborts the test and fails it. One switch, no per-suite scenarios.
- It writes to `twister-out-ubsan`. CI runs it after the unit tests; pre-commit runs only the
  normal pass, to keep its run time.
- Findings print `file:line: runtime error: ...` in the test's `handler_stderr.log`.

### ILP32

```
ILP32=1 zsdr/scripts/run-unit-tests.sh
```

- Runs only the suites tagged `ilp32` on 32-bit `native_sim`, into `twister-out-ilp32`.
- The ESP32 targets are ILP32 (`int`, `long` and pointers are 32 bit), the 64-bit host is not.
  The tagged suites depend on that layout: struct sizes and offsets, wire formats, packed
  structs, pointer and integer casts. See [CI](testing-ci.md#32-bit-unit-tests) for the list and
  the rule that chooses it.
- The nix shell has no 32-bit glibc, so run it where one is installed.
- The address-sanitizer twins (tag `asan`) are native/64 only, and `UBSAN=1` leaves them out.

### Coverage

```
NIX_HARDENING_ENABLE= zsdr/scripts/run-unit-tests.sh \
  --coverage --coverage-basedir . --coverage-formats html
zsdr/scripts/coverage-summary.py zsdr/twister-out/coverage_summary.json
```

#### Build

- Coverage builds without optimization.
- The nix shell's compiler wrapper defines `_FORTIFY_SOURCE` regardless, and glibc's warning about
  that is fatal under `-Werror`.
- The empty `NIX_HARDENING_ENABLE` turns the wrapper's hardening off for the run. Ubuntu's gcc, as
  in CI, defines it only when optimizing.

#### Output

- Twister builds the suites with `CONFIG_COVERAGE`, runs them and has gcovr merge the results. The
  script runs twister from the repository root.
- `twister-out/coverage/index.html` shows coverage per file and line.
- `twister-out/coverage_summary.json` feeds `scripts/coverage-summary.py`, which prints the
  Markdown table CI puts on the job's summary page.
- The test sources themselves (`tests/`) are left out.
- Coverage counts only the files some unit test compiles. The script lists the C sources under
  `lib/` and `apps/` that none does: the radio drivers and the app glue, which only the
  integration and regression tests reach on the boards.

### Slow scenarios

- `unit.zsdr.gfsk_d2.sweep`, `unit.zsdr.gfsk_d2.prof` and `unit.zsdr.flrc_phy.prof` carry
  `slow: true`. They print tables (the sweep asserts only that it initializes), so a normal run
  only builds them: twister runs a slow scenario only with `--enable-slow`.
- Run them with `--enable-slow`, for example
  `zsdr/scripts/run-unit-tests.sh --enable-slow -s unit.zsdr.gfsk_d2.sweep`.
- The IEEE 802.15.4 tables below are not slow scenarios: they are test cases that wait for
  `IEEE154_TABLES`.

### Sweep tables

#### Cases

`ieee154_phy` and `ieee154_dsp` each hold one more test case, skipped unless the environment
variable `IEEE154_TABLES` is set (to anything):

| Case | Table |
|---|---|
| `test_per_table` (`ieee154_phy`) | the PHY's packet error rate over SNR and carrier offset |
| `test_decimator_table` (`ieee154_dsp`) | the decoded fraction of the driver's chain through each decimator over SNR |
| `test_cfo_estimator_accuracy` | with the variable set, also prints its carrier offset estimates |

These are the tables [IEEE 802.15.4](../modem/ieee802154.md#simulated-error-rate) quotes, and
what tuning the PHY or a decimator needs.

#### Running the tables

```
zsdr/scripts/unit-tables.sh          # both
zsdr/scripts/unit-tables.sh phy      # the PHY error rate table
zsdr/scripts/unit-tables.sh dsp      # the decimator table
```

- The script runs the two tests with `IEEE154_TABLES=1` and prints their logs.
- On an idle machine each table takes between half a minute and a minute, plus the build.
  Concurrent builds can triple that, hence the generous twister timeouts of these ids (300 s and
  900 s).
- The table cases also assert what the documentation claims, after printing the whole table, so a
  regression fails the run and still shows the numbers:
  - `phy`: no frame lost from 6 dB SNR up, none twice, none with wrong content;
  - `dsp`: each decimator column reads 1.000 from 2 dB above the SNR where it first does.
- Without the variable the cases are skipped, and the unit tests stay at a few seconds.

The other pages of this set: [Testing: host tests](testing-host.md), [Testing: integration tests](testing-integration.md), [Testing: regression tests](testing-regression.md), [Testing: bench apps](testing-bench.md) and [Testing: smoke tests, CI and other tools](testing-ci.md).

<!-- nav-start -->
Previous: [Testing](testing.md) · Up: [Testing](testing.md) · Next: [Testing: host tests](testing-host.md)
<!-- nav-end -->
