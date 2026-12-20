<!-- svd:registers:Front end -->

### Front end

The front end's registers at 0x600a0000 that the library uses or a later feature could: the transmit power index, the DAC source, the tone generator, the receive and transmit I/Q corrections, the I/Q estimator, the chain force, the DAC scale and the TX DC. The offsets are the C5's, which differ from the C6's (for instance the power index is at 0x408 here and 0x410 on the C6). The decompile's names are `phy_reg.o` struct fields (`FE_<offset>_t`) where it has them. Bits it does not name stay (unknown).
Not catalogued: 0x600a0c50, the peak detector. The decompile disagrees on its bits (bits 31:22, 10 bits signed, in `libphy.a` `phy_pwdet.o`; bits 21:11 in `librftest.a` `phy_test.o`); no use of it here settles which.
Evidence: `lib/zsdr/src/zsdr_priv.h`:194-228; *decompile* C5 `libphy.a` `phy_reg.o`, `phy_rx_cal.o`, `phy_tx_cal.o`

#### Register FE_PWR_INDEX_REG (0x600a0408)

Transmit power index and its force

| Bits | 31:24 | 23 | 22:17 | 16:0 |
|---|---|---|---|---|
| Field | FE_GAIN_MEM_BASE | FE_FORCE | FE_PWR_INDEX | (unknown) |

**FE_GAIN_MEM_BASE** Start index of the gain memory. (R/W)

**FE_FORCE** Forces the power index (the vendor clears it after a transmission). (R/W)

**FE_PWR_INDEX** Transmit power index, 6 bits. (R/W)

A transmit power step is a no-op on loop transmit and on TX DC: the level there is the amplitude times FE_DAC_SCALE_REG (measured 2026-10-15). Bits 31:24 hold the start index of the gain memory (`phy_tx_gain.o`). The vendor's librftest comments disagree on bits 8 to 16 here ("dig gain, bit 16 force"); they are not listed.

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_408_t`); *decompile* C5 `librftest.a` `wifi.o`, `rf_test.o` (bit 23 "force tx power index")
- *measured* bench 2026-10-15, memory note `c5-tx-replay.md` (not in the repository)
- FE_GAIN_MEM_BASE: *decompile* C5 `libphy.a` `phy_tx_gain.o`
- FE_FORCE: *decompile* C5 `libphy.a` `phy_reg.o`; *decompile* C5 `librftest.a` `wifi.o`
- FE_PWR_INDEX: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_DAC_SRC_REG (0x600a040c)

Source of the DAC

| Bits | 31:2 | 1:0 |
|---|---|---|
| Field | (unknown) | FE_DAC_SRC |

**FE_DAC_SRC** 0 the tone generator, 3 the baseband (the two values seen). (R/W)

`phy_start_tx_tone_step()` writes 0 while a tone is on and 3 when none is (and `phy_stop_tx_tone()` restores 3). 3 is the baseband input.

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`phy_start_tx_tone_step()`, `phy_stop_tx_tone()`)
- FE_DAC_SRC: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_TONE0_REG, FE_TONE1_REG (0x600a041c, 0x600a0420)

Tones 0 and 1: enable, attenuation, frequency

| Bits | 31:19 | 18 | 17:10 | 9:0 |
|---|---|---|---|---|
| Field | (unknown) | FE_TONE_EN | FE_TONE_ATTEN | FE_TONE_FREQ |

**FE_TONE_EN** Tone enable. In `phy_pwdet.o` the same bit of tone 0 routes the tone to the power detector. (R/W)

**FE_TONE_ATTEN** The attenuation, negated (`-att`). (R/W)

**FE_TONE_FREQ** The frequency >> 2. (R/W)

Tone 0 at 0x41c, tone 1 at 0x420. `phy_start_tx_tone_step()` ORs `(en << 18) | (freq >> 2) | (-atten << 10)` into bits 27:0 and keeps bits 31:28; the frequency's low two bits go to FE_TONE_FREQ_LO_REG. The calibration code uses bits 27:18 differently (a mode 0x0b in 23:18 and a path in 27:24, `phy_tx_cal.o`); those are not listed. The unit of the frequency is not determined here.

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_41C_t`, `FE_420_t`, `phy_start_tx_tone_step()`); *decompile* C5 `libphy.a` `phy_tx_cal.o` (`txiq_tone_reg_t`)
- FE_TONE_EN: *decompile* C5 `libphy.a` `phy_reg.o`; *decompile* C5 `libphy.a` `phy_pwdet.o`
- FE_TONE_ATTEN: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_TONE_FREQ: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_TONE_FREQ_LO_REG (0x600a0428)

Low two bits of the tone frequencies

| Bits | 31:4 | 3:2 | 1:0 |
|---|---|---|---|
| Field | (unknown) | FE_TONE1_FREQ_LO | FE_TONE0_FREQ_LO |

**FE_TONE1_FREQ_LO** Low two bits of tone 1's frequency. (R/W)

**FE_TONE0_FREQ_LO** Low two bits of tone 0's frequency. (R/W)

