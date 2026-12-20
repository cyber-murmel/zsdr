<!-- svd:registers:AGC force -->

### AGC force

The receive gain forced by the vendor's `force_rx_gain()`.

#### Register AGC_FORCE_REG (0x3ff5c02c)

Forced receive gain index, force bit and largest calibrated index

| Bits | 31:24 | 23 | 22:15 | 14:8 | 7:0 |
|---|---|---|---|---|---|
| Field | AGC_FORCE_INDEX | AGC_FORCE_EN | (unknown) | AGC_GAIN_MAX | (unknown) |

**AGC_FORCE_INDEX** Forced receive gain index. (R/W)

**AGC_FORCE_EN** Force: 1 holds the index, 0 hands the gain to the AGC. (R/W)

**AGC_GAIN_MAX** Largest calibrated gain index; zsdr uses 127 as the upper bound. Not measured on the ESP32 and not seen in the disassembly. (R/W)

Upstream calls the register AGCPWR_CTRL7. On the ESP32 `force_rx_gain()` writes only this register
(the S3 version also calls `bt_rx_force()`). Its last argument adds 128 to the index when
non-zero.

Evidence:

- *decompile* ESP32 `librftest.a` `wifi.o` (`force_rx_gain()`), `mac_common.o` (`adctrig()`)
- *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`
- AGC_FORCE_INDEX: *decompile* ESP32 `librftest.a` `wifi.o` (`force_rx_gain()`); *working*
- AGC_FORCE_EN: *decompile* ESP32 `librftest.a` `wifi.o` (`force_rx_gain()`); *working*
- AGC_GAIN_MAX: *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`; *working* `lib/zsdr/src/zsdr_priv.h` (AGC_GAIN_MAX_VALID)

<!-- svd:end -->

<!-- svd:registers:Front end -->

### Front end

The baseband front end at 0x3ff46000, whose first 0x30 bytes are Espressif's FLASH_ENCRYPTION
(a different block). What is here: the I/Q estimator, the tone correlators and generators, the
forced TX and RX state and a PBUS command register. Meanings marked speculative come from how
the vendor code uses a register, not from a measurement on the ESP32.

#### Register FE_R60_REG (0x3ff46060)

Unknown; bits 27:26 set to 1 by the I/Q estimator

| Bits | 31:28 | 27:26 | 25:0 |
|---|---|---|---|
| Field | (unknown) | FE_B27_26 | (unknown) |

**FE_B27_26** Set to 1 (mask 0xf3ffffff, or 0x04000000) by `ram_iq_est_enable()`. (R/W)

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`)
- FE_B27_26: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`)

#### Register FE_IQ_EST_REG (0x3ff4607c)

I/Q estimator: enable, start, count and source

| Bits | 31 | 30:21 | 20:19 | 18:17 | 16:2 | 1 | 0 |
|---|---|---|---|---|---|---|---|
| Field | FE_DONE | (unknown) | FE_SRC | (unknown) | FE_COUNT | FE_START | FE_EN |

**FE_DONE** 1 when the estimate is complete; polled until it reads 1. (RO)

**FE_SRC** Estimator source, hard-coded to 2 by the vendor. Other values: unknown. (R/W)

**FE_COUNT** Number of samples minus one. (R/W)

**FE_START** Set 1 us after EN, cleared by the disable. (R/W)

**FE_EN** Enables the estimator. (R/W)

Sequence of `ram_iq_est_enable()`: write SRC and COUNT, set EN, wait 1 us, set START, poll
DONE. `ram_iq_est_disable()` clears START, waits 1 us, then clears EN. The vendor
hard-codes the source and ignores its first argument. COUNT is n for n + 1 samples (the
code writes n & 0x7fff and divides the sums by n + 1).

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`, `ram_iq_est_disable()`, `ram_dc_iq_est()`)
- *decompile* ESP32 `librftest.a` `wifi.o` (`dc_iq_est_test()`)
- FE_DONE: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`)
- FE_SRC: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`)
- FE_COUNT: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`, `ram_dc_iq_est()`)
- FE_START: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`, `ram_iq_est_disable()`)
- FE_EN: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_iq_est_enable()`, `ram_iq_est_disable()`)

