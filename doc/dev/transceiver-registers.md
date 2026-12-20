# Transceiver registers

<!-- nav-start -->
Previous: [Flash layout](flash-layout.md) · Up: [Reference](index.md) · Next: [Transmit registers](transmit-registers.md)
<!-- nav-end -->

This page holds the register addresses behind the [Transceiver](../radio/transceiver.md) guide, per chip, for the ESP32-C5, ESP32-S31 and ESP32 too. A dash means no register is known. Fields: [ESP32-S3](registers-esp32s3.md), [ESP32-C6](registers-esp32c6.md), [ESP32-S31](registers-esp32s31.md), [ESP32-C5](registers-esp32c5.md), [ESP32](registers-esp32.md); blocks: [Analog I2C](analog-i2c.md); calls: [Vendor PHY](vendor-phy.md).

## Front-end control

| Register | ESP32-S3 | ESP32-C6 | ESP32-C5 | ESP32-S31 | ESP32 |
|---|---|---|---|---|---|
| FE_TX_CTRL_REG (force transmit on, transmit gain index) | 0x60006000 | - | - | - | - |
| FE_FORCE_REG (RX and TX force pairs, clocks) | - | 0x600a0910 | 0x600a0890 | - | 0x3ff460a0 |

## AGC registers

| Register | ESP32-S3 | ESP32-C6 | ESP32-C5 | ESP32-S31 | ESP32 |
|---|---|---|---|---|---|
| AGC_FORCE_REG | 0x6001c02c | 0x600a702c | 0x600a702c | 0x2010702c | 0x3ff5c02c |
| Forced through | librftest `force_rx_gain()` | librftest `force_rx_gain()` | librftest `force_rx_gain()` | PHY `phy_force_rx_gain()` | direct write, no librftest |
| AGC_INIT_REG | - | - | - | 0x20107094 | - |
| AGC_THRESH_REG | - | - | - | 0x2010713c | - |

## Digital edge registers

| Register | ESP32-S3 | ESP32-C6 | ESP32-C5 | ESP32 |
|---|---|---|---|---|
| DUMP_CTRL_REG | 0x60033d5c | 0x600a9004 | 0x600a9004 | 0x3ff73d90 |
| DUMP_WRITE_INDEX_REG | 0x60033d60 | - | DUMP_MODE_REG 0x600a9008, bits 15:0 | 0x3ff73d94 |
| DUMP_CONFIG_REG | 0x60033d90 | - | 0x600a9018 | 0x3ff73dc4 |
| SENSITIVE_INTERNAL_SRAM_USAGE_3_REG | 0x600c101c | - | - | - |
| FE_IQE_CTRL0_REG, FE_IQE_CTRL1_REG | - | 0x600a0470, 0x600a0474 | 0x600a044c, 0x600a0450 | 0x3ff46060, 0x3ff4607c (FE_R60_REG, FE_IQ_EST_REG) |
| HP_SYSTEM_SRAM_USAGE_CONF_REG | - | 0x60095004 | 0x60095004 | - |
| DPORT_IRAM_DRAM_AHB_SEL_REG | - | - | - | 0x3ff000a8 |

## Local oscillator registers

