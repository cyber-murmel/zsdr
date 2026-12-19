<!-- svd:registers:Diag bus probe -->

### Diag bus probe

The receiver's I/Q data reaches the PARLIO input over the modem's diag bus (the "diag16" path).
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:506-568

#### Register DIAG_PROBE_REG (0x20107c04)

Diag bus probe control

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

The diag start reads the register and clears bits 7:0 and 30 (`DIAG_PROBE_CLEAR`) before it
enables the diag bus. Which function the bits have is not known. Reads 0x09010400 in both
states (2026-12-19). An identity rewrite mid-stream changed nothing.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:512-513, `lib/zsdr/src/zsdr_s31.c`:562
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Modem widgets: diag bus select -->

### Modem widgets: diag bus select

Documented in the HAL (`modem_widgets_reg.h`); the values the library writes are upstream's.
The diag start sets the clock, writes the exchange and the fixed selection, clears
DIAG_PROBE_REG's bits and enables the diag bus in HP_SYS. Identity rewrites mid-stream and
turning the widgets clock off and on again did not re-arm the 136 TU freeze.
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:508-513, `lib/zsdr/src/zsdr_s31.c`:559-561

#### Register MODEM_WIDGETS_CLK_CONF_REG (0x20109400)

Widgets clock

| Bits | 31:1 | 0 |
|---|---|---|
| Field | (documented) | MODEM_WIDGETS_CLK_EN |

**MODEM_WIDGETS_CLK_EN** Set by the diag start. (R/W)

The diag start sets bit 0. Reads 1 in both states (2026-12-19; a read needs a retry now and
then).

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:559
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

- *working* `lib/zsdr/src/zsdr_s31.c`:511, `lib/zsdr/src/zsdr_s31.c`:561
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

- *working* `lib/zsdr/src/zsdr_s31.c`:510, `lib/zsdr/src/zsdr_s31.c`:560
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Baseband watchdog -->

### Baseband watchdog

The baseband watchdog (libphy `phy_bb_wdt_*`, ROM `phy_bb_wdt_rst_enable()` and its siblings at
0x2f801484 on). Its idle check resets the baseband when 0xaa * 2^15 / 40 MHz = 139.264 ms pass
without a packet. A reset freezes the receiver's samples for about 1.75 us and restarts the
ADC, so a stream shows a transient every 139.264 ms. ESP-IDF disables the check in
`esp_phy_enable_wrapper()` with `set_bb_wdg(true, false, 0x18, 0xaa, false, false, false)`
("disable bb idle check (max: 139ms)"), but the S31 libphy's `set_bb_wdg()` is a bare return, so
the default stays armed. Symptom: every 139.264 ms (136 TU) the samples hold for about 1.75 us, then a -16-16j marker and a transient decaying in 0.4 us. Fix: the library clears CTRL bit 31 (RST_EN) with `bb_watchdog_reset_off()`, which `zsdr_s31_rx_on()` calls on every stream start, after the PHY is up.
Evidence: *measured* bench 2026-12-19: writing 0 to CTRL mid-stream stopped all freezes, the noise did not change
Evidence: *derived* C5 libphy disassembly of `phy_bb_wdt_*` (the S31 blocks keep the C5 offsets)

#### Register BB_WDT_LIMITS_REG (0x20107c3c)

Watchdog limits and check enable

| Bits | 31 | 30 | 29:24 | 23:16 | 15:8 | 7:0 |
|---|---|---|---|---|---|---|
| Field | (unknown) | BB_WDT_CHK_EN | (unknown) | BB_WDT_MAX_BUSY | (unknown) | BB_WDT_MAX_SRCH |

**BB_WDT_CHK_EN** A check enable, set after the PHY init. Inferred: ESP-IDF calls `set_bb_wdg(busy_chk true, srch_chk false, 0x18, 0xaa, ...)`, which would leave the busy check on and switch the search check off; which of the two this bit is was not tested. (R/W)

**BB_WDT_MAX_BUSY** Busy limit, 0x18 after the PHY init. Position inferred from the reset value 0x401800aa and the C5 code. (R/W)

**BB_WDT_MAX_SRCH** Search (idle) limit, 0xaa after the PHY init: the timeout is MAX_SRCH * 2^15 / 40 MHz = 139.264 ms without a packet. Position inferred from the reset value and the C5 code; the 139.264 ms agrees with the measured period of the freeze. (R/W)

Reads 0x401800aa after the PHY init: busy limit 0x18, search (idle) limit 0xaa, bit 30 a check enable.
The search limit counts 2^15 cycles of 40 MHz each.

Evidence:

- *derived* C5 libphy disassembly of `phy_bb_wdt_*`
- *measured* bench 2026-12-19, read after the PHY init

#### Register BB_WDT_CTRL_REG (0x20107c40)

Watchdog reset, interrupt and timeout clear

| Bits | 31 | 30 | 29 | 28:0 |
|---|---|---|---|---|
| Field | BB_WDT_RST_EN | BB_WDT_INT_EN | BB_WDT_TIMEOUT_CLR | (unknown) |

**BB_WDT_RST_EN** Reset the baseband on a timeout (reset value 1 = armed). Clearing it removes the 139.264 ms freeze: verified on the board 2026-12-19 (0x20107c40 = 0 mid-stream, freezes 0, noise RMS unchanged). The library clears it in `bb_watchdog_reset_off()`, called by `zsdr_s31_rx_on()` on every stream start. (R/W)

**BB_WDT_INT_EN** Raise an interrupt on a timeout (reads 0, inferred from the C5 code, untested). (R/W)

**BB_WDT_TIMEOUT_CLR** Write 1 to clear the timeout (inferred from the C5 code, untested). (R/W)

Reads 0x80000000 after the PHY init: only the reset enabled. Bit 31 enables the reset, bit 30 the
interrupt, bit 29 clears the timeout (write 1).

Evidence:

- *derived* C5 libphy disassembly of `phy_bb_wdt_*`
- *measured* bench 2026-12-19, writing 0 mid-stream stopped all freezes
- *working* `lib/zsdr/src/zsdr_s31.c` (`bb_watchdog_reset_off()`)

<!-- svd:end -->
