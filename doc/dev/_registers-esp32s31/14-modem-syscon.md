<!-- svd:registers:Modem syscon: dump clocks and resets -->

### Modem syscon: dump clocks and resets

The modem system control block, DR_REG_MODEM_SYSCON_BASE in the HAL's `reg_base.h`, documented
in `modem_syscon_reg.h`; the names and fields here are the HAL's. `dump_regs()` sets the clock
enables, the dump engine's force-on and the clock domains' power state maps, and pulses the dump
engine reset. The library's own macro names for these words (DUMP_CLK_FORCE0, DUMP_CLK_FORCE1,
DUMP_CLK_DIV, DUMP_CLK_UPD and DUMP_CLK_FORCE2 in `zsdr_s31.c`) are misnomers: they are the
enable, force-on, power state, reset and second enable words. Nothing here may touch ROM data,
the PHY or the scheduler while it is written: the engine owns the group meanwhile. Rewrites of
the enables mid-stream (identity rewrites, bit clears) never moved the 136 TU freeze (see
[Wi-Fi MAC](#wi-fi-mac)); the reset pulse stopped the dump engine.
Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:38-59, `lib/zsdr/src/zsdr_s31.c`:414-436
Evidence: *upstream* `modules/hal/espressif/components/soc/esp32s31/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_CLK_CONF_REG (0x20109c04)

Clock enables of the modem blocks

| Bits | 31 | 30 | 29 | 28 | 27 | 26 | 25 | 24 | 23 | 22 | 21 | 20:13 | 12 | 11 | 10 | 9 | 8:1 | 0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Field | MODEM_SYSCON_CLK_DATA_DUMP_EN | MODEM_SYSCON_CLK_BLE_TIMER_EN | MODEM_SYSCON_CLK_MODEM_SEC_EN | MODEM_SYSCON_CLK_MODEM_SEC_APB_EN | MODEM_SYSCON_CLK_MODEM_SEC_BAH_EN | MODEM_SYSCON_CLK_MODEM_SEC_CCM_EN | MODEM_SYSCON_CLK_MODEM_SEC_ECB_EN | MODEM_SYSCON_CLK_ZBMAC_EN | MODEM_SYSCON_CLK_ZB_APB_EN | MODEM_SYSCON_CLK_ETM_EN | MODEM_SYSCON_DATA_DUMP_MUX | (unknown) | MODEM_SYSCON_CLK_I2C_MST_SEL_160M | MODEM_SYSCON_CLK_PWDET_ADC_INV_ENA | MODEM_SYSCON_CLK_RX_ADC_INV_ENA | MODEM_SYSCON_CLK_TX_DAC_INV_ENA | MODEM_SYSCON_PWDET_CLK_DIV_NUM | MODEM_SYSCON_PWDET_SAR_CLOCK_ENA |

**MODEM_SYSCON_CLK_DATA_DUMP_EN** Clock of the data dump engine. (R/W)

**MODEM_SYSCON_CLK_BLE_TIMER_EN** Clock of the BLE timer. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_EN** Clock of the modem security block. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_APB_EN** APB clock of the modem security block. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_BAH_EN** Clock of the security block BAH engine. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_CCM_EN** Clock of the security block CCM engine. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_ECB_EN** Clock of the security block ECB engine. (R/W)

**MODEM_SYSCON_CLK_ZBMAC_EN** Clock of the 802.15.4 MAC. (R/W)

**MODEM_SYSCON_CLK_ZB_APB_EN** APB clock of the 802.15.4 block. (R/W)

**MODEM_SYSCON_CLK_ETM_EN** Clock of the event task matrix. (R/W)

**MODEM_SYSCON_DATA_DUMP_MUX** Data dump clock mux. (R/W)

**MODEM_SYSCON_CLK_I2C_MST_SEL_160M** I2C master clock select, 160 MHz. (R/W)

**MODEM_SYSCON_CLK_PWDET_ADC_INV_ENA** Inverts the power detector ADC clock. (R/W)

**MODEM_SYSCON_CLK_RX_ADC_INV_ENA** Inverts the receive ADC clock. (R/W)

**MODEM_SYSCON_CLK_TX_DAC_INV_ENA** Inverts the transmit DAC clock. (R/W)

**MODEM_SYSCON_PWDET_CLK_DIV_NUM** Divider of the power detector clock. (R/W)

**MODEM_SYSCON_PWDET_SAR_CLOCK_ENA** Enable of the power detector SAR clock. (R/W)

The library writes 0xffffffff, which sets every documented enable including CLK_DATA_DUMP_EN. Reads
0xffe01fff in both states; bits 20:13 stay 0 and are not in the HAL header. Clearing bit 0, or bits
30, 24 and 22 (BLE timer, 802.15.4 MAC, ETM), mid-stream changed nothing about the 136 TU freeze.
The library calls this DUMP_CLK_FORCE0 in its macros, a misnomer: it is the enable word.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:52, Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:419
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)
- *upstream* `modules/hal/espressif/components/soc/esp32s31/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_CLK_CONF_FORCE_ON_REG (0x20109c08)

Force-on of the modem clocks

| Bits | 31 | 30:28 | 27:10 | 9:0 |
|---|---|---|---|---|
| Field | MODEM_SYSCON_CLK_DATA_DUMP_FO | (documented) | (unknown) | (documented) |

**MODEM_SYSCON_CLK_DATA_DUMP_FO** Forces the dump engine clock on. Set by `dump_regs()`. (R/W)

The library sets bit 31 (CLK_DATA_DUMP_FO), forcing the dump engine clock on; the register reads
0x80000000 in both states. Its macro name is DUMP_CLK_FORCE1, a misnomer. Writing 0x8000001f mid-stream changed nothing
(2026-12-19): clock gating is ruled out as the freeze's cause.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:53, Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:422
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)
- *upstream* `modules/hal/espressif/components/soc/esp32s31/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_CLK_CONF_POWER_ST_REG (0x20109c0c)

Power state maps of the clock domains

| Bits | 31:28 | 27:24 | 23:20 | 19:16 | 15:12 | 11:8 | 7:0 |
|---|---|---|---|---|---|---|---|
| Field | MODEM_SYSCON_CLK_MODEM_APB_ST_MAP | MODEM_SYSCON_CLK_MODEM_PERI_ST_MAP | MODEM_SYSCON_CLK_WIFI_ST_MAP | MODEM_SYSCON_CLK_BT_ST_MAP | MODEM_SYSCON_CLK_FE_ST_MAP | MODEM_SYSCON_CLK_ZB_ST_MAP | (unknown) |

**MODEM_SYSCON_CLK_MODEM_APB_ST_MAP** Power state map nibble of the modem APB clock. (R/W)

**MODEM_SYSCON_CLK_MODEM_PERI_ST_MAP** Power state map nibble of this clock domain. (R/W)

**MODEM_SYSCON_CLK_WIFI_ST_MAP** Power state map nibble of this clock domain. (R/W)

**MODEM_SYSCON_CLK_BT_ST_MAP** Power state map nibble of this clock domain. (R/W)

**MODEM_SYSCON_CLK_FE_ST_MAP** Power state map nibble of this clock domain. (R/W)

**MODEM_SYSCON_CLK_ZB_ST_MAP** Power state map nibble of this clock domain. (R/W)

Six nibbles that map each clock domain to a power state; this is not a divider. The library
replaces bits 31:24 and 15:12 with 0x44004000 (mask 0xff00f000), so the modem APB, modem peripheral
and FE nibbles. Reads 0x44644400 in both states. Its macro name is DUMP_CLK_DIV, a misnomer.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:54-56, Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:424-427
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)
- *upstream* `modules/hal/espressif/components/soc/esp32s31/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_MODEM_RST_CONF_REG (0x20109c10)

Resets of the modem blocks

| Bits | 31 | 30 | 29 | 28 | 27 | 26 | 25 | 24 | 23 | 22 | 21 | 20 | 19 | 18 | 17 | 16 | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7:0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Field | MODEM_SYSCON_RST_DATA_DUMP | MODEM_SYSCON_RST_BLE_TIMER | MODEM_SYSCON_RST_MODEM_SEC | (unknown) | MODEM_SYSCON_RST_MODEM_BAH | MODEM_SYSCON_RST_MODEM_CCM | MODEM_SYSCON_RST_MODEM_ECB | MODEM_SYSCON_RST_ZBMAC | MODEM_SYSCON_RST_ZBMAC_APB | MODEM_SYSCON_RST_ETM | (unknown) | MODEM_SYSCON_RST_COEX_BTMAC | MODEM_SYSCON_RST_COEX_BTMAC_APB | MODEM_SYSCON_RST_BTBB | MODEM_SYSCON_RST_BTBB_APB | MODEM_SYSCON_RST_BTMAC | MODEM_SYSCON_RST_BTMAC_APB | MODEM_SYSCON_RST_FE | MODEM_SYSCON_RST_FE_AHB | MODEM_SYSCON_RST_FE_ADC | MODEM_SYSCON_RST_FE_DAC | MODEM_SYSCON_RST_FE_PWDET_ADC | MODEM_SYSCON_RST_WIFIMAC | MODEM_SYSCON_RST_WIFIBB | (unknown) |

**MODEM_SYSCON_RST_DATA_DUMP** Reset of the data dump engine. Pulsed mid-stream it corrupts the data (Q 0, I in steps of 16). (R/W)

**MODEM_SYSCON_RST_BLE_TIMER** Reset of the BLE timer. (R/W)

**MODEM_SYSCON_RST_MODEM_SEC** Reset of the modem security block. (R/W)

**MODEM_SYSCON_RST_MODEM_BAH** Reset of the security block BAH engine. (R/W)

**MODEM_SYSCON_RST_MODEM_CCM** Reset of the security block CCM engine. (R/W)

**MODEM_SYSCON_RST_MODEM_ECB** Reset of the security block ECB engine. (R/W)

**MODEM_SYSCON_RST_ZBMAC** Reset of the 802.15.4 MAC. (R/W)

**MODEM_SYSCON_RST_ZBMAC_APB** Reset of the 802.15.4 MAC APB interface. (R/W)

**MODEM_SYSCON_RST_ETM** Reset of the event task matrix. (R/W)

**MODEM_SYSCON_RST_COEX_BTMAC** Reset of the coexistence BT MAC. (R/W)

**MODEM_SYSCON_RST_COEX_BTMAC_APB** Reset of the coexistence BT MAC APB interface. (R/W)

**MODEM_SYSCON_RST_BTBB** Reset of the BT baseband. (R/W)

**MODEM_SYSCON_RST_BTBB_APB** Reset of the BT baseband APB interface. (R/W)

**MODEM_SYSCON_RST_BTMAC** Reset of the BT MAC. (R/W)

**MODEM_SYSCON_RST_BTMAC_APB** Reset of the BT MAC APB interface. (R/W)

**MODEM_SYSCON_RST_FE** Reset of the front end. (R/W)

**MODEM_SYSCON_RST_FE_AHB** Reset of the front end AHB interface. (R/W)

**MODEM_SYSCON_RST_FE_ADC** Reset of the front end ADC. Pulsed mid-stream it makes one extra -16-16j marker sample (the ADC path restarts) and keeps the freeze phase. (R/W)

**MODEM_SYSCON_RST_FE_DAC** Reset of the front end DAC. (R/W)

**MODEM_SYSCON_RST_FE_PWDET_ADC** Reset of the front end power detector ADC. (R/W)

**MODEM_SYSCON_RST_WIFIMAC** Reset of the Wi-Fi MAC. Pulsed mid-stream the RX data goes constant (1+3j) and the markers stop; a new stream start recovers both on the old grid. (R/W)

**MODEM_SYSCON_RST_WIFIBB** Reset of the Wi-Fi baseband. Pulsed mid-stream it re-arms the BB watchdog (the freeze timer): the data is 0 for 1.59 s, then resumes and the first freeze comes exactly 139.27 ms after it (3 of 3), so a periodic reset is no cure. (R/W)

Bit 31 resets the dump engine. `dump_regs()` sets it then clears it, before the engine is set up.
Pulsed mid-stream it cleared DUMP_CTRL_REG and left RUN 0 (the engine stopped; the 136 TU freezes
went on), so it is no harmless strobe. The register reads 0. The library calls it DUMP_CLK_UPD, a
misnomer. The other bits reset the blocks named; the library writes none of them.
Mid-stream pulses of single bits (UART `devmem`, 4 MS/s, 2210 MHz, gain 70, 2026-12-19) never moved the phase of
the freeze grid for BLE_TIMER, MODEM_SEC, BAH, CCM, ECB, ZBMAC, ZBMAC_APB, ETM, COEX_BTMAC_APB, BTBB(_APB) and
BTMAC(_APB); COEX_BTMAC moved it once in six pulses (+88.6 ms), never reproduced. FE_AHB, FE_DAC and
FE_PWDET_ADC had no effect. FE moves the phase but kills the data. See the field notes for DATA_DUMP, FE_ADC,
WIFIMAC and WIFIBB.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:57, Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:426-427
- *measured* bench 2026-12-19 (JTAG), tmp/web-rx80/regbatch.sh (not in the repository)
- *upstream* `modules/hal/espressif/components/soc/esp32s31/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_CLK_CONF1_REG (0x20109c14)

More clock enables

| Bits | 31:22 | 21 | 20 | 19 | 18 | 17 | 16 | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7:0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Field | (unknown) | MODEM_SYSCON_CLK_FE_DAC_EN | MODEM_SYSCON_CLK_FE_ADC_EN | MODEM_SYSCON_CLK_FE_PWDET_ADC_EN | MODEM_SYSCON_CLK_BTMAC_EN | MODEM_SYSCON_CLK_BTBB_EN | MODEM_SYSCON_CLK_BT_APB_EN | MODEM_SYSCON_CLK_FE_APB_EN | MODEM_SYSCON_CLK_FE_160M_EN | MODEM_SYSCON_CLK_FE_80M_EN | MODEM_SYSCON_CLK_FE_40M_EN | MODEM_SYSCON_CLK_FE_20M_EN | MODEM_SYSCON_CLK_WIFI_APB_EN | MODEM_SYSCON_CLK_WIFIMAC_EN | MODEM_SYSCON_CLK_WIFIBB_160X1_EN | (unknown) |

**MODEM_SYSCON_CLK_FE_DAC_EN** Front end DAC clock. (R/W)

**MODEM_SYSCON_CLK_FE_ADC_EN** Front end ADC clock. (R/W)

**MODEM_SYSCON_CLK_FE_PWDET_ADC_EN** Front end power detector ADC clock. (R/W)

**MODEM_SYSCON_CLK_BTMAC_EN** BT MAC clock. (R/W)

**MODEM_SYSCON_CLK_BTBB_EN** BT baseband clock. (R/W)

**MODEM_SYSCON_CLK_BT_APB_EN** BT APB clock. (R/W)

**MODEM_SYSCON_CLK_FE_APB_EN** Front end APB clock. (R/W)

**MODEM_SYSCON_CLK_FE_160M_EN** Front end 160 MHz clock. (R/W)

**MODEM_SYSCON_CLK_FE_80M_EN** Front end 80 MHz clock. (R/W)

**MODEM_SYSCON_CLK_FE_40M_EN** Front end 40 MHz clock. (R/W)

**MODEM_SYSCON_CLK_FE_20M_EN** Front end 20 MHz clock. (R/W)

**MODEM_SYSCON_CLK_WIFI_APB_EN** Wi-Fi APB clock. (R/W)

**MODEM_SYSCON_CLK_WIFIMAC_EN** Wi-Fi MAC clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_160X1_EN** Wi-Fi baseband 160 MHz clock. (R/W)

The library sets bits 15, 14, 13 and 10 (FE_APB_EN, FE_160M_EN, FE_80M_EN, WIFI_APB_EN; mask
0xe400). Reads 0x0038e7ff in both states (bits 18:16, the BT MAC, BT baseband and BT APB clocks, are off, so the BT blocks cannot run the freeze timer). Its macro name is DUMP_CLK_FORCE2, a misnomer.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:58-59, Evidence: *working* `lib/zsdr/src/zsdr_s31.c`:423
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)
- *upstream* `modules/hal/espressif/components/soc/esp32s31/include/modem/modem_syscon_reg.h`

<!-- svd:end -->