#### Register FE_CORR0_REG, FE_CORR1_REG, FE_CORR2_REG, FE_CORR3_REG (0x3ff46080, 0x3ff46084, 0x3ff46088, 0x3ff4608c)

Tone correlator results; meaning speculative

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

`ram_get_corr_power()` forms the power S^2 + D^2 with S = (CORR0 >> 9) + (CORR3 >> 9) and
D = (CORR1 >> 9) - (CORR2 >> 9). The fields are not decoded.

Evidence:

- *decompile* ESP32 `librftest.a` `wifi.o` (`ram_get_corr_power()`)

#### Register FE_PBUS_CMD_REG (0x3ff46094)

PBUS test command: arguments and a strobe

| Bits | 31:17 | 16:2 | 1 | 0 |
|---|---|---|---|---|
| Field | (unknown) | FE_ARGS | FE_STROBE | (unknown) |

**FE_ARGS** Packed test arguments (starting at bits 2, 6 and 15); field widths unknown. (R/W)

**FE_STROBE** Written in the same store as the arguments (`ram_pbus_force_test()` does not write them first), cleared once FE_FORCE_REG bit 31 reads 0. (R/W)

`ram_pbus_force_test()` writes three arguments (shifted left by 2, 6 and 15, the result masked
with 0x1fffc), sets the strobe, polls FE_FORCE_REG bit 31 until it clears, then clears the
strobe. What the arguments mean is unknown.

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_pbus_force_test()`)
- FE_ARGS: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_pbus_force_test()`)
- FE_STROBE: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_pbus_force_test()`)

#### Register FE_FORCE_REG (0x3ff460a0)

Forced TX and RX state and receive clock enables

| Bits | 31 | 30:25 | 24 | 23:18 | 17:16 | 15:14 | 13:12 | 11:10 | 9:8 | 7:0 |
|---|---|---|---|---|---|---|---|---|---|---|
| Field | FE_BUSY | (unknown) | FE_B24 | (unknown) | FE_TXCLK_EN | FE_RXCLK_EN | FE_B13_12 | FE_B11_10 | FE_B9_8 | (unknown) |

**FE_BUSY** PBUS busy; `ram_pbus_force_test()` polls it until it clears. (RO)

**FE_B24** Set by `fe_reg_init()`. Meaning unknown. (R/W)

**FE_TXCLK_EN** Both bits are set (value 3) by `ram_set_txclk_en()` for a non-zero argument, cleared for 0. (R/W)

**FE_RXCLK_EN** Both bits are set (value 3) by `ram_set_rxclk_en()` for a non-zero argument, cleared for 0. The ROM's `rom_set_rxclk_en()` is the same. (R/W)

**FE_B13_12** Set to 2 first by `force_txrxoff(1)`, cleared last by `force_txrxoff(0)`. (R/W)

**FE_B11_10** Stepped by `force_txon_en(0)` (3, then 2, then 0) and `force_txrxoff()`; `phy_close_pa()` sets it to 2. By analogy with the C5, where this layout is documented, it is the transmit chain's force (speculative). (R/W)

**FE_B9_8** Set to 2 by `force_txon_en(1)` and by `force_txrxoff(1)`. By analogy with the C5 this is the receive chain's force (speculative). (R/W)

- `force_txon_en(1)` sets bits 9:8 to 2; `force_txon_en(0)` (after `ram_set_pbus_mem()`) sets bits 11:10
  to 3, waits 1 us, sets them to 2, waits 1 us, then clears bits 11:10 and 9:8.
- `force_txrxoff(1)` sets bits 13:12 to 2, then bits 11:10 to 2, then bits 9:8 to 2, each after
  1 us; `force_txrxoff(0)` clears bits 11:10, then 9:8, then 13:12.
- `fe_reg_init()` sets bit 24; `ram_set_txclk_en()` sets bits 17:16 to 3 or clears them.
What each value means beyond these writes is unknown.

Evidence:

- *decompile* ESP32 `librftest.a` `wifi.o` (`force_txon_en()`)
- *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`force_txrxoff()`); `phy_chip_v7.o` (`fe_reg_init()`, `ram_set_txclk_en()`)
- FE_BUSY: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_pbus_force_test()`)
- FE_B24: *decompile* ESP32 `libphy.a` `phy_chip_v7.o` (`fe_reg_init()`)
- FE_TXCLK_EN: *decompile* ESP32 `libphy.a` `phy_chip_v7.o` (`ram_set_txclk_en()`)
- FE_RXCLK_EN: *decompile* ESP32 `libphy.a` `phy_chip_v7.o` (`ram_set_rxclk_en()`)
- FE_B13_12: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`force_txrxoff()`)
- FE_B11_10: *decompile* ESP32 `librftest.a` `wifi.o` (`force_txon_en()`); `libphy.a` `phy_chip_v7.o` (`phy_close_pa()`)
- FE_B9_8: *decompile* ESP32 `librftest.a` `wifi.o` (`force_txon_en()`)

