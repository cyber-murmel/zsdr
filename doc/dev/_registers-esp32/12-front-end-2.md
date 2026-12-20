<!-- svd:registers:Front end::Register FE_TONE3_REG (0x3ff460c4) -->

#### Register FE_TONE3_REG (0x3ff460c4)

A third generator: only its enable bit is known

| Bits | 31:19 | 18 | 17:0 |
|---|---|---|---|
| Field | (unknown) | FE_EN | (unknown) |

**FE_EN** Cleared by `rom_stop_tx_tone(3)`. (R/W)

`rom_stop_tx_tone(3)` clears bit 18. No start was found.

Evidence:

- *decompile* ESP32 ROM `rom_stop_tx_tone()`
- FE_EN: *decompile* ESP32 ROM `rom_stop_tx_tone()`

#### Register FE_SNR_CORR0_REG, FE_SNR_CORR1_REG, FE_SNR_CORR2_REG, FE_SNR_CORR3_REG (0x3ff460cc, 0x3ff460d0, 0x3ff460d4, 0x3ff460d8)

Second correlator set; meaning speculative

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

`get_iq_est_snr_1()` combines it with the shape of CORR: the sum of SNR_CORR0 and SNR_CORR3, the
difference of SNR_CORR1 and SNR_CORR2. The fields are not decoded.

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7.o` (`get_iq_est_snr_1()`)

#### Register FE_IQ_SUM_I_REG (0x3ff460dc)

I/Q estimator: sum of I, signed

| Bits | 31:0 |
|---|---|
| Field | FE_VALUE |

**FE_VALUE** Signed sum of I. (RO)

The vendor shifts it right by 6 and divides by n + 1, so it has 6 fractional bits.

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_dc_iq_est()`)
- FE_VALUE: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_dc_iq_est()`)

#### Register FE_IQ_SUM_Q_REG (0x3ff460e0)

I/Q estimator: sum of Q, signed

| Bits | 31:0 |
|---|---|
| Field | FE_VALUE |

**FE_VALUE** Signed sum of Q. (RO)

Same scaling as IQ_SUM_I.

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_dc_iq_est()`)
- FE_VALUE: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_dc_iq_est()`)

#### Register FE_IQ_SUM_IQ2_REG (0x3ff460e4)

I/Q estimator: sum of I^2 + Q^2, divided by 8

| Bits | 31:0 |
|---|---|
| Field | FE_VALUE |

**FE_VALUE** Sum of I^2 + Q^2, scale speculative. (RO)

Speculative: `ram_dc_iq_est()` multiplies the mean by 8 and subtracts mean(I)^2 + mean(Q)^2.

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_dc_iq_est()`)
- FE_VALUE: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_dc_iq_est()`)

#### Register FE_IQ_SUM_I2_REG (0x3ff460ec)

I/Q estimator: sum of I^2, divided by 4

| Bits | 31:0 |
|---|---|
| Field | FE_VALUE |

**FE_VALUE** Sum of I^2, scale speculative. (RO)

The scale is speculative from the code's use of `subx4`. The register at 0xe8 is never read.

Evidence:

- *decompile* ESP32 `librftest.a` `wifi.o` (`dc_iq_est_test()`)
- FE_VALUE: *decompile* ESP32 `librftest.a` `wifi.o` (`dc_iq_est_test()`)

#### Register FE_IQ_SUM_Q2_REG (0x3ff460f0)

I/Q estimator: sum of Q^2, divided by 4

| Bits | 31:0 |
|---|---|
| Field | FE_VALUE |

**FE_VALUE** Sum of Q^2, scale speculative. (RO)

Same scaling as IQ_SUM_I2.

Evidence:

- *decompile* ESP32 `librftest.a` `wifi.o` (`dc_iq_est_test()`)
- FE_VALUE: *decompile* ESP32 `librftest.a` `wifi.o` (`dc_iq_est_test()`)

<!-- svd:end -->

<!-- svd:registers:Front end, page 0x3ff45000 -->

### Front end, page 0x3ff45000

Two registers of the page below the front end, both touched by the vendor's calibration.

#### Register FE_P5_TONE_FINE_REG (0x3ff450a8)

The 2 low bits of the tone generators' 12-bit frequency words

| Bits | 31:4 | 3:2 | 1:0 |
|---|---|---|---|
| Field | (unknown) | FE_P5_TONE2 | FE_P5_TONE1 |

**FE_P5_TONE2** Low 2 bits of tone 2's frequency word. (R/W)

**FE_P5_TONE1** Low 2 bits of tone 1's frequency word. (R/W)

With FE_TONE1_REG bit 29 set, `rom_start_tx_tone_step()` stores the low 2 bits of tone 1's word
here (bits 1:0) and tone 2's (bits 3:2). `ram_txiq_get_mis_pwr()` also touches the register; how is not
decoded.

Evidence:

- *decompile* ESP32 ROM `rom_start_tx_tone_step()`
- *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`ram_txiq_get_mis_pwr()`)
- FE_P5_TONE2: *decompile* ESP32 ROM `rom_start_tx_tone_step()`
- FE_P5_TONE1: *decompile* ESP32 ROM `rom_start_tx_tone_step()`

#### Register FE_P5_RX_IQ_CORR_REG (0x3ff450dc)

Receive I/Q correction: amplitude and phase

| Bits | 31:27 | 26:21 | 20:16 | 15:13 | 12 | 11 | 10:0 |
|---|---|---|---|---|---|---|---|
| Field | (unknown) | FE_P5_PHASE | FE_P5_AMP | (unknown) | FE_P5_B12 | FE_P5_B11 | (unknown) |

**FE_P5_PHASE** 6-bit signed phase correction. (R/W)

**FE_P5_AMP** 5-bit signed amplitude correction. (R/W)

**FE_P5_B12** Cleared on entry to `rfcal_txiq()` and set at its exit. Meaning unknown. (R/W)

**FE_P5_B11** Set on entry to `rfcal_txiq()`. Meaning unknown. (R/W)

`rom_rxiq_set_reg()` clamps the amplitude to +-15 and the phase to +-31 and writes one of the two,
selected by its second argument. The names are the S3 page's. Also written by `set_rx_gain_cal_iq()`,
`set_rx_gain_table()` and `fe_reg_init()`.

Evidence:

- *decompile* ESP32 ROM `rom_rxiq_set_reg()` (0x40005a00)
- *decompile* ESP32 `libphy.a` `phy_chip_v7.o` (`set_rx_gain_cal_iq()`, `fe_reg_init()`)
- FE_P5_PHASE: *decompile* ESP32 ROM `rom_rxiq_set_reg()`
- FE_P5_AMP: *decompile* ESP32 ROM `rom_rxiq_set_reg()`
- FE_P5_B12: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`rfcal_txiq()`)
- FE_P5_B11: *decompile* ESP32 `libphy.a` `phy_chip_v7_cal.o` (`rfcal_txiq()`)

<!-- svd:end -->
