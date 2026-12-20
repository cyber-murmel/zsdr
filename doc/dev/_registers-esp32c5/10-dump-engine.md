<!-- svd:registers:Dump engine -->

### Dump engine

The Wi-Fi MAC's debug dump engine of the ESP32-C5 moves raw baseband words between the radio and the SRAM groups (see "HP system: dump memory ownership"). Its page, 0x600a9000, is the C6's 0x600a9000 with the lane word moved to 0x18; Espressif's HAL documents none of it. The library's `zsdr_dump_arm()` sets the engine up for a burst: the clock enables, the memory ownership, the lane word and the source, then RUN and TRIGGER. The vendor `adctrig()` in the stock `librftest.a` does the same for its test modes, with the source numbers listed at DUMP_MODE_REG.
The samples land at 0x40830000 with SRAM_USAGE = 2 and MAC_DUMP_ALLOC set (`DUMP_BANK0_ADDR`, 128 KiB banks); the CPU cannot read that block meanwhile (`doc/dev/sample-memory.md`).
Not catalogued: 0x600a901c, whose zeroing in the ablation left the I/Q unchanged (meaning unknown); the diag selectors 0x600a9404 and 0x600a9408, which read 0 on the working path (measured, `doc/samples/rings-c5-diag.md`) and which no decompiled blob names.
Evidence: *working* `lib/zsdr/src/zsdr_priv.h`:149-180; *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`

#### Register DUMP_CTRL_REG (0x600a9004)

Run, trigger, done and count of a capture or of the diag ring

| Bits | 31 | 30:20 | 19 | 18 | 17 | 16:0 |
|---|---|---|---|---|---|---|
| Field | DUMP_RUN | (unknown) | DUMP_TRIGGER | DUMP_DONE | DUMP_B17 | DUMP_COUNT |

**DUMP_RUN** Enables the engine; the library sets it with the start. On the diag bus the I/Q stays with RUN cleared after the start (measured, `doc/dev/ring-measurements.md`). (R/W)

**DUMP_TRIGGER** Starts a burst when pulsed 1 then 0 after RUN is set. The vendor calls it a software start, used in its mode 0 only. (R/W)

**DUMP_DONE** Reads 1 when COUNT words have been written; the library polls it (DUMP_TIMEOUT_US, 20 ms). The library also writes it with the count before a start, to clear the state. (R/W)

**DUMP_B17** (unknown). The vendor `adctrig()` clears it twice before a dump and sets it only for its mode 6, whose source is 4 (a comment in the decompile says "set for DUMP_SRC_TX6"). The library never sets it and the diag ring free-runs without it, so it is not the C6's circular bit here. (R/W)

**DUMP_COUNT** Number of words to write. The diag ring writes 0x1ffff and never finishes (the engine keeps running); a burst of 65535 or fewer words ends with DONE. (R/W)

Written whole by the library. COUNT is the number of words the engine writes: the library writes its sample count as it is, the vendor `adctrig()` writes the count plus one. A count above 65535 never reaches DONE (the diag ring uses 0x1ffff for that, see MODE). Bit 17 is not set by the library; the vendor sets it for one source only (see B17).
The page repeats every 0x20 bytes (0x600a9000, 0x600a9020, and so on read and write the same registers).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:149-153; `lib/zsdr/src/zsdr_rx.c` `capture_locked()`
- `lib/zsdr/src/zsdr_diag.c` (`DUMP_ENDLESS`, the diag ring's start sequence)
- *decompile* C5 `librftest.a` `mac_common.o` `adctrig()` (control word `adc_dump_ctrl_reg_t`)
- *measured* bench 2026-10-15, memory note `c5-tx-replay.md` (not in the repository) (the alias)
- DUMP_RUN: *working* `lib/zsdr/src/zsdr_priv.h`:150; `lib/zsdr/src/zsdr_diag.c`
- DUMP_RUN: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()` (`en`)
- DUMP_TRIGGER: *working* `lib/zsdr/src/zsdr_priv.h`:151
- DUMP_TRIGGER: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()` (`start`)
- DUMP_DONE: *working* `lib/zsdr/src/zsdr_priv.h`:152; `lib/zsdr/src/zsdr_rx.c` `capture_locked()`
- DUMP_DONE: `lib/zsdr/src/zsdr_diag.c`
- DUMP_B17: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- DUMP_COUNT: *working* `lib/zsdr/src/zsdr_priv.h`:153; `lib/zsdr/src/zsdr_diag.c` (`DUMP_ENDLESS`)
- DUMP_COUNT: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()` (`len`, written plus one)

#### Register DUMP_MODE_REG (0x600a9008)

Write index, source and rate

