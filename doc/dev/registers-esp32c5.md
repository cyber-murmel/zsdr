# ESP32-C5 registers

<!-- nav-start -->
Previous: [ESP32-S31 registers](registers-esp32s31.md) · Up: [Reference](index.md) · Next: [ESP32 registers](registers-esp32.md)
<!-- nav-end -->

This page records what this project knows about the ESP32-C5 registers that `lib/zsdr` relies
on, or that a later feature could use, and that Espressif does not document. For each register it
gives where it is, its fields, what it does, the values seen, and how sure we are.

- The ESP32-S3 and ESP32-C6 have their own pages, [ESP32-S3 registers](registers-esp32s3.md) and
  [ESP32-C6 registers](registers-esp32c6.md); the ESP32-S31 is on [ESP32-S31 registers](registers-esp32s31.md).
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

```{include} _registers-esp32c5/01-register-map.md
```

```{include} _registers-esp32c5/02-how-to-read.md
```

## Register summary

```{include} _registers-esp32c5/03-register-summary.md
```

## Registers

```{include} _registers-esp32c5/10-dump-engine.md
```

```{include} _registers-esp32c5/11-modem-syscon-and-hp-system.md
```

```{include} _registers-esp32c5/12-front-end.md
```

```{include} _registers-esp32c5/13-front-end-2.md
```

```{include} _registers-esp32c5/14-agc-btbb-and-wifi-mac.md
```

```{include} _registers-esp32c5/15-analog-i2c.md
```

<!-- nav-start -->
Previous: [ESP32-S31 registers](registers-esp32s31.md) · Up: [Reference](index.md) · Next: [ESP32 registers](registers-esp32.md)
<!-- nav-end -->
