<!-- svd:registers:Analog I2C block 0x63 (RF PLL) -->

### Analog I2C block 0x63 (RF PLL)

The RF PLL's VCO, its calibration and its sigma-delta modulator (SDM): the C6 splits these over two blocks, 0x62 and 0x63; the C5's libphy uses block 0x63 only (its 98 is an alias for 0x65, accessed as 101; the C5 does not use 0x62). The library does not touch the block. Tuning also writes fields not catalogued here: R7, R15 bit 7, R16 bit 6, R17 bits 1:0, R21 bits 4:0, R23 bits 7:4 and R27 (`phy_i2c.c:801-825`, `phy_rfpll.c:309`); their meaning is not clear from the code. The vendor `phy_rfpll_set_freq()` sets the frequency word as `word = ((freq << 18) + (offset << 18) / 1000) * 4/3 (above 4000 MHz) or * 3 (below), divided by the crystal in MHz (40, 26, 32 or 48), minus 0x1000000`. The word goes to R2 (most significant byte) to R5 (least). The vendor master 1 handles this block (`phy_get_i2c_hostid_()`).
Measured on the C5-Zero (2026-12-04, memory note `esp32c5-bringup.md`, not in the repository): the LO locks at 2400 to 2716 and 4734 to 5900 MHz with the full channel setup, down to 2140 with the offset call (`doc/dev/tuning-measurements.md`:95-97); the VCO runs at 3f below 4000 MHz and 4f/3 above, which puts it in 6.3 to 8.15 GHz.
Evidence: *decompile* C5 `libphy.a` `phy_i2c.o`, `phy_rfpll.o`, `phy_hw_freq.o`

#### Register RFPLL_R0 (0x63:0)

Calibration start and SDM latch

| Bits | 7:4 | 3 | 2:1 | 0 |
|---|---|---|---|---|
| Field | (unknown) | RFPLL_SDM_LATCH | (unknown) | RFPLL_CAL_START |

**RFPLL_SDM_LATCH** SDM latch. (R/W)

**RFPLL_CAL_START** Calibration start: toggled 0 then 1. (R/W)

`phy_restart_cal()` clears bit 0 and sets it again to restart the calibration; bit 3 latches the SDM word.

Evidence:

- *decompile* C5 `libphy.a` `phy_rfpll.o`
- RFPLL_SDM_LATCH: *decompile* `phy_rfpll.o`
- RFPLL_CAL_START: *decompile* `phy_rfpll.o` `phy_restart_cal()`

#### Register RFPLL_R2, RFPLL_R3, RFPLL_R4, RFPLL_R5 (0x63:2, 0x63:3, 0x63:4, 0x63:5)

SDM word, one byte

| Bits | 7:0 |
|---|---|
| Field | RFPLL_SDM_BYTE |

**RFPLL_SDM_BYTE** Byte of the SDM word. (R/W)

R2 holds sdm[3], the most significant byte, R5 sdm[0].

Evidence:

- *decompile* C5 `libphy.a` `phy_rfpll.o` `phy_rfpll_set_freq()`
- RFPLL_SDM_BYTE: *decompile* `phy_rfpll.o`

#### Register RFPLL_R6 (0x63:6)

VCO code

| Bits | 7:6 | 5:0 |
|---|---|---|
| Field | RFPLL_VCO_CODE | (unknown) |

**RFPLL_VCO_CODE** VCO code, 2 bits. (R/W)

Evidence:

- *decompile* C5 `libphy.a` `phy_rfpll.o`
- RFPLL_VCO_CODE: *decompile* `phy_rfpll.o`

#### Register RFPLL_R11 (0x63:11)

Calibrated capacitor code

| Bits | 7:0 |
|---|---|
| Field | RFPLL_CAL_CODE |

**RFPLL_CAL_CODE** Calibrated capacitor code. (RO)

127 is mid-scale. `phy_wait_rfpll_cal_end_new()` repeats the calibration while the code is 125 to 130.

Evidence:

- *decompile* C5 `libphy.a` `phy_rfpll.o`
- RFPLL_CAL_CODE: *decompile* `phy_rfpll.o`

#### Register RFPLL_R12 (0x63:12)

Lock detector

| Bits | 7:6 | 5:0 |
|---|---|---|
| Field | (unknown) | RFPLL_LOCK |

**RFPLL_LOCK** Lock detector; 32 is locked. (RO)

32 means locked.

Evidence:

- *decompile* C5 `libphy.a` `phy_rfpll.o`
- RFPLL_LOCK: *decompile* `phy_rfpll.o`

#### Register RFPLL_R19 (0x63:19)

SDM enable