| Bits | 31:24 | 23:21 | 20:17 | 16 | 15:0 |
|---|---|---|---|---|---|
| Field | (unknown) | DUMP_RATE | DUMP_SOURCE | (unknown) | DUMP_INDEX |

**DUMP_RATE** Sample rate index 0 to 5 as the table above. The diag ring clears it (index 0) and the rate stays 80 MS/s there. (R/W)

**DUMP_SOURCE** Selects the words the engine packs. 15 is the raw I/Q the library uses: with the DUMP_CONFIG_REG lane word of the same, the I/Q lanes of DUMP_CONFIG_REG carry data. On the diag bus the I/Q also stays with source 0 or 3 (measured, `doc/dev/ring-measurements.md`). Other values: see above. (R/W)

**DUMP_INDEX** Write index in words, counting while the engine runs. (RO)

The write index in bits 15:0 counts words while the engine runs; the library does not read it on the C5 (`lib/zsdr/src/zsdr_gapless.c` is C6 only). The library writes the source (15, the raw I/Q) and the rate; the vendor decompile says "bits 17..20 source, 21..23 shift, 0..15 count" (the index is 16 bits wide, `ADC_DUMP_CNT_W`).
Rate codes the library writes (`enum zsdr_rate` in `include/zsdr/zsdr.h`, the enum values are the field values) and the time of 16380 samples measured on one C5-Zero (`doc/samples/snapshots.md`): 0 = 80 MS/s, 208 us; 1 = 40 MS/s, 412 us; 2 = 20 MS/s, 822 us; 3 = 10 MS/s, 1640 us; 4 = 8 MS/s, 2050 us; 5 = 4 MS/s, 4098 us.
Source codes the vendor `adctrig()` writes, by its test mode (the signals are not determined here, except 15 and 5, which the page measures and the vendor names): mode 0 writes 15 (all four bits, with the software start); modes 1 and 3 write 1; mode 2 writes 0; mode 4 writes 2; mode 5 writes 3; mode 6 writes 4; mode 7 (the MAC dump, with WIFIMAC_DUMP_TRIG_REG) writes 5; mode 12 (the BLE receiver, with BTBB_RB4_REG bit 0 set) writes 9; mode 11 writes 11.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:154-157; `lib/zsdr/src/zsdr_rx.c` `capture_locked()`; `include/zsdr/zsdr.h` (`enum zsdr_rate`)
- *measured* C5-Zero, `doc/samples/snapshots.md` (16380 samples)
- *decompile* C5 `librftest.a` `mac_common.o` `adctrig()` (`DUMP_MODE` comment, the source per mode)
- *decompile* `ADC_DUMP_CNT_W`; *measured* 2026-10-15 (memory note `c5-tx-replay.md`, not in the repository)
- DUMP_RATE: *working* `lib/zsdr/src/zsdr_priv.h`:156
- DUMP_SOURCE: *working* `lib/zsdr/src/zsdr_priv.h`:155-157; *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- DUMP_INDEX: *working* `lib/zsdr/src/zsdr_priv.h`:154

#### Register DUMP_DAC_TRIG_REG (0x600a900c)

Start, repeat and count of the DAC reader

| Bits | 31 | 30:28 | 27:20 | 19 | 18 | 17 | 16:14 | 13:0 |
|---|---|---|---|---|---|---|---|---|
| Field | DUMP_RUN | (unknown) | DUMP_REPEAT | DUMP_LOOP | DUMP_DONE | DUMP_HALF | (unknown) | DUMP_COUNT |

**DUMP_RUN** Starts the reader. (R/W)

**DUMP_REPEAT** Number of passes; with LOOP set, 0 plays until RUN clears. (R/W)

**DUMP_LOOP** Play the passes back to back with no pause. (R/W)

**DUMP_DONE** Reader finished. (R/W)

**DUMP_HALF** Play at 40 MS/s; clear is 80 MS/s. (R/W)

**DUMP_COUNT** Number of words to play. (R/W)

