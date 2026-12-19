<!-- svd:registers:Diag bus probe -->

### Diag bus probe

The receiver's I/Q data reaches the PARLIO input over the modem's diag bus (the "diag16" path).
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:483-545

#### Register DIAG_PROBE_REG (0x20107c04)

Diag bus probe control

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

The diag start reads the register and clears bits 7:0 and 30 (`DIAG_PROBE_CLEAR`) before it
enables the diag bus. Which function the bits have is not known. Reads 0x09010400 in both
states (2026-12-19). An identity rewrite mid-stream changed nothing.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:489-490, `lib/zsdr/src/zsdr_s31.c`:539
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Modem widgets: diag bus select -->

### Modem widgets: diag bus select

Documented in the HAL (`modem_widgets_reg.h`); the values the library writes are upstream's.
The diag start sets the clock, writes the exchange and the fixed selection, clears
DIAG_PROBE_REG's bits and enables the diag bus in HP_SYS. Identity rewrites mid-stream and
turning the widgets clock off and on again did not re-arm the 136 TU freeze.
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:485-490, `lib/zsdr/src/zsdr_s31.c`:536-538

#### Register MODEM_WIDGETS_CLK_CONF_REG (0x20109400)

Widgets clock

| Bits | 31:1 | 0 |
|---|---|---|
| Field | (documented) | MODEM_WIDGETS_CLK_EN |

**MODEM_WIDGETS_CLK_EN** Set by the diag start. (R/W)

The diag start sets bit 0. Reads 1 in both states (2026-12-19; a read needs a retry now and
then).

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:536
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register MODEM_WIDGETS_MODEM_DIAG_FIX_SEL_REG (0x20109404)

Fixed diag bus selection

| Bits | 31:11 | 10 | 9:5 | 4:0 |
|---|---|---|---|---|
| Field | (documented) | MODEM_WIDGETS_DIAG_BUS_FIX_LOW_EN | MODEM_WIDGETS_DIAG_BUS_FIX_SEL_LOW | MODEM_WIDGETS_DIAG_BUS_FIX_SEL_HIGH |

**MODEM_WIDGETS_DIAG_BUS_FIX_LOW_EN** Fixes the low half of the bus to SEL_LOW. (R/W)

**MODEM_WIDGETS_DIAG_BUS_FIX_SEL_LOW** 22 for the receiver's I/Q word. (R/W)

**MODEM_WIDGETS_DIAG_BUS_FIX_SEL_HIGH** Left 0. (R/W)

The library writes the low half fixed (bit 10) to selection 22, the receiver's I/Q word
(0x6c0). Reads 0x000006c0 in both states (2026-12-19).

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:488, `lib/zsdr/src/zsdr_s31.c`:538
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register MODEM_WIDGETS_MODEM_DIAG_EXCHANGE_REG (0x20109408)

Diag bus lane exchange

| Bits | 31:16 | 15:12 | 11:8 | 7:4 | 3:0 |
|---|---|---|---|---|---|
| Field | (documented) | MODEM_WIDGETS_DIAG_BUS_EXCHANGE3_SEL | MODEM_WIDGETS_DIAG_BUS_EXCHANGE2_SEL | MODEM_WIDGETS_DIAG_BUS_EXCHANGE1_SEL | MODEM_WIDGETS_DIAG_BUS_EXCHANGE0_SEL |

**MODEM_WIDGETS_DIAG_BUS_EXCHANGE3_SEL** 3. (R/W)

**MODEM_WIDGETS_DIAG_BUS_EXCHANGE2_SEL** 2. (R/W)

**MODEM_WIDGETS_DIAG_BUS_EXCHANGE1_SEL** 0xf. (R/W)

**MODEM_WIDGETS_DIAG_BUS_EXCHANGE0_SEL** 2. (R/W)

The library writes 0x32f2 (upstream's value): exchange 3 to 0 = 3, 2, f, 2. Which lane each
exchange maps is not known here. Reads 0x000032f2 in both states (2026-12-19).

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:487, `lib/zsdr/src/zsdr_s31.c`:537
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->
