# ESP32 registers

<!-- nav-start -->
Previous: [ESP32-C5 registers](registers-esp32c5.md) · Up: [Reference](index.md) · Next: [Tuning bench](tuning-measurements.md)
<!-- nav-end -->

This page records what this project knows about the original ESP32's registers that `lib/zsdr`
relies on, or that a later feature could use, and that Espressif does not document, or documents
without the behavior that matters. For each register it gives where it is, its fields, what it
does, the values seen, and how sure we are.

- The ESP32-S3 has its own page, [ESP32-S3 registers](registers-esp32s3.md), with the conventions
  this page follows.
- What the registers do in the radio's chain is taught in [Transceiver](../radio/transceiver.md)
  (the blocks, the analog I2C access and the vendor PHY functions), [Tuning](../radio/tuning.md)
  and [Samples in and out](../samples/index.md) (the sample word formats and the SRAM bank
  ownership).
- The sample word is 10-bit I in bits 19:10 and Q in bits 9:0 (upstream's packing of the ESP32
  dump; measured on the S3, assumed here).

## Register map

One row per register, in the order of the [Register summary](#register-summary): its name, then
its bits from 31 on the left to 0 on the right. The analog I2C blocks' 8-bit registers sit
right-aligned. `?` marks unknown bits, `doc` bits Espressif documents, and a field name cut to fit
ends in `~`; each register's table under [Registers](#registers) has the bits and full names.

```{include} _registers-esp32/01-register-map.md
```

```{include} _registers-esp32/02-how-to-read.md
```

## Register summary

```{include} _registers-esp32/03-register-summary.md
```

## Registers

```{include} _registers-esp32/10-dump-engine.md
```

```{include} _registers-esp32/11-front-end.md
```

```{include} _registers-esp32/12-front-end-2.md
```

```{include} _registers-esp32/13-analog-i2c-master.md
```

```{include} _registers-esp32/14-analog-i2c-blocks.md
```

```{include} _registers-esp32/20-open-items.md
```

<!-- nav-start -->
Previous: [ESP32-C5 registers](registers-esp32c5.md) · Up: [Reference](index.md) · Next: [Tuning bench](tuning-measurements.md)
<!-- nav-end -->