`phy_start_tx_tone_step()` writes `freq & 3` of each tone here.

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_428_t`)
- FE_TONE1_FREQ_LO: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_TONE0_FREQ_LO: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_RX_FILTER_MODE_REG (0x600a0430)

Receive filter mode

| Bits | 31:22 | 21:18 | 17:0 |
|---|---|---|---|
| Field | (unknown) | FE_RX_FILTER_MODE | (unknown) |

**FE_RX_FILTER_MODE** Receive filter mode, 4 bits. (R/W)

Set by `phy_rx_filter_mode()`; the values are not catalogued here.

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_430_t`)
- FE_RX_FILTER_MODE: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_RXIQ_REG (0x600a0438)

Receive I/Q correction: gain and phase

| Bits | 31 | 30 | 29 | 28:22 | 21:16 | 15:0 |
|---|---|---|---|---|---|---|
| Field | (unknown) | FE_RX_CAL_RESTORE | FE_RX_CAL_EN | FE_RXIQ_PHASE | FE_RXIQ_GAIN | (unknown) |

**FE_RX_CAL_RESTORE** Receive calibration restore (`phy_rx_cal.o` name); cleared during the calibration (`phy_rx_cal.c:332-337`). (R/W)

**FE_RX_CAL_EN** Receive calibration enable (`phy_rx_cal.o` name). (R/W)

**FE_RXIQ_PHASE** Receive I/Q phase correction, 7 bits. (R/W)

**FE_RXIQ_GAIN** Receive I/Q gain correction, 6 bits. (R/W)

`phy_rxiq_set_reg()` writes the gain and phase from the receive I/Q calibration. Bits 29 and 30 are the calibration's enable and restore (`phy_rx_cal.o`); `phy_reg.o` writes bits 31:29 as one value of 7 (`FE_438.f29`).

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_438_t`); *decompile* C5 `libphy.a` `phy_rx_cal.o` (`bb_cal_ctrl_reg_t`)
- FE_RX_CAL_RESTORE: *decompile* C5 `libphy.a` `phy_rx_cal.o`
- FE_RX_CAL_EN: *decompile* C5 `libphy.a` `phy_rx_cal.o`
- FE_RXIQ_PHASE: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_RXIQ_GAIN: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_RXIQ_SCALE_REG (0x600a043c)

Receive I/Q scale

| Bits | 31:16 | 15:8 | 7:0 |
|---|---|---|---|
| Field | (unknown) | FE_RXIQ_SCALE_HI | FE_RXIQ_SCALE_LO |

**FE_RXIQ_SCALE_HI** Receive I/Q scale. (R/W)

**FE_RXIQ_SCALE_LO** Receive I/Q scale, low byte. (R/W)

The PHY writes both fields (`phy_reg.c:2147, 2159`).

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_43C_t`)
- FE_RXIQ_SCALE_HI: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_RXIQ_SCALE_LO: *decompile* C5 `libphy.a` `phy_reg.o` (`phy_reg.c:2147, 2159`)

#### Register FE_IQE_CTRL0_REG (0x600a044c)

I/Q estimator: select

| Bits | 31:28 | 27:26 | 25:0 |
|---|---|---|---|
| Field | (unknown) | FE_SEL | (unknown) |

**FE_SEL** Source select of the estimator; the PHY sets 1. The library writes it as `IQE_CTRL0_MODE`. (R/W)

The library names bits 27:26 `IQE_CTRL0_MODE`; the PHY's `phy_iq_est_enable_new()` calls them `sel` and sets 1. The estimator accumulates correlations and DC sums of the received samples; `zsdr_rx.c` does not touch it, `zsdr_paced.c:63-292` does: the running sums feed the C5's paced receive stream.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:194-195; *decompile* C5 `libphy.a` `phy_rx_cal.o` `phy_iq_est_enable_new()` (`IQ_EST_CFG`)
- FE_SEL: *working* `lib/zsdr/src/zsdr_priv.h`:195; *decompile* `phy_rx_cal.o`

#### Register FE_IQE_CTRL1_REG (0x600a0450)

I/Q estimator: source, count, start and enable

| Bits | 31:21 | 20:19 | 18:17 | 16:2 | 1 | 0 |
|---|---|---|---|---|---|---|
| Field | (unknown) | FE_SRC | (unknown) | FE_COUNT | FE_START | FE_EN |

**FE_SRC** Source of the estimator's samples; the PHY calls the field `mode` and sets 2. (R/W)

**FE_COUNT** Number of samples to accumulate, minus one: the library writes `IQE_COUNT_MAX - 1` (`zsdr_priv.h`:410) and the PHY divides by num + 1 (`phy_rx_cal.c:640`); 32768 does not fit the 15-bit field. (R/W)

**FE_START** Start the accumulation (rising edge). (R/W)

**FE_EN** Enable. (R/W)

Set the count, EN, then START low and high (`phy_iq_est_enable_new()` waits 1 us between); DONE is in FE_IQE_STATUS_REG. The library's COUNT field is the PHY's NUM; the library limits it to 32768 (`IQE_COUNT_MAX`).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:196-203; *decompile* C5 `libphy.a` `phy_rx_cal.o` `phy_iq_est_enable_new()` (`IQ_EST_CTRL`)
- FE_SRC: *working* `lib/zsdr/src/zsdr_priv.h`:197; *decompile* `phy_rx_cal.o`
- FE_COUNT: *working* `lib/zsdr/src/zsdr_priv.h`:198; *decompile* `phy_rx_cal.o`
- FE_START: *working* `lib/zsdr/src/zsdr_priv.h`:199
- FE_EN: *working* `lib/zsdr/src/zsdr_priv.h`:200

<!-- svd:end -->
