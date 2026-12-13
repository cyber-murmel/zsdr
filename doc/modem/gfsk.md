# GFSK and Bluetooth LE

<!-- nav-start -->
Previous: [IEEE 802.15.4](ieee802154.md) · Up: [Modulation and coding](index.md) · Next: [Burst gating and detection](burst-gating.md)
<!-- nav-end -->

This page covers the tree's GFSK receivers: the Ubertooth demodulator on the ESP32-S3, Bluetooth LE decoding of channelizer captures on the host, and the MicroPython burst receiver. It also covers the Ubertooth modulator and the generalised modem that shares its library. Read the demodulator first; the other parts stand alone. Mechanism sits in collapsed blocks.

## What GFSK is here

GFSK sends bits as small frequency steps of the carrier. A receiver measures the phase step between samples and slices it into bits. [IEEE 802.15.4](ieee802154.md) uses the same phase-difference idea in its discriminator.

The parts of this page:

- the [Ubertooth demodulator](#ubertooth-demodulator), on the ESP32-S3 ring's 4 MS/s stream, the largest part;
- the [software modem library](#the-software-modem-library): which code lives where, and the frozen 1 Msym/s path against the generalised one;
- the [Ubertooth modulator](#ubertooth-modulator-reused-symbols), which sends Bluetooth LE;
- [Bluetooth LE from channelizer captures](#bluetooth-le-from-channelizer-captures), on the host;
- the [MicroPython burst receiver](#micropython-burst-receiver).

The decoders of the pcap app, with their Bluetooth LE gates, are in [Burst gating and detection](burst-gating.md). The 2-GFSK parameters and the frame of the MicroPython data link are in [micropython](../../apps/micropython/README.rst).

```{include} _gfsk/01-ubertooth-demodulator.md
```

## The software modem library

The modem lives in `lib/gfsk`, and its public headers are `include/zsdr/gfsk_*.h`. Two users share it: the Ubertooth app and `lib/flrc`, whose framers cover FLRC and the SX1280 GFSK packet mode. The library has two paths that share a few files.

**Frozen 1 Msym/s path.** The Ubertooth app uses it, and its behaviour is unchanged.

- C sources: `gfsk_demod.c`, `gfsk_mod.c`, `gfsk_ref.c`.
- S3 kernels: `gfsk_pie.S`, `gfsk_slice.S`, `gfsk_groups.S`.
- Headers: `gfsk_demod.h`, `gfsk_mod.h` and `gfsk_ref.h`.
- The symbol type is in `gfsk_sym.h`.
- It is bit-exact: the demodulator emits the same symbols as the reference `gfsk_ref`, which the unit tests and `ubt rx bench` check.
- The app compiles it into its own target through `lib/gfsk/sources.cmake`, so the objects keep their names and placement. The lists are `GFSK_SOURCES`, `GFSK_ASM` and `GFSK_REF_SOURCES`.
- `gfsk_mod` is the fixed modulator of this path: 1 Msym/s, the Bluetooth deviations, 40 samples a symbol.

**Generalised path, opt-in.** The FLRC framers and the SX1280 GFSK framer of `lib/flrc` use it (`flrc_phy.h`). It adds files and changes nothing in the frozen path.

- `gfsk_rate` (`gfsk_rate.c`): the rate front end. It turns planar int16 I/Q at the capture rate into the 4 samples per symbol int8 stream of the frozen demodulator, for bit rates of 125 kb/s to 2.6 Mb/s. Its DC remover and NCO are the shared `gfsk_fe` stage.
- `gfsk_d2` (`gfsk_d2.c`): the receiver at 2 samples per symbol. One polyphase filter is the receive filter, the resampler and the optional low-IF mixer. A trigger, a timing loop and a carrier offset estimate work on the preamble, and the output is soft bits.
- `gfsk_sync` (`gfsk_sync.c`): the search for sync words of 8 to 64 bits in up to three slots, with a tolerance of bit errors and a queue of matches.
- `gfsk_modx` (`gfsk_modx.c`): the generalised modulator, a counterpart of `gfsk_mod` for any bit rate and output rate. The modulation index goes up to 4, and the Gaussian BT is off, 0.5 or higher. Its output is Q15 I/Q with optional IF, carrier offset and burst ramps.
- The receive sources are `GFSK_RATE_SOURCES` in `sources.cmake`, the modulator's `GFSK_MODX_SOURCES`.
- The filter taps come from `lib/sdrdsp`, the generic DSP that moved out of `lib/lora`.

**Users.**

| User | Uses | What it does |
|---|---|---|
| [ubertooth](../../apps/ubertooth/README.rst) | the frozen path | Bluetooth LE and BR at 1 Msym/s, behaviour unchanged by the move into the library |
| [flrc](../../apps/flrc/README.rst) (`lib/flrc`) | `gfsk_d2`, `gfsk_sync`, `gfsk_modx` | the SX1280's FLRC (260 to 1300 kb/s, coding rates 1, 3/4, 1/2) and GFSK packets in software |

**Receiver figures** (M).

- The Eb/N0 for a bit error rate of 1e-3 is about 13 dB, for `gfsk_d2` and for the 4 samples per symbol path alike.
- That is about 2 dB above the ideal one symbol detector at h 0.5 and BT 0.5. The pulse's intersymbol interference costs it. A coherent or multi symbol detector would recover it (deferred).
- The preamble sets the timing and the carrier offset in about 10 symbols. The sync word refines the offset.
- `gfsk_sync` searches words of 8 to 64 bits with a tolerance. It queues matches across pushes. `gfsk_sync_take` drains them and `dropped` counts overflow.
- A word close to the alternating preamble or to a second slot can match at a wrong place. The framer verifies each candidate by header and CRC.
- On the ESP32-S3 the receiver (filter on the vector unit) took about 400 cycles per input sample in a burst, measured on the bench. The budget at 240 MHz is 120 per input sample at 2 MS/s and 60 at 4 MS/s, which 1.04 and 1.3 Mb/s need. The app gates it, see [flrc internals](../apps/flrc-internals.md#signal-gate).
- `gfsk_modx` keeps its phase error against the ideal below 0.004 rad over rates and indexes. It renders chunk invariantly.

The frame error rates and cycles of the FLRC receiver are in [flrc internals](../apps/flrc-internals.md#results).

Kconfig: `CONFIG_ZSDR_GFSK` selects the library, `CONFIG_ZSDR_SDRDSP` the generic DSP and `CONFIG_ZSDR_FLRC` the framers. `CONFIG_APP_UBERTOOTH_GFSK_REF` keeps the frozen reference in the Ubertooth image (default on). The tests are in [Testing: unit tests](../dev/testing-unit.md#gfsk-modem-and-flrc).

```{include} _gfsk/02-burst-edge-in-an-open-squelch.md
```

```{include} _gfsk/02a-results.md
```

```{include} _gfsk/03-ubertooth-modulator-replayed-symbols.md
```

```{include} _gfsk/04-bluetooth-le-from-channelizer-captures.md
```

```{include} _gfsk/05-micropython-burst-receiver.md
```

## Further reading

- **Use it:** [ubertooth](../../apps/ubertooth/README.rst): the modes, with the upstream host tools.
- **Go deeper:** [Demodulator studies](../apps/ubertooth-internals-demod.md): stages, simulator tables and the cycle budget.
- **Evidence:** [Demodulator bugs and bench logs](../apps/ubertooth-internals-bugs.md): the dated runs behind each result.
- **Look up:** [Hot loops](../dev/hot-loops.md): the cycle budgets of the S3's kernels.

<!-- nav-start -->
Previous: [IEEE 802.15.4](ieee802154.md) · Up: [Modulation and coding](index.md) · Next: [Burst gating and detection](burst-gating.md)
<!-- nav-end -->
