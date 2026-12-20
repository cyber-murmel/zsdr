<!-- svd:registers:Dump engine -->

### Dump engine

The Wi-Fi MAC's debug dump engine moves raw baseband words between the radio
and one 64 KiB SRAM bank (see "SRAM bank ownership"). Its page, 0x3ff73000, has no
name in the HAL. The blobs and `lib/zsdr/src/zsdr_priv.h` write 0x60033d90 and 0x60033dc4:
0x60000000 to 0x6003ffff is an alias of 0x3ff40000 to 0x3ff7ffff, so 0x60033d90 and
0x3ff73d90 are the same register. This page and the SVD use
the 0x3ff alias. Layout from upstream esp-sdr and the vendor's `adctrig()`; the ESP32 has
no loop-transmit side that is known (the register at 0x3ff73d98 is not documented).

#### Register DUMP_CTRL_REG (0x3ff73d90)

Receive side: run, trigger and count of a capture

| Bits | 31 | 30:28 | 27:20 | 19 | 18 | 17 | 16 | 15 | 14:0 |
|---|---|---|---|---|---|---|---|---|---|
| Field | DUMP_RUN | DUMP_TRIG_SEL | DUMP_SRC | DUMP_TRIGGER | DUMP_DONE | DUMP_CIRCULAR | DUMP_RATE_16M | DUMP_RATE_40M | DUMP_COUNT |

**DUMP_RUN** Enables the engine. (R/W)

**DUMP_TRIG_SEL** The vendor `adctrig()`'s trigger select. Software trigger (DUMP_TRIGGER) only when 0; the vendor pulses DUMP_TRIGGER only then. Other values: unknown. (R/W)

**DUMP_SRC** Source of the samples. 0 is the receive I/Q (upstream and zsdr leave it 0); what the other values select is unknown. (R/W)

**DUMP_TRIGGER** Write 1, then 0, to start a snapshot. (WO)

**DUMP_DONE** Reads 1 once DUMP_COUNT words are written. (RO)

**DUMP_CIRCULAR** Set when bit 0 of the `adctrig()` argument is non-zero; the same case skips the final count check. That the engine then runs as a ring, as on the S3, is speculative and untested. (R/W)

**DUMP_RATE_16M** Separate 16 MS/s path. `adctrig()` sets it unless bit 0 of its fourth argument is set. (R/W)

**DUMP_RATE_40M** 80 MS/s halved. Set by upstream and zsdr; the vendor's `adctrig()` never sets it. Neither rate bit means the full rate. (R/W)

**DUMP_COUNT** Number of words to write. (R/W)

With neither DUMP_RATE_16M nor DUMP_RATE_40M the engine captures at 80 MS/s (upstream, from
capture durations on an ESP32; not measured by this project).
Upstream's one-shot sequence: DUMP_CTRL_REG = 0, DUMP_CONFIG_REG, `DUMP_RUN | rate | count`, the
same with DUMP_TRIGGER, the same without, poll DUMP_DONE, DUMP_CTRL_REG = 0; upstream and zsdr
give up after 20 ms and write and compare the count as n.
The vendor's `adctrig()` differs. It never writes DUMP_CONFIG_REG (only `mac_init()` does) and never
writes 0 to the register: it clears bit 31, writes the control word without DUMP_RUN, sets DUMP_RUN,
pulses DUMP_TRIGGER, polls DUMP_DONE without a timeout, waits 10 ms, checks the written count against
n + 1 and clears only DUMP_RUN. On a count mismatch with the circular argument 0 it returns with
DUMP_RUN still set.

Evidence:

- *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`)
- *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`, `modules/lib/esp-sdr/docs/rx-controls.md`
- *working* `lib/zsdr/src/zsdr_priv.h` (DUMP_TIMEOUT_US)
- DUMP_RUN: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`: literal 0x80000000)
- DUMP_TRIG_SEL: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`)
- DUMP_SRC: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`); *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`
- DUMP_TRIGGER: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`: 0x80000, 0xfff7ffff); *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`
- DUMP_DONE: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`: literal 0x40000)
- DUMP_CIRCULAR: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`)
- DUMP_RATE_16M: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`); *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`
- DUMP_RATE_40M: *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`; *working* `lib/zsdr/src/zsdr_priv.h`
- DUMP_COUNT: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`); *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`

#### Register DUMP_WRITE_INDEX_REG (0x3ff73d94)

Words written by a capture

| Bits | 31:15 | 14:0 |
|---|---|---|
| Field | (unknown) | DUMP_COUNT |

**DUMP_COUNT** Words written so far. (RO)

The vendor reads bit 14 and bits 13:0 and compares them with n + 1. That it is the live write
index in circular mode, as on the S3, is speculative and untested.

Evidence:

- *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`)
- DUMP_COUNT: *decompile* ESP32 `librftest.a` `mac_common.o` (`adctrig()`)