| Bits | 7:2 | 1 | 0 |
|---|---|---|---|
| Field | (unknown) | RFPLL_SDM_EN_5G | RFPLL_SDM_EN_2G |

**RFPLL_SDM_EN_5G** SDM enable, 5 GHz. (R/W)

**RFPLL_SDM_EN_2G** SDM enable, 2.4 GHz. (R/W)

Bit 1 for 5 GHz, bit 0 for 2.4 GHz.

Evidence:

- *decompile* C5 `libphy.a` `phy_rfpll.o`
- RFPLL_SDM_EN_5G: *decompile* `phy_rfpll.o`
- RFPLL_SDM_EN_2G: *decompile* `phy_rfpll.o`

<!-- svd:end -->

<!-- svd:registers:Analog I2C block 0x67 (RX filter) -->

### Analog I2C block 0x67 (RX filter)

The receive low-pass filter's capacitor codes. The library reads and writes R6 and R7 (the receive bandwidth). The S3's transmit pair in this block (`BBTOP_TX_LPF_A`, `BBTOP_TX_LPF_B`) is S3-only code; librftest's `tx_cont_cfg()` writes R10 to R13 here (`raw/rf_test.c:116-160`), so a transmit role is open. The vendor `phy_get_i2c_hostid_()` sends this block to master 0. The library passes host 1 (`BBTOP_HOST`), which libphy ignores: on the C5 `rom_chip_i2c_*` are macros for libphy's `phy_chip_i2c_readReg` and `phy_i2c_writeReg` (`zsdr_priv.h`:471-475), which take the master from `phy_get_i2c_hostid_()` (`phy_i2c.c:338-345, 385-396, 475-478, 512-531`).
Not catalogued, known only as constants written at init (`phy_i2c_init1()`): R1 = 0x6f, R2 = 3, R3 = 0x44, R5 = 0x6b, R29 = 0xc2; `phy_filter_dcap_set()` also sets R29 bits 3:2 to 0 and R5 bits 6, 5 and 3.
Evidence: *working* `lib/zsdr/src/zsdr_priv.h`:183-186; *decompile* C5 `libphy.a` `phy_i2c.o`

#### Register BBTOP_R6, BBTOP_R7 (0x67:6, 0x67:7)

Receive filter capacitor code, I (R6) and Q (R7)

| Bits | 7:6 | 5:0 |
|---|---|---|
| Field | (unknown) | BBTOP_RX_LPF |