The reader plays words from the dump memory into the DAC, one word per sample. The 80 MS/s rate is the default and bit 17 halves it to 40 MS/s. With LOOP and REPEAT the output is gapless; restarting from the CPU after DONE leaves a hole of 35 to 37 samples. No vendor code writes this register: the layout is the library's (the C6 has bit 15 for the half rate).
The level is the sample amplitude times FE_DAC_SCALE_REG (the PHY leaves 0xff, `phy_dac_scale_set(1)` from `phy_fe_reg_init()`; `zsdr_replay` uses 15 unless told otherwise). A change of the power index is a no-op on loop transmit and on TX DC (see FE_TXDC_REG).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:219-225
- *measured* bench 2026-10-15, memory note `c5-tx-replay.md` (not in the repository)
- DUMP_RUN: *working* `lib/zsdr/src/zsdr_priv.h`:220
- DUMP_REPEAT: *working* `lib/zsdr/src/zsdr_priv.h`:221
- DUMP_LOOP: *working* `lib/zsdr/src/zsdr_priv.h`:222
- DUMP_LOOP: *measured* bench 2026-10-15, memory note `c5-tx-replay.md` (not in the repository)
- DUMP_DONE: *working* `lib/zsdr/src/zsdr_priv.h`:223
- DUMP_HALF: *working* `lib/zsdr/src/zsdr_priv.h`:224
- DUMP_HALF: *measured* bench 2026-10-15, memory note `c5-tx-replay.md` (not in the repository)
- DUMP_COUNT: *working* `lib/zsdr/src/zsdr_priv.h`:225

#### Register DUMP_CONFIG_REG (0x600a9018)

Diag lane select

| Bits | 31:25 | 24 | 23:18 | 17:12 | 11:6 | 5:0 |
|---|---|---|---|---|---|---|
| Field | (unknown) | DUMP_EN | DUMP_LANE3 | DUMP_LANE2 | DUMP_LANE1 | DUMP_LANE0 |

**DUMP_EN** Lane enable. Setting it is necessary for I/Q on the bus. (R/W)

**DUMP_LANE3** Lane D. 27 for I/Q. (R/W)

**DUMP_LANE2** Lane C. 26 for I/Q. (R/W)

**DUMP_LANE1** Lane B. 25 for I/Q. (R/W)

**DUMP_LANE0** Lane A. 24 for I/Q. (R/W)

Four 6-bit lane numbers and an enable bit pick which internal lines go to the dump engine and to the diag bus. The I/Q setting is lanes 24, 25, 26, 27 in LANE0 to LANE3 with bit 24 set (`DUMP_CONFIG_IQ`); the vendor writes the same for its mode 0 (D = 27, C = 26, B = 25, A = 24 in its names), 23, 22, 21, 20 for its mode 11 and 11, 8, 21, 20 for the BLE receiver (D, C, B, A), always with bit 24 set afterwards.
Measured on the C5-Zero (`doc/samples/rings-c5-diag.md`): with bit 24 clear, or other lane numbers, the diag bus carries no I/Q. With this word the diag bus' MODEM_DIAG[9:0] is the Q sample and [19:10] the I sample. Whether the lane order matters beyond that was not tried.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:158-160; `lib/zsdr/src/zsdr_rx.c` `zsdr_dump_arm()`
- *measured* `doc/samples/rings-c5-diag.md`, `doc/dev/ring-measurements.md` (C5 diagnostic-bus ring)
- *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- DUMP_EN: *measured* `doc/dev/ring-measurements.md`
- DUMP_EN: *working* `lib/zsdr/src/zsdr_priv.h`:160
- DUMP_LANE3: *working* `lib/zsdr/src/zsdr_priv.h`:160
- DUMP_LANE2: *working* `lib/zsdr/src/zsdr_priv.h`:160
- DUMP_LANE1: *working* `lib/zsdr/src/zsdr_priv.h`:160
- DUMP_LANE0: *working* `lib/zsdr/src/zsdr_priv.h`:160

<!-- svd:end -->

<!-- svd:registers:Dump clock enable -->

### Dump clock enable

One bit of the front end's clock enable, set before a dump. Values from the vendor `adctrig()` and the library; the bit's meaning beyond its use is unknown.
Evidence: *working* `lib/zsdr/src/zsdr_priv.h`:162-164; *decompile* C5 `librftest.a` `mac_common.o` `adctrig()` (`BB_0800_REG`, "bit 2 set before a dump")

#### Register DUMP_CLK_EN_REG (0x600a0800)

Enables the dump's clock

| Bits | 31:3 | 2 | 1:0 |
|---|---|---|---|
| Field | (unknown) | DUMP_CLK_EN | (unknown) |

**DUMP_CLK_EN** Set by the library and by the vendor before a dump. (R/W)

`zsdr_dump_arm()` sets bit 2 and `adctrig()` does too; neither clears it afterwards (the library's disarm path leaves it set). Measured on the C5-Zero: on the diag bus the I/Q stays with this bit cleared (`doc/dev/ring-measurements.md`), so it is not needed there; whether a burst into the SRAM needs it is not measured. The library calls this register DUMP_CLK_EN_REG.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:163-164; `lib/zsdr/src/zsdr_rx.c` `zsdr_dump_arm()`
- *measured* `doc/dev/ring-measurements.md` (C5 diagnostic-bus ring)
- *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- DUMP_CLK_EN: *working* `lib/zsdr/src/zsdr_priv.h`:164

<!-- svd:end -->