| Register | ESP32-S3 | ESP32-C6 |
|---|---|---|
| I2C_ANA_MST_HOP_CTRL_REG (the hop engine's table loader) | 0x6000e0c4 | - |

The RF PLL, sigma-delta and divider registers sit behind the analog I2C bus. Their block numbers and fields are in the [guide's LO block](../radio/transceiver.md#local-oscillator) and on [Analog I2C](analog-i2c.md#block-map).

## Transmit source registers

| Register | ESP32-S3 | ESP32-C6 | ESP32-C5 | ESP32-S31 |
|---|---|---|---|---|
| DUMP_DAC_TRIG_REG (plays an SRAM bank) | 0x60033d64 | 0x600a900c | 0x600a900c | 0x2010900c |
| SENSITIVE_INTERNAL_SRAM_USAGE_3_REG (the bank the DAC reads) | 0x600c101c | - | - | - |
| FE_TONE0_REG, FE_TONE1_REG (vendor CW tone) | - | 0x600a0420, 0x600a0424 | 0x600a041c, 0x600a0420 | - |
| FE_DAC_SRC_REG | - | 0x600a0414 | 0x600a040c | - |
| TX DC value (CPU-paced DAC input) | - | FE_TXDC_REG 0x600a0444 | 0x600a0c08 | 0x20100c08 |
| DAC scale | - | - | 0x600a0c04 | - |
| FE_PWR_INDEX_REG (transmit power index) | - | 0x600a0410 | 0x600a0408 | - |

The ESP32's vendor tone generators are FE_TONE1_REG to FE_TONE3_REG at 0x3ff460b8, 0x3ff460bc and 0x3ff460c4
([ESP32 registers](registers-esp32.md)). No DAC trigger is known there.

The S3's FE_TX_CTRL_REG also holds the transmit gain index and the base index, see [Front-end control](#front-end-control).

## ESP32-C6 receive rate sources

The C6 receives at 80 MS/s, or at 40 MS/s in the gapless ring only.

- The C6 register page says DUMP_CTRL_REG has no rate field, unlike the S3's. The rate list in `include/zsdr/zsdr.h` gives 80 MS/s for snapshots, and snapshots stay at 80 MS/s (`lib/zsdr/src/zsdr_rx.c`).
- The comment on `DUMP_CTRL_40MSPS` in `lib/zsdr/src/zsdr_priv.h` says the S3's rate bit 15 works on the C6 too. The ring index advanced 2003 samples in 8000 CPU cycles against 4005 without it (bench 2026-10-27), and bit 16 gave 1335 (26.7 MS/s).
- The gapless ring's half rate (`ZSDR_GAPLESS_F_HALF`) uses bit 15 (`lib/zsdr/src/zsdr_gapless.c`). The register page lacks the field.

On the S3 the diagram abbreviates the bank field as `MAC_DUMP_USAGE`. The register page names it SENSITIVE_INTERNAL_SRAM_MAC_DUMP_USAGE.

## Per-chip differences

Where the five diagrams differ:

| Chip | LO divider | VCO window check | Receive low-pass codes |
|---|---|---|---|
| ESP32-S3 | CKGEN_R0 0x65:0[4] | RFPLL_R12 0x62:12[3:2] | 0x67:4, 0x67:5 |
| ESP32-C6 | RFPLL_R16 0x62:16[3] | RFPLL_R12 0x62:12[3:2] | 0x67:4, 0x67:5 |
| ESP32-C5 | none | none; measured lock windows give `-ERANGE` outside 2150 to 2716 and 4734 to 5900 MHz | 0x67:6, 0x67:7 |
| ESP32-S31 | none | 0x62:12[3:2]; lock window recovery below 2400 MHz; the flag gives the tuning `-ERANGE` | 0x67:4, 0x67:5 |
| ESP32 | 0x65:0[4] | none: the PLL status is not mapped | 0x67:1, 0x67:2, seven bits |

- The C5 tunes 2.4 and 5 GHz ([Tuning](../radio/tuning.md)). Its registers are on the [ESP32-C5 register page](registers-esp32c5.md), see also [Chip notes](chips.md).
- The S31 recovers the lock window as described in [Tuning](../radio/tuning.md#esp32-s31). It has a tone generator for transmit.
- The ESP32's ROM `rom_set_rf_freq_offset()` takes the offset in 1/1024 MHz. Its capacitor hold, 0x62:0[7], is released after `set_chanfreq()` so the PLL relocks at the offset frequency.

## ESP32-S31 receiver enable

`0x20104ddc` bit 4 (`MAC_RX_EN` in `lib/zsdr/src/zsdr_s31.c`) turns the receiver on. The vendor's `mac_init()` sets it, and the last thing it writes, `0x20104c5c`, takes the signal away again. The guide has the symptom and the fix: [ESP32-S31 receiver enable](../radio/transceiver.md#esp32-s31-receiver-enable).

## Taught in

- [Transceiver](../radio/transceiver.md): the signal path these registers belong to.
- [Tuning](../radio/tuning.md): the LO registers at work.

<!-- nav-start -->
Previous: [Flash layout](flash-layout.md) · Up: [Reference](index.md) · Next: [Transmit registers](transmit-registers.md)
<!-- nav-end -->
