<!-- svd:registers:Front end::Register FE_IQE_ACC_II_REG (0x600a0454) -->

#### Register FE_IQE_ACC_II_REG (0x600a0454)

I/Q estimator: correlation I*I

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Signed. The vendor's test code shifts the value right by 12 (`phy_test.o`).

Evidence:

- *decompile* C5 `libphy.a` `phy_rx_cal.o`; `librftest.a` `phy_test.o`, `wifi.o` (value in bits 31:9)

#### Register FE_IQE_ACC_IQ_REG (0x600a0458)

I/Q estimator: correlation I*Q

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Signed.

Evidence:

- *decompile* C5 `libphy.a` `phy_rx_cal.o`

#### Register FE_IQE_ACC_QI_REG (0x600a045c)

I/Q estimator: correlation Q*I

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Signed.

Evidence:

- *decompile* C5 `libphy.a` `phy_rx_cal.o`

#### Register FE_IQE_ACC_QQ_REG (0x600a0460)

I/Q estimator: correlation Q*Q

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Signed.

Evidence:

- *decompile* C5 `libphy.a` `phy_rx_cal.o`

#### Register FE_IQE_SUM_I_REG (0x600a0464)

I/Q estimator: sum of the I samples

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Signed. The library's `IQE_SUM_I_REG`; the PHY calls it the DC of I (`IQ_EST_DC_I`).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:204-205; *decompile* C5 `libphy.a` `phy_rx_cal.o`, `librftest.a` `wifi.o` (signed DC sums)

#### Register FE_IQE_SUM_Q_REG (0x600a0468)

I/Q estimator: sum of the Q samples

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Signed. The library's `IQE_SUM_Q_REG`; the PHY calls it the DC of Q (`IQ_EST_DC_Q`).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:204-205; *decompile* C5 `libphy.a` `phy_rx_cal.o`, `librftest.a` `wifi.o`

#### Register FE_IQE_POW_REG (0x600a046c)

I/Q estimator: power sum

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Signed power sum (`IQ_EST_PWR`). The library's `IQE_POW_REG` is a C6 define and does not apply to the C5.

Evidence:

- *decompile* C5 `libphy.a` `phy_rx_cal.o`, `librftest.a` `wifi.o`

#### Register FE_IQE_POW_I_REG (0x600a0470)

I/Q estimator: power of I

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Evidence:

- *decompile* C5 `librftest.a` `wifi.o` (`IQ_EST_PWR_I_REG`, `wifi.c:19`)

#### Register FE_IQE_POW_Q_REG (0x600a0474)

I/Q estimator: power of Q

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Evidence:

- *decompile* C5 `librftest.a` `wifi.o` (`IQ_EST_PWR_Q_REG`, `wifi.c:20`)

#### Register FE_IQE_STATUS_REG (0x600a047c)

I/Q estimator: status

| Bits | 31:17 | 16 | 15:0 |
|---|---|---|---|
| Field | (unknown) | FE_DONE | (unknown) |

**FE_DONE** The accumulation has finished. (RO)

`phy_iq_est_enable_new()` polls the done bit.

Evidence:

- *decompile* C5 `libphy.a` `phy_rx_cal.o` (`IQ_EST_STATUS`, `IQ_EST_DONE`)
- FE_DONE: *decompile* C5 `libphy.a` `phy_rx_cal.o`

#### Register FE_FORCE_REG (0x600a0890)

Force and clock enable of the transmit and receive chains

| Bits | 31:18 | 17:16 | 15:14 | 13:12 | 11:10 | 9:8 | 7:0 |
|---|---|---|---|---|---|---|---|
| Field | (unknown) | FE_TXCLK_EN | FE_RXCLK_EN | FE_B13_12 | FE_TX_FORCE | FE_RX_FORCE | (unknown) |

**FE_TXCLK_EN** Transmit clock enable: 3 on, 0 off. (R/W)

**FE_RXCLK_EN** Receive clock enable: 3 on, 0 off. (R/W)

**FE_B13_12** (unknown). Written by the vendor's test code as "txon force", and by libphy's `force_txon_mode()` (3 or 0, `phy_reg.c:2065`). (R/W)

**FE_TX_FORCE** Transmit chain force: 2, 3 and 0 are written (`force_txon()`, `phy_reg.c:2044`). (R/W)

**FE_RX_FORCE** Receive chain force: 2, 3 and 0 are written. (R/W)

