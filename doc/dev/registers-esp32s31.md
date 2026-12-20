# ESP32-S31 registers

<!-- nav-start -->
Previous: [ESP32-C6 registers](registers-esp32c6.md) · Up: [Reference](index.md) · Next: [ESP32-C5 registers](registers-esp32c5.md)
<!-- nav-end -->

This page records what this project knows about the ESP32-S31 registers that `lib/zsdr` relies
on, or that a later feature could use, and that Espressif does not document. For each register it
gives where it is, its fields, what it does, the values seen, and how sure we are.

- The ESP32-S3 and ESP32-C6 have their own pages, [ESP32-S3 registers](registers-esp32s3.md) and
  [ESP32-C6 registers](registers-esp32c6.md).
- What the registers do in the radio's chain is taught in [Transceiver](../radio/transceiver.md)
  (the blocks and the vendor PHY functions) and [Samples in and out](../samples/index.md) (the
  sample word formats and the memory group ownership); the transmit side's measurements are in
  [Transmit registers](transmit-registers.md).
- How the library copes with the chips' quirks is in those guides and in
  [Chip notes](chips.md).

## Register map

One row per register, in the order of the [Register summary](#register-summary): its name, then
its bits from 31 on the left to 0 on the right. `?` marks unknown bits, `doc` bits the HAL
documents, and a field name cut to fit ends in `~`; each register's table under
[Registers](#registers) has the bits and full names.

```{include} _registers-esp32s31/01-register-map.md
```

```{include} _registers-esp32s31/02-how-to-read.md
```

## Register summary

```{include} _registers-esp32s31/03-register-summary.md
```

## Registers

```{include} _registers-esp32s31/10-dump-engine.md
```

```{include} _registers-esp32s31/11-agc-and-transmit.md
```

```{include} _registers-esp32s31/12-diag-bus.md
```

```{include} _registers-esp32s31/13-wifi-mac.md
```

```{include} _registers-esp32s31/14-modem-syscon.md
```

```{include} _registers-esp32s31/15-hp-system.md
```

<!-- nav-start -->
Previous: [ESP32-C6 registers](registers-esp32c6.md) · Up: [Reference](index.md) · Next: [ESP32-C5 registers](registers-esp32c5.md)
<!-- nav-end -->
