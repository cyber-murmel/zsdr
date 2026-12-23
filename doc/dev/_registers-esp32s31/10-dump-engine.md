<!-- svd:registers:Dump engine -->

### Dump engine

The Wi-Fi MAC's debug dump engine of the ESP32-S31 moves raw baseband words between the radio
and the TCM's 128 KiB groups (see "HP system: dump groups and diag probe"). Its page,
0x20109000, is DR_REG_MODEM_DATADUMP_BASE in the HAL's `reg_base.h` (line 18), which documents no register of it. The control bits are the C5's (the C5's dump engine sits at
0x600a9000, the S31's modem block 0x20100000 mirrors the C5's 0x600a0000), the layout
follows the library's use and upstream esp-sdr's `targets/esp32s31`, which ``lib/zsdr/src/zsdr_s31.c`` ports. There is
no done flag for a burst: the write index counts in DUMP_MODE_REG. The engine runs in its
circular mode even for a burst, its finite mode writes at TCM offset 0, over the image.

**Reading while the stream runs.** JTAG reads of this block are safe, JTAG reads of the modem
registers while a stream runs hang the chip intermittently (see
[Wi-Fi MAC](#wi-fi-mac)). The dumps cited here are bench observations of one board, in two
states: "stopped" (after a 5 s stream, bench 2026-12-19) and "streaming" (the diag ring running).

#### Register DUMP_CTRL_REG (0x20109004)

Run, trigger, count and circular mode of a capture or of the diag ring

| Bits | 31 | 30:20 | 19 | 18 | 17 | 16:0 |
|---|---|---|---|---|---|---|
| Field | DUMP_RUN | (unknown) | DUMP_TRIGGER | DUMP_DONE | DUMP_CIRCULAR | DUMP_COUNT |

**DUMP_RUN** Enables the engine. The library clears it by `zsdr_s31_diag_stop()`. (R/W)

**DUMP_TRIGGER** Starts a burst when written 1 after the setup, as on the C5: the library sets RUN, pulses TRIGGER 1 then 0. (R/W)

**DUMP_DONE** Written 1 with the control word to clear the engine's state before a capture. No done flag for a burst here: the write index in DUMP_MODE_REG tells the progress. (R/W)

**DUMP_CIRCULAR** The engine wraps at COUNT words. A burst uses it too, and stops before the first wrap. (R/W)

**DUMP_COUNT** The aperture in words: 26624 for a burst (`DUMP_CAPACITY`), 16383 for the diag ring. A count past 0x10000 on the DAC reader never finishes (DUMP_DAC_TRIG_REG), the capture's width is 17 bits as the mask says. (R/W)

One-shot setup (`dump_setup()`): own the group, `dump_regs()`, write the control word with
DONE set, then without it, give the group back. Bits 30:22 are kept across writes
(`DUMP_CTRL_KEEP`): they read 0x03c00000 here, and cleared the writer stalls. Observed
2026-12-19: 0x03c23fff stopped, 0x83c23fff streaming (RUN set, circular, count 16383, the diag
ring of `zsdr_s31_diag_start()`). An earlier JTAG read the same day found RUN = 0 and
DUMP_MODE_REG's index stuck at 0 while streaming: that was an artifact of the session's own JTAG
write of COUNT, which stopped the engine. A later stream read 0x03c00000 (RUN 0) mid-stream
over `devmem`, while d_run1 had 0x83c23fff: the state differs between streams, and the 136 TU
freezes occur in every stream.
The engine's write queue keeps words over a stop: the next RUN writes them into the group it owns at
that moment, some 8 I/Q words at the old write index after a run, and 6 or 7 random words at random
addresses of the group after a power-on or a flash. A RUN without a group drops them (`dump_flush()`).
In a multiapp web image this overwrote the code of the loaded extension in group 3.

Evidence:

- *measured* bench 2026-12-22, snapshots of the TCM groups around each step of `zsdr_s31_diag_start()`; the queue itself and the index as the place of its words are inferred (a probe of 2026-12-23 around the index DUMP_MODE_REG showed before the stop did not find them there)
- *working* `lib/zsdr/src/zsdr_priv.h`:234-249 (bits), `lib/zsdr/src/zsdr_s31.c`:492-503 (setup), `lib/zsdr/src/zsdr_s31.c`:538-581 (diag ring)
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)
- DUMP_RUN: *working* `lib/zsdr/src/zsdr_s31.c:577-581`
- DUMP_TRIGGER: *working* `lib/zsdr/src/zsdr_s31.c:729-731`
- DUMP_DONE: *working* `lib/zsdr/src/zsdr_s31.c:499-501`, `lib/zsdr/src/zsdr_priv.h:233-236`
- DUMP_CIRCULAR: *working* `lib/zsdr/src/zsdr_s31.c:79-84, 477-478`
- DUMP_COUNT: *working* `lib/zsdr/src/zsdr_priv.h:237-242`, `lib/zsdr/src/zsdr_s31.c:79-86`

#### Register DUMP_MODE_REG (0x20109008)

Write index, source and rate

| Bits | 31:25 | 24:21 | 20:17 | 16:0 |
|---|---|---|---|---|
| Field | (unknown) | DUMP_RATE | DUMP_SOURCE | DUMP_INDEX |

**DUMP_RATE** The rate: for the DAC reader 0 = 4 cycles a word, 1 = 8, 3 = 16, 4 = 24. For a capture upstream puts it here too; the library leaves it 0. (R/W)

**DUMP_SOURCE** Selects the words the engine packs; 3 is the raw I/Q source the library sets. (R/W)

**DUMP_INDEX** The write index, counting words. Read while a burst runs. (RO)

The write index counts words in bits 16:0 (read in a loop to find where a burst has got to);
the library writes the source (raw I/Q = 3) and leaves the rate at 0. The rate field also
paces the DAC reader (DUMP_DAC_TRIG_REG): 0, 1, 3 and 4 are 4, 8, 16 and 24 CPU cycles a
word (80, 40, 20 and 13.3 MS/s at 320 MHz); the other values are not measured. Observed
2026-12-19: 0x00060000 stopped (index 0, source 3), 0x00071b29 streaming (index 0x11b29).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:245-249, `lib/zsdr/src/zsdr_s31.c`:453-455, `lib/zsdr/src/zsdr_s31.c`:744
- *measured* bench 2026-11-25, [Transmit registers](../transmit-registers.md#rate-field)
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)
- DUMP_RATE: *measured* [Transmit registers](../transmit-registers.md#rate-field)
- DUMP_SOURCE: *working* `lib/zsdr/src/zsdr_priv.h:247, 249`
- DUMP_INDEX: *working* `lib/zsdr/src/zsdr_s31.c:744`

#### Register DUMP_DAC_TRIG_REG (0x2010900c)

DAC reader: run, loop, repeat and count

| Bits | 31 | 30:28 | 27:20 | 19 | 18 | 17 | 16:0 |
|---|---|---|---|---|---|---|---|
| Field | DUMP_RUN | (unknown) | DUMP_REPEAT | DUMP_LOOP | DUMP_DONE | (unknown) | DUMP_COUNT |

**DUMP_RUN** Plays while set. `dump_regs()` clears it before a capture. (R/W)

**DUMP_REPEAT** With LOOP, the number of passes back to back; 0 plays until RUN clears. (R/W)

**DUMP_LOOP** Cleared while it plays, it ends the pass and sets DONE. (R/W)

**DUMP_DONE** Rises after a finite pass. Not proof of audible output. (RO)

**DUMP_COUNT** Words per pass, up to 0x10000. (R/W)

The DAC reader plays the owned group from its word 0 at the rate of DUMP_MODE_REG's RATE
field, writes nothing and wraps at the group's 32768 words. No vendor code, ROM or upstream
program writes it (upstream only clears bit 31 before a receive): all of it was measured on
the VIEWE board. Bit 17 does not latch (the C5's rate bit is absent). A count of 0x10001 never
sets DONE; LOOP with REPEAT n plays n passes, LOOP with 0 plays until RUN clears; a finite
pass does not hold its last word. DONE rises even with no group owned, so it does not prove
the reader played. Read 0 in both dumps of 2026-12-19.

Evidence:

- *measured* [Transmit registers](../transmit-registers.md#esp32-s31-dac-reader)
- *working* `lib/zsdr/src/zsdr_priv.h`:250-263, `lib/zsdr/src/zsdr_replay.c`

#### Register DUMP_CONFIG_REG (0x20109018)

Lane selectors: the sources packed into a dump word

| Bits | 31:24 | 23:18 | 17:12 | 11:6 | 5:0 |
|---|---|---|---|---|---|
| Field | (unknown) | DUMP_LANE3 | DUMP_LANE2 | DUMP_LANE1 | DUMP_LANE0 |

**DUMP_LANE3** Selector 27, the library's value. (R/W)

**DUMP_LANE2** Selector 26, the library's value. (R/W)

**DUMP_LANE1** Selector 25, the library's value. (R/W)

**DUMP_LANE0** Selector 24, the library's value. (R/W)

The library writes 24, 25, 26 and 27 into four 6-bit selectors and sets bit 24, so a dump word
carries the I/Q data bits of the receiver. The meaning of each selector and of bit 24 is
not known beyond that. Observed 0x016da658 in both states, 2026-12-19.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:264-266, `lib/zsdr/src/zsdr_s31.c`:455
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Dump source gate -->

### Dump source gate

The MAC's dump source, off. Value from upstream, meaning unknown beyond its name.
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:41-47

#### Register DUMP_SRC_GATE_REG (0x201008cc)

Gate of the MAC's dump source

| Bits | 31:23 | 22:19 | 18:0 |
|---|---|---|---|
| Field | (unknown) | DUMP_SRC_EN | (unknown) |

**DUMP_SRC_EN** Cleared by the library: the MAC's dump source off (the library's comment, upstream's value). (R/W)

`dump_regs()` clears bits 22:19. The register reads 0x000000e6 in both states (2026-12-19), so
those bits read 0 as written.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:46-47, `lib/zsdr/src/zsdr_s31.c`:439
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Dump clock enable -->

### Dump clock enable

One bit of the modem block's clock enable. Values from upstream, meaning unknown beyond the
name.
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:41-47

#### Register DUMP_CLK_EN_REG (0x20100800)

Enables the dump's clock

| Bits | 31:3 | 2 | 1:0 |
|---|---|---|---|
| Field | (unknown) | DUMP_CLK_EN | (unknown) |

**DUMP_CLK_EN** Set by the library. (R/W)

`dump_regs()` sets bit 2. The register reads 0x00000007 in both states (2026-12-19). A JTAG
read of this register needs a retry now and then.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:50-51, `lib/zsdr/src/zsdr_s31.c`:441
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Dump source select -->

### Dump source select

Selects the source the dump engine takes. Value from upstream, meaning unknown beyond the name.
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:41-49

#### Register DUMP_SRC_SEL_REG (0x201070b8)

Source select

| Bits | 31:3 | 2:0 |
|---|---|---|
| Field | (unknown) | DUMP_SRC_SEL |

**DUMP_SRC_SEL** Written 1 by the library; the readback is 0. (R/W)

`dump_regs()` writes 1 into bits 2:0 (read-modify-write). The register nevertheless read
0x00000000 in both dumps of 2026-12-19: the readback does not show the write, and the same dumps
show `dump_regs()` ran (MODE source 3, CONFIG 0x016da658, 0x20109c08 bit 31, 0x20100800 bit 2).
The readback 0 is a property of the register; why is not known.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:48-49, `lib/zsdr/src/zsdr_s31.c`:440
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->