`phy_force_txrx_off_new()` writes TXRX_FORCE (bits 11:8) with 8, 0xa and later 2, 0 to switch both chains off and on, one microsecond apart; `phy_close_pa()` writes TX_FORCE (2, then 0) and `phy_fe_adc_on()` RX_FORCE (2, 3, 0). `phy_set_txclk_en()` and `phy_set_rxclk_en()` write 3 or 0 to TXCLK_EN and RXCLK_EN. The vendor's test code names bits 8:9 "txon sel" and 12:13 "txon force" (`librftest.a` `phy_test.o`); this page keeps the libphy names. The values written are the evidence; what each value selects is not determined.

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_890_t`, `phy_force_txrx_off_new()`)
- *decompile* C5 `librftest.a` `phy_test.o` (`RX_CAL_CTRL_REG`)
- FE_TXCLK_EN: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_RXCLK_EN: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_B13_12: *decompile* C5 `librftest.a` `phy_test.o`
- FE_TX_FORCE: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_RX_FORCE: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_DAC_SCALE_REG (0x600a0c04)

Scale of the DAC samples

| Bits | 31:24 | 23:16 | 15:8 | 7:0 |
|---|---|---|---|---|
| Field | (unknown) | FE_DAC_SCALE_I | FE_DAC_SCALE_Q | (unknown) |

**FE_DAC_SCALE_I** Scale of I. (R/W)

**FE_DAC_SCALE_Q** Scale of Q. (R/W)

The level is the sample amplitude times this scale; the PHY leaves 0xff (`phy_dac_scale_set(1)` from `phy_fe_reg_init()`, the tone stop; `phy_reg.c:1392-1398, 1761, 2167`), and `zsdr_replay` uses 15 unless told otherwise (`SCALE_DEFAULT`, `zsdr_replay.c:52-53`; measured 2026-10-15). `phy_dac_scale_set()` writes both bytes. The library's `DAC_SCALE_M` covers bits 23:8, the two fields below.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:227-228; *decompile* C5 `libphy.a` `phy_reg.o` (`FE_C04_t`)
- *measured* bench 2026-10-15, memory note `c5-tx-replay.md` (not in the repository)
- FE_DAC_SCALE_I: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_DAC_SCALE_Q: *decompile* C5 `libphy.a` `phy_reg.o`

#### Register FE_TXDC_REG (0x600a0c08)

Transmit DC value, inject and I/Q swap

| Bits | 31:27 | 26 | 25 | 24:20 | 19:0 |
|---|---|---|---|---|---|
| Field | (unknown) | FE_INJECT | FE_SWAP | (unknown) | FE_IQ |

**FE_INJECT** Inject the DC value. (R/W)

**FE_SWAP** I/Q swap (`phy_iq_swap_set()`). (R/W)

**FE_IQ** The DC value, 10 bits each: I in 9:0, Q in 19:10. (R/W)

With INJECT the DC value adds to the DAC samples. The library writes I to bits 9:0 and Q to bits 19:10 (upstream's layout, `zsdr_priv.h`:206, 214). A store takes 15 cycles and a load 18. A CPU loop paced by polling a timer needs 177 cycles a sample, a ceiling of 1.35 MS/s, and stalls up to 36 us; a tight loop is exact up to 8 MS/s and stalls 3 to 6 us (measured 2026-10-15). `phy_iq_swap_set()` clears bit 25 on 5 GHz and sets bits 26:25 on 2.4 GHz: bit 25 is the PHY's I/Q swap, bit 26 is the library's INJECT.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:209-211; *decompile* C5 `libphy.a` `phy_reg.o` (`phy_iq_swap_set()`, `FE_C08_t`)
- *measured* bench 2026-10-15, memory note `c5-tx-replay.md` (not in the repository)
- FE_INJECT: *working* `lib/zsdr/src/zsdr_priv.h`:211
- FE_SWAP: *decompile* C5 `libphy.a` `phy_reg.o`
- FE_IQ: *working* `lib/zsdr/src/zsdr_priv.h`:210

#### Register FE_TXIQ_REG (0x600a0c0c)

Transmit I/Q correction

| Bits | 31:15 | 14 | 13 | 12:6 | 5:0 |
|---|---|---|---|---|---|
| Field | (unknown) | FE_ENABLE | FE_FORCE | FE_TXIQ_PHASE | FE_TXIQ_GAIN |

**FE_ENABLE** Cleared while the forced values apply and set again after the calibration (the vendor test code writes it as force_en == 0). (R/W)

**FE_FORCE** Force the correction values; set during calibration. (R/W)

**FE_TXIQ_PHASE** Transmit I/Q phase correction, 7 bits signed. (R/W)

**FE_TXIQ_GAIN** Transmit I/Q gain correction. (R/W)

The gain is bits 5:0 and the phase bits 12:6 (7 bits, signed). The transmit I/Q calibration sets bit 13 and clears bit 14, then sets bit 14 again at the end (`phy_tx_cal.c:611-612, 643`); the forced values apply with bit 13 set and bit 14 clear. librftest writes bit 14 = (force_en == 0) (`raw/phy_test.c:341`).

Evidence:

- *decompile* C5 `libphy.a` `phy_reg.o` (`FE_C0C_t`); *decompile* C5 `libphy.a` `phy_tx_cal.o` (`fe_txiq_reg_t`)
- FE_ENABLE: *decompile* C5 `libphy.a` `phy_tx_cal.o` (`phy_tx_cal.c:611-612, 643`), `librftest.a` `phy_test.o` (`raw/phy_test.c:341`)
- FE_FORCE: *decompile* C5 `libphy.a` `phy_tx_cal.o`
- FE_TXIQ_PHASE: *decompile* C5 `libphy.a` `phy_reg.o` (`phy_reg.c:1694`), `librftest.a` `phy_test.o` (`raw/phy_test.c:343`)
- FE_TXIQ_GAIN: *decompile* C5 `libphy.a` `phy_reg.o`

<!-- svd:end -->

