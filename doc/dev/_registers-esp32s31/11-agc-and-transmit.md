<!-- svd:registers:AGC force -->

### AGC force

The automatic gain control: the forced gain index, the index the AGC starts at and the one it
falls back to. The S31's block mirrors the C5's. A fixed gain sets all three to the same index
(upstream); the observed 2026-12-19 dumps were taken at a fixed gain of 70.
Evidence: *working* `lib/zsdr/src/zsdr_priv.h`:291-299, `lib/zsdr/src/zsdr_s31.c`:390-411

#### Register AGC_FORCE_REG (0x2010702c)

Forced gain index and the table's top

| Bits | 31:24 | 23 | 22:15 | 14:8 | 7:0 |
|---|---|---|---|---|---|
| Field | AGC_INDEX | AGC_EN | (unknown) | AGC_GAIN_MAX | (unknown) |

**AGC_INDEX** The gain index forced while EN is set. (R/W)

**AGC_EN** Forces the gain to INDEX; cleared for the AGC. (R/W)

**AGC_GAIN_MAX** The table's top index (read by `gain_max()`). (RO)

Writing the force register twice, first with the shadow index 79, then the wanted one, makes
the front end reload its DC DACs. The field GAIN_MAX holds the table's top index; the library
takes it as valid up to 79. Observed 0x46c047ed in both states: index 70, force enabled,
GAIN_MAX 71.
Other bits: unknown 22:15, 7:0

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:291-299, `lib/zsdr/src/zsdr_rx.c:56-62`, `lib/zsdr/src/zsdr_s31.c`:1114-1116
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register AGC_INIT_REG (0x20107094)

The AGC's starting index

| Bits | 31:9 | 8:2 | 1:0 |
|---|---|---|---|
| Field | (unknown) | AGC_INDEX | (unknown) |

**AGC_INDEX** Index the AGC starts at. (R/W)

A forced gain sets it too, with THRESH. The library saves its value after the PHY's channel
setup and restores it. Observed 0xdab8b11b: INDEX 70 (gain forced at 70).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:296-297, `lib/zsdr/src/zsdr_s31.c`:404, `lib/zsdr/src/zsdr_s31.c`:572-574, `lib/zsdr/src/zsdr_s31.c`:597-598
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register AGC_THRESH_REG (0x2010713c)

The index the AGC falls back to on a quiet band

| Bits | 31:25 | 24:18 | 17:0 |
|---|---|---|---|
| Field | (unknown) | AGC_INDEX | (unknown) |

**AGC_INDEX** Index of the quiet-band fallback. (R/W)

The PHY's choice, the table's top, is noise at -22 dBFS with the DC to match; the library
lowers it to 60 (about -34 dBFS). Observed 0x051bf9fc: INDEX 70.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:298-299, `lib/zsdr/src/zsdr_s31.c`:84-86, `lib/zsdr/src/zsdr_s31.c`:603-608
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:DAC scale -->

### DAC scale

The DAC digital scale of the S31 transmit path.
Evidence: *measured* bench 2026-11-08 to 2026-11-25, [Gain](../../radio/gain.md#level-per-chip)

#### Register DAC_SCALE_REG (0x20100c04)

DAC digital scale, one byte per branch

| Bits | 31:24 | 23:8 | 7:0 |
|---|---|---|---|
| Field | (unknown) | DAC_SCALE | (unknown) |

**DAC_SCALE** A byte per branch, 23:16 and 15:8. (R/W)

Affects the DAC loop transmit only, not the tone or the paced TX DC; it is non-monotonic (0x40 gives
+10.7 dB, 0x80 gives -30 dB): sweep it before relying on a value. The tone stop leaves it at
full scale. Reads 0x00ffff00 in both states (2026-12-19).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:262-263
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:TX DC value -->

### TX DC value

The C5's register, one step after the DAC scale. The CPU-paced transmit path writes it; the
GDMA cannot (an AHB bus error even with APM and TEE open).
Evidence: *working* `lib/zsdr/src/zsdr_priv.h`:301-310
Evidence: *measured* bench 2026-11-08, [Transmit registers](../transmit-registers.md)

#### Register TXDCDC_REG (0x20100c08)

TX DC value, the DAC input of the paced path

| Bits | 31:20 | 19:10 | 9:0 |
|---|---|---|---|
| Field | (unknown) | TXDCDC_Q | TXDCDC_I |

**TXDCDC_Q** The Q code. (R/W)

**TXDCDC_I** The I code. (R/W)

I in 9:0 and Q in 19:10 drive the DAC once the tone path has turned the chain on and
`phy_stop_tx_tone_new()` has given the DAC back. Always injected: bit 26 is no enable here
(it is on the C5). Linear to some 250 counts, flat from 400; neither the DAC scale nor the
tone's attenuation acts on it. Reads 0x0e000000 in both states (2026-12-19, chain off).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:301-310
- *measured* bench 2026-11-08, [Transmit registers](../transmit-registers.md)
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Transmit tone -->

### Transmit tone

The S31's calibration tone, as `phy_start_tx_tone_step_new()` programs it. The bench
sequence that leaves the chain on without a tone starts a tone, clears bit 18 of both tone
registers and sets `|= 3` in the stop register, giving a carrier 48 dB down. The library does not
write these registers: `zsdr_tx_chain_on()` (`zsdr_s31.c`:362-363) calls
`phy_stop_tx_tone_new()` instead. The names CTRL1, CTRL2 and STOP are this page's: no library
constant names these registers.
Evidence: *measured* bench 2026-11-08, memory note `s31-transmit.md`:12 (not in the repository)

#### Register TX_TONE_STOP_REG (0x2010040c)

Tone stop bits

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Written with bits 1:0 set (`|= 3`) on a stop in the bench sequence for a carrier without a tone. Reads
0x00000007 in both states (2026-12-19). "The source bits do not matter" for the loop transmit's
words.

Evidence:

- *measured* bench 2026-11-08, memory note `s31-transmit.md`:12 (not in the repository); the source-bits quote is [Transmit registers](../transmit-registers.md#words-and-level)
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register TX_TONE_CTRL1_REG (0x2010041c)

Tone 1

| Bits | 31:19 | 18 | 17:0 |
|---|---|---|---|
| Field | (unknown) | TX_TONE_EN | (unknown) |

**TX_TONE_EN** Enables tone 1; cleared to leave the carrier alone. (R/W)

Bit 18 enables it. Reads 0x00034020 in both states (2026-12-19, tone off).

Evidence:

- *measured* bench 2026-11-08, [Transmit registers](../transmit-registers.md)
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register TX_TONE_CTRL2_REG (0x20100420)

Tone 2

| Bits | 31:19 | 18 | 17:0 |
|---|---|---|---|
| Field | (unknown) | TX_TONE_EN | (unknown) |

**TX_TONE_EN** Cleared with tone 1's. (R/W)

Bit 18 is cleared like tone 1's to leave the chain on without a tone. Reads 0 in both states.

Evidence:

- *measured* bench 2026-11-08, [Transmit registers](../transmit-registers.md)
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->
