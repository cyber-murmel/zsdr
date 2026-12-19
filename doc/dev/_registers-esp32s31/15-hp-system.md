
<!-- svd:registers:HP system: dump groups and diag probe -->

### HP system: dump groups and diag probe

Registers the HAL documents (`hp_system_reg.h`); this page adds the behavior the HAL does not
give. The TCM's upper part is four groups of 128 KiB (0x20000 bytes each), at 0x2F000000 + 0x20000 n
(group 3 at 0x2F060000 holds ROM data, group 2 at 0x2F040000 and group 1 at 0x2F020000 are the
spare ones).
Evidence: *working* `lib/zsdr/src/zsdr_priv.h`:272-283

#### Register HP_SYSTEM_CLK_EN_REG (0x20586004)

HP system clock enable

| Bits | 31:1 | 0 |
|---|---|---|
| Field | (documented) | HP_SYSTEM_REG_CLK_EN |

**HP_SYSTEM_REG_CLK_EN** Set by the diag start. (R/W)

`zsdr_s31_diag_start()` sets bit 0. It reads 1 in both states (2026-12-19) and an identity
rewrite mid-stream changed nothing.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:534
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register HP_SYSTEM_MODEM_DIAG_EN_REG (0x20586028)

Modem diag bus enable

| Bits | 31:0 |
|---|---|
| Field | HP_SYSTEM_REG_MODEM_DIAG_EN |

**HP_SYSTEM_REG_MODEM_DIAG_EN** All set to run the diag bus. (R/W)

The diag start writes 0xffffffff, the stop 0. The dump of 2026-12-19 reads 0 stopped and
0xffffffff streaming. A write of ~0 mid-stream did not re-arm the 136 TU freeze (an earlier JTAG read
had it at 0 while streaming: the same session's JTAG writes had disturbed the engine, so that
value is unreliable).

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:540, `lib/zsdr/src/zsdr_s31.c`:556
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register HP_SYSTEM_TCM_RAM_PWR_CTRL0_REG (0x2058603c)

TCM clock force

| Bits | 31:1 | 0 |
|---|---|---|
| Field | (documented) | HP_SYSTEM_REG_HP_SYSTEM_TCM_CLK_FORCE_ON |

**HP_SYSTEM_REG_HP_SYSTEM_TCM_CLK_FORCE_ON** Set by `dump_regs()`. (R/W)

`dump_regs()` sets bit 0 with the dump's clock gates. Reads 1 in both states.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:421
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register HP_SYSTEM_PROBEA_CTRL_REG (0x20586050)

Probe A control

| Bits | 31:29 | 28 | 27:0 |
|---|---|---|---|
| Field | (unknown) | HP_SYSTEM_REG_PROBE_GLOBAL_EN | (documented) |

**HP_SYSTEM_REG_PROBE_GLOBAL_EN** Set by the diag start. (R/W)

The diag start sets bit 28 (global probe enable). Reads 0x10000000 in both states.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:535
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG (0x20586114)

Hands TCM groups to the dump engine

| Bits | 31:24 | 23:16 | 15:8 | 7:0 |
|---|---|---|---|---|
| Field | HP_SYSTEM_GROUP3 | HP_SYSTEM_GROUP2 | HP_SYSTEM_GROUP1 | (documented) |

**HP_SYSTEM_GROUP3** The upper group, 0x2F060000: the engine's for a burst. Holds ROM data. (R/W)

**HP_SYSTEM_GROUP2** 0x2F040000: the DAC reader's, and the diag ring's with a half duplex layout. (R/W)

**HP_SYSTEM_GROUP1** 0x2F020000: the receive mode data of the half duplex layout; the second DAC group. (R/W)

The HAL's one 32-bit field is split into a byte per 128 KiB group; each bit of a byte frees
word-interleaved banks (word i with i mod 8 = k) over the group. 0xff000000 hands the upper
group (3) to the dump engine, 0x00ff0000 group 2, 0x0000ff00 group 1. While the engine owns a
group the CPUs cannot reach it. Group 3 holds the ROM data (PHY table 0x2F07F944, cache
writeback 0x2F07FFBC): owning it crashes flash and PHY calls, so with it owned the code runs
from IRAM, interrupts off and the other core parked. Writing 0x0000ff00 during play moves the
DAC reader from group 2 to group 1 at once (the ownership store takes 34 to 39 cycles, clearing a bit 63 and giving it back 64), the index counts gaplessly.
Group 0's byte (7:0) is not used. Reads 0 in both states (the library takes the group for a
setup or a burst and gives it back).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:272-283, `lib/zsdr/src/zsdr_s31.c`:441-466, `lib/zsdr/src/zsdr_s31.c`:554-558
- *measured* [TXS board findings](../txs-board-findings.md) (cycle counts)
- *measured* bench 2026-11-25, [S31 findings](../txs-board-findings.md#measured-2026-11-25-the-dump-engine-and-its-groups)

<!-- svd:end -->