#### Register DUMP_DAC_TRIG_REG (0x3ff73d98)

Unknown; no blob references it

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

The S3's transmit side sits at the first register's offset plus 8, which is this address.
That is the only reason to list it; nothing is known about it.

Evidence:

- *speculative* from the S3 layout

#### Register DUMP_CONFIG_REG (0x3ff73dc4)

Lane selectors: the sources packed into a dump word

| Bits | 31:24 | 23:16 | 15:8 | 7:0 |
|---|---|---|---|---|
| Field | DUMP_LANE3 | DUMP_LANE2 | DUMP_LANE1 | DUMP_LANE0 |
| Init | 0x3 | 0x2 | 0x1 | 0x0 |

**DUMP_LANE3** Selector of the lane in byte 3. Meaning of the values: unknown. (R/W)

**DUMP_LANE2** Selector of the lane in byte 2. Meaning of the values: unknown. (R/W)

**DUMP_LANE1** Selector of the lane in byte 1. Meaning of the values: unknown. (R/W)

**DUMP_LANE0** Selector of the lane in byte 0. Meaning of the values: unknown. (R/W)

Four 8-bit selectors. The vendor's `mac_init()` writes 0x03020100; upstream and zsdr write it too,
upstream saving the register and restoring it around each capture.

Evidence:

- *decompile* ESP32 `librftest.a` `mac_common.o` (`mac_init()`)
- *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`; *working* `lib/zsdr/src/zsdr_priv.h` (DUMP_CONFIG_IQ)
- DUMP_LANE3: *decompile* ESP32 `librftest.a` `mac_common.o` (`mac_init()`)
- DUMP_LANE2: *decompile* ESP32 `librftest.a` `mac_common.o` (`mac_init()`)
- DUMP_LANE1: *decompile* ESP32 `librftest.a` `mac_common.o` (`mac_init()`)
- DUMP_LANE0: *decompile* ESP32 `librftest.a` `mac_common.o` (`mac_init()`)

<!-- svd:end -->

<!-- svd:registers:SRAM bank ownership -->

### SRAM bank ownership

The dump engine writes the 64 KiB at 0x3ffe8000 (SRAM1, also at 0x400a8000 as instructions) once
the field below hands them over. The capture buffer of the vendor, upstream and zsdr is that
bank; nothing else may live there while the engine owns it.

#### Register DPORT_IRAM_DRAM_AHB_SEL_REG (0x3ff000a8)

Hands SRAM1 to the dump engine

| Bits | 31:7 | 6:5 | 4:0 |
|---|---|---|---|
| Field | (unknown) | DPORT_MAC_DUMP_MODE | (documented) |

**DPORT_MAC_DUMP_MODE** How much of SRAM1 the MAC owns: mode 3 gives the engine the whole 64 KiB; mode 2 only 32 KiB, which half is unknown; 0 and 1 are unknown. Not one-hot. (R/W)

Espressif documents bits 4:0 (the MASK_* fields); the field below is the undocumented one.
The vendor's `mac_init()` sets mode 2. Upstream and zsdr set mode 3 for a capture and
restore the old value afterwards (upstream after a 10 us delay).

Evidence:

- *decompile* ESP32 `librftest.a` `mac_common.o` (`mac_init()`: clears 0x60, sets 0x40)
- *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`; *working* `lib/zsdr/src/zsdr_priv.h` (DUMP_USAGE_MODE)
- DPORT_MAC_DUMP_MODE: *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`; *working* `lib/zsdr/src/zsdr_priv.h`; *decompile* ESP32 `librftest.a` `mac_common.o` (`mac_init()`)

<!-- svd:end -->