**BBTOP_RX_LPF** Capacitor code, 0 to 63 (the library's mask; the width is inferred from it). (R/W)

R6 and R7 are the pair the library writes for the receive bandwidth. libphy's comment calls R6 to R21 receive filter caps, but librftest's `tx_cont_cfg()` also writes R10 to R13 (R11 = `filter_dcap_tia_wf(rc0)`, code x 6/5; `raw/rf_test.c:111-113, 116-160`). Whether even and odd registers are I or Q, or two filter stages is not determined (`phy_11p_set()` calls them lvl_i and lvl_q). `phy_i2c_init1()` writes the PHY's filter capacitor table here (`filt_cap[0]` and `[1]`, `bbtop_r6_def`, `bbtop_r7_def`); `phy_filter_dcap_set()` rewrites them. The library keeps bits 7:6 and writes the code (`BBTOP_LPF_DCAP`, `zsdr_rx.c` `zsdr_bbtop_write_locked()`).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:183-186; `lib/zsdr/src/zsdr_rx.c`
- *decompile* C5 `libphy.a` `phy_i2c.o` (`phy_i2c_init1()`, `phy_filter_dcap_set()`), `phy_feature.o` (`phy_11p_set()`)
- BBTOP_RX_LPF: *working* `lib/zsdr/src/zsdr_priv.h`:186

#### Register BBTOP_R8, BBTOP_R9 (0x67:8, 0x67:9)

Receive filter value from the table's R12 and R13 default plus 4

| Bits | 7:0 |
|---|---|
| Field | (unknown) |

`phy_i2c_init1()` writes R8 = the R12 default clamped to 10 to 50 and R9 = the R13 default clamped to 10 to 60 (`phy_i2c.c:177-180, 236, 240`; `phy_filter_dcap_set()` does the same); `phy_11p_set(0)` adds 4 before the clamp (`phy_feature.c:479-485`).

Evidence:

- *decompile* C5 `libphy.a` `phy_i2c.o` (`phy_i2c_init1()`), `phy_basic.o` (`phy_get_data_sat()`)

#### Register BBTOP_R10, BBTOP_R11 (0x67:10, 0x67:11)

Receive filter capacitor code, copy of R6 and R7

| Bits | 7:0 |
|---|---|
| Field | (unknown) |

`phy_i2c_init1()` writes `filt_cap[0]` to R10 and `filt_cap[1]` to R11 as to R6 and R7.

Evidence:

- *decompile* C5 `libphy.a` `phy_i2c.o` (`phy_i2c_init1()`)

#### Register BBTOP_R12, BBTOP_R13 (0x67:12, 0x67:13)

Default of the receive filter value, I (R12) and Q (R13)

| Bits | 7:0 |
|---|---|
| Field | (unknown) |

`phy_i2c_init1()` writes `bbtop_r12_def` and `bbtop_r13_def`; `phy_11p_set()` writes 60 to R6 to R13 for the 802.11p mode.

Evidence:

- *decompile* C5 `libphy.a` `phy_i2c.o`, `phy_feature.o`

#### Register BBTOP_R14, BBTOP_R15, BBTOP_R16, BBTOP_R17, BBTOP_R18, BBTOP_R19, BBTOP_R20, BBTOP_R21 (0x67:14, 0x67:15, 0x67:16, 0x67:17, 0x67:18, 0x67:19, 0x67:20, 0x67:21)

Receive filter capacitor code, filt_cap[6] and [7] (R14 to R17), [4] and [5] (R18 to R21)

| Bits | 7:0 |
|---|---|
| Field | (unknown) |

R14 and R16 hold `filt_cap[6]`, R15 and R17 `filt_cap[7]`, R18 and R20 `filt_cap[4]`, R19 and R21 `filt_cap[5]`. What the pairs filter is not determined; libphy's comment calls them receive filter caps, and a transmit role is open (see the block description).

Evidence:

- *decompile* C5 `libphy.a` `phy_i2c.o` (`phy_i2c_init1()`, `phy_filter_dcap_set()`)

<!-- svd:end -->

<!-- svd:registers:Analog I2C block 0x6a (bias) -->

### Analog I2C block 0x6a (bias)

Bias and regulator codes the PLL calibration sets. The library does not touch the block. The vendor `phy_get_i2c_hostid_()` sends this block to master 1.
Evidence: *decompile* C5 `libphy.a` `phy_i2c.o`, `phy_rfpll.o`, `phy_hw_freq.o`

#### Register BIAS_R0 (0x6a:0)

VCO band code in 7:4

| Bits | 7:4 | 3:0 |
|---|---|---|
| Field | BIAS_REG_CODE | (unknown) |

**BIAS_REG_CODE** 1.1 V regulator or band code: 9 (2.4 GHz) or 12 (above 4000 MHz). (R/W)

1.1 V regulator or band code: `phy_set_freq_i2c_new()` writes 9 for 2.4 GHz and 12 above 4000 MHz to bits 7:4 (`phy_get_dreg_1p1()`, `phy_i2c.c:822, 294-297`); `phy_bias_reg_set()` writes 9 (`:662`); the bench read 9 and 12 (`esp32c5-bringup.md`, not in the repository). The uncalled `phy_freq_start_cal_5g_code()` steps 1 to 4 here (`phy_rfpll.c:353-372`). `phy_freq_get_i2c_data()` keeps bits 3:0 (`R0 & 15`) and ORs the code into 7:4 (`phy_hw_freq.c:164-181`). Initialized to 0xff.

Evidence:

- *decompile* C5 `libphy.a` `phy_i2c.o`, `phy_rfpll.o` `phy_freq_start_cal_5g_code()`, `phy_hw_freq.o`
- BIAS_REG_CODE: *decompile* `phy_i2c.o` `phy_set_freq_i2c_new()`; *measured* 2026-12-04

#### Register BIAS_R1 (0x6a:1)

Regulator setting

| Bits | 7:4 | 3:0 |
|---|---|---|
| Field | (unknown) | BIAS_DREG |

**BIAS_DREG** Regulator setting for the 5 GHz PLL. (R/W)

Bits 3:0 are the 5 GHz PLL's regulator setting (DREG, at most 15). Initialized to 0x7f.

Evidence:

- *decompile* C5 `libphy.a` `phy_i2c.o`, `phy_rfpll.o`
- BIAS_DREG: *decompile* `phy_rfpll.o`

#### Register BIAS_R3 (0x6a:3)

Power amplifier DC bias code

| Bits | 7:0 |
|---|---|
| Field | (unknown) |

Read into the PHY's `pa_dc_bias` by `phy_pa_dc_code_set()`. Initialized to 0xf. The field width is not determined.

Evidence:

- *decompile* C5 `libphy.a` `phy_i2c.o`, `phy_tx_gain.o`

<!-- svd:end -->

