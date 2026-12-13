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

The modem lives in `lib/gfsk`, with its API in `include/zsdr/`. It has two paths that share a few files.

**Frozen 1 Msym/s path.** The Ubertooth app uses it.

- C sources: `gfsk_demod.c`, `gfsk_mod.c`, `gfsk_ref.c`.
- S3 kernels: `gfsk_pie.S`, `gfsk_slice.S`, `gfsk_groups.S`.
- Headers: `gfsk_demod.h`, `gfsk_mod.h`, `gfsk_ref.h`.
- The symbol type is in `gfsk_sym.h`.
- It is bit-exact: the demodulator emits the same symbols as the reference `gfsk_ref`, which the unit tests and `ubt rx bench` check.
- The app compiles it into its own target through `lib/gfsk/sources.cmake`, so the objects keep their names and placement. The lists are `GFSK_SOURCES`, `GFSK_ASM` and `GFSK_REF_SOURCES`.

**Generalised path, opt-in.** The FLRC and SX1280 GFSK framers of `lib/flrc` use it (`flrc_phy.h`). It changes nothing in the frozen path.

- `gfsk_rate` (`gfsk_rate.c`, `gfsk_rate.h`): the rate front end. It turns planar int16 I/Q at the capture rate into the 4 samples per symbol int8 stream of the frozen demodulator, at 125 kb/s to 2.6 Mb/s.
- `gfsk_d2` (`gfsk_d2.c`, `gfsk_d2.h`): the alternative receiver at 2 samples per symbol, with its own trigger, timing and carrier offset tracking.
- `gfsk_sync` (`gfsk_sync.c`, `gfsk_sync.h`): the search for sync words of 8 to 64 bits in up to three slots.
- `gfsk_modx` (`gfsk_modx.c`, `gfsk_modx.h`): the modulator for any bit rate and a modulation index up to 4. Its Gaussian BT is off or 0.5 and above; the FLRC transmitter offers off, 0.5 and 1.0.
- The receive sources are `GFSK_RATE_SOURCES` in `sources.cmake`, the modulator's `GFSK_MODX_SOURCES`.
- The filters come from `sdr_taps_init()`. It lives in `sdrdsp.h`, the generic DSP of `lib/sdrdsp` that moved out of `lib/lora`.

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