#### Register FE_TONE1_REG (0x3ff460b8)

Tone generator 1: frequency, gain and enable

| Bits | 31:30 | 29 | 28:26 | 25:19 | 18 | 17:10 | 9:0 |
|---|---|---|---|---|---|---|---|
| Field | (unknown) | FE_FINE | (unknown) | FE_FLAGS | FE_EN | FE_GAIN | FE_FREQ |

**FE_FINE** Fine-step mode, set by `fe_reg_init()`, read by the start functions. (R/W)

**FE_FLAGS** Seven further bits of the 8-bit argument whose lowest bit is EN. Meaning unknown. (R/W)

**FE_EN** Tone on; cleared by `rom_stop_tx_tone()` (mask 0xfffbffff). (R/W)

**FE_GAIN** The negated gain argument, (-gain) & 0xff. (R/W)

**FE_FREQ** Frequency word. (R/W)

TONE2 (0xbc) has the same layout. The start functions write bits 27:26 as 0 and keep bits
31:28. Bit 29 is read by them (see FINE); `fe_reg_init()` sets it. With bit 29 set, a 12-bit frequency
word is split: its upper 10 bits go to FREQ and its 2 low bits to FE_P5's TONE_FINE.
`rom_stop_tx_tone(1)` clears EN here, `(2)` in TONE2, `(3)` in 0xc4, any other argument clears
EN of TONE1, TONE2 and TONE3. `rom_start_tx_tone()` scales the frequency by 32/5, or by 128/5 with
bit 29 set; the unit of its argument is unknown.

Evidence:

- *decompile* ESP32 ROM `rom_start_tx_tone_step()` (0x400035d0), `rom_start_tx_tone()` (0x400036b4), `rom_stop_tx_tone()` (0x40003f98), esp32_rev300_rom.elf
- *decompile* ESP32 `libphy.a` `phy_chip_v7.o` (`ram_start_tx_tone()`)
- *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`rfcal_txiq()` saves and restores it)
- FE_FINE: *decompile* ESP32 ROM `rom_start_tx_tone_step()`; `libphy.a` `phy_chip_v7.o` (`fe_reg_init()`)
- FE_FLAGS: *decompile* ESP32 ROM `rom_start_tx_tone_step()`
- FE_EN: *decompile* ESP32 ROM `rom_stop_tx_tone()`
- FE_GAIN: *decompile* ESP32 ROM `rom_start_tx_tone_step()`
- FE_FREQ: *decompile* ESP32 ROM `rom_start_tx_tone_step()`

#### Register FE_TONE2_REG (0x3ff460bc)

Tone generator 2: same layout as TONE1

| Bits | 31:19 | 18 | 17:0 |
|---|---|---|---|
| Field | (unknown) | FE_EN | (unknown) |

**FE_EN** Tone on; cleared by `rom_stop_tx_tone()`. (R/W)

Evidence:

- *decompile* ESP32 ROM `rom_start_tx_tone_step()`, `rom_stop_tx_tone()`
- FE_EN: *decompile* ESP32 ROM `rom_stop_tx_tone()`

<!-- svd:end -->
