<!-- svd:registers:Modem syscon: dump clocks and resets -->

### Modem syscon: dump clocks and resets

The modem system control block, DR_REG_MODEM_SYSCON_BASE in the HAL's `reg_base.h` (modem/), documented in `modem_syscon_reg.h`; the names and fields here are the HAL's. Only the registers the dump and the radio's clocks use are listed: the clock enables, the force-on word, the reset word and the second enable word. The library's own name for the first one, DUMP_CLK_FORCE_REG (0x600a9c04), is a misnomer: it is MODEM_SYSCON_CLK_CONF_REG, the enable word, as on the S31. The library writes 0xffffffff to it in `zsdr_dump_arm()`, which sets every documented enable and clears nothing; the vendor `adctrig()` writes the same. The library has no define for the reset word or the second enable word.
The C6's reset word is at 0x600a9810; the C5's is at 0x600a9c10 (`doc/dev/_chips/01-s3-c6-c5.md` is C6-anchored there).
Evidence: `lib/zsdr/src/zsdr_priv.h`:162; *upstream* `modules/hal/espressif/components/soc/esp32c5/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_CLK_CONF_REG (0x600a9c04)

Clock enables of the modem blocks

| Bits | 31 | 30 | 29 | 28 | 27 | 26 | 25 | 24 | 23 | 22 | 21 | 20:13 | 12 | 11 | 10 | 9 | 8:1 | 0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Field | MODEM_SYSCON_CLK_DATA_DUMP_EN | MODEM_SYSCON_CLK_BLE_TIMER_EN | MODEM_SYSCON_CLK_MODEM_SEC_EN | MODEM_SYSCON_CLK_MODEM_SEC_APB_EN | MODEM_SYSCON_CLK_MODEM_SEC_BAH_EN | MODEM_SYSCON_CLK_MODEM_SEC_CCM_EN | MODEM_SYSCON_CLK_MODEM_SEC_ECB_EN | MODEM_SYSCON_CLK_ZBMAC_EN | MODEM_SYSCON_CLK_ZB_APB_EN | MODEM_SYSCON_CLK_ETM_EN | MODEM_SYSCON_CLK_DATA_DUMP_MUX | (unknown) | MODEM_SYSCON_CLK_I2C_MST_SEL_160M | MODEM_SYSCON_CLK_PWDET_ADC_INV_ENA | MODEM_SYSCON_CLK_RX_ADC_INV_ENA | MODEM_SYSCON_CLK_TX_DAC_INV_ENA | MODEM_SYSCON_PWDET_CLK_DIV_NUM | MODEM_SYSCON_PWDET_SAR_CLOCK_ENA |

**MODEM_SYSCON_CLK_DATA_DUMP_EN** Clock of the data dump engine. (R/W)

**MODEM_SYSCON_CLK_BLE_TIMER_EN** Clock of the BLE timer. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_EN** Clock of the modem security block. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_APB_EN** APB clock of the modem security block. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_BAH_EN** Clock of the security block's BAH unit. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_CCM_EN** Clock of the security block's CCM unit. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_ECB_EN** Clock of the security block's ECB unit. (R/W)

**MODEM_SYSCON_CLK_ZBMAC_EN** Clock of the 802.15.4 MAC. (R/W)

**MODEM_SYSCON_CLK_ZB_APB_EN** APB clock of the 802.15.4 MAC. (R/W)

**MODEM_SYSCON_CLK_ETM_EN** Clock of the event task matrix. (R/W)

**MODEM_SYSCON_CLK_DATA_DUMP_MUX** Selects the data dump engine's clock source (HAL default 1). The vendor `adctrig()` clears it for the BLE receiver dump only. (R/W)

**MODEM_SYSCON_CLK_I2C_MST_SEL_160M** Selects 160 MHz for the analog I2C master. (R/W)

**MODEM_SYSCON_CLK_PWDET_ADC_INV_ENA** Inverts the power detector ADC clock. (R/W)

**MODEM_SYSCON_CLK_RX_ADC_INV_ENA** Inverts the receive ADC clock. (R/W)

**MODEM_SYSCON_CLK_TX_DAC_INV_ENA** Inverts the transmit DAC clock. (R/W)

**MODEM_SYSCON_PWDET_CLK_DIV_NUM** Divider of the power detector's clock (HAL default 1). (R/W)

**MODEM_SYSCON_PWDET_SAR_CLOCK_ENA** Clock of the power detector's SAR ADC. (R/W)

The library writes 0xffffffff (`DUMP_CLK_FORCE_REG`). The vendor `adctrig()` writes 0xffffffff too, and clears bit 21 (`&= 0xffdfffff`) in its BLE receiver mode only. Measured on the C5-Zero: on the diag bus the I/Q stays with this write left out (`doc/dev/ring-measurements.md`); whether a burst into the SRAM needs it is not measured.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:162; `lib/zsdr/src/zsdr_rx.c` `zsdr_dump_arm()`
- *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- *upstream* `modules/hal/espressif/components/soc/esp32c5/include/modem/modem_syscon_reg.h`
- *measured* `doc/dev/ring-measurements.md` (C5 diagnostic-bus ring)

#### Register MODEM_SYSCON_CLK_CONF_FORCE_ON_REG (0x600a9c08)

Force-on of the modem blocks' clocks

| Bits | 31 | 30 | 29 | 28 | 27:10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Field | MODEM_SYSCON_CLK_DATA_DUMP_FO | MODEM_SYSCON_CLK_BLE_TIMER_FO | MODEM_SYSCON_CLK_MODEM_SEC_FO | MODEM_SYSCON_CLK_ETM_FO | (unknown) | MODEM_SYSCON_CLK_ZBMAC_APB_FO | MODEM_SYSCON_CLK_ZBMAC_FO | MODEM_SYSCON_CLK_BT_APB_FO | MODEM_SYSCON_CLK_BTMAC_FO | MODEM_SYSCON_CLK_BTBB_FO | MODEM_SYSCON_CLK_FE_APB_FO | MODEM_SYSCON_CLK_FE_FO | MODEM_SYSCON_CLK_WIFI_APB_FO | MODEM_SYSCON_CLK_WIFIMAC_FO | MODEM_SYSCON_CLK_WIFIBB_FO |

**MODEM_SYSCON_CLK_DATA_DUMP_FO** Data dump engine clock forced on. (R/W)

**MODEM_SYSCON_CLK_BLE_TIMER_FO** BLE timer clock forced on. (R/W)

**MODEM_SYSCON_CLK_MODEM_SEC_FO** Modem security clock forced on. (R/W)

**MODEM_SYSCON_CLK_ETM_FO** Event task matrix clock forced on. (R/W)

**MODEM_SYSCON_CLK_ZBMAC_APB_FO** 802.15.4 MAC APB clock forced on. (R/W)

**MODEM_SYSCON_CLK_ZBMAC_FO** 802.15.4 MAC clock forced on. (R/W)

**MODEM_SYSCON_CLK_BT_APB_FO** Bluetooth APB clock forced on. (R/W)

**MODEM_SYSCON_CLK_BTMAC_FO** Bluetooth MAC clock forced on. (R/W)

**MODEM_SYSCON_CLK_BTBB_FO** Bluetooth baseband clock forced on. (R/W)

**MODEM_SYSCON_CLK_FE_APB_FO** Front end APB clock forced on. (R/W)

**MODEM_SYSCON_CLK_FE_FO** Front end clock forced on. (R/W)

**MODEM_SYSCON_CLK_WIFI_APB_FO** Wi-Fi APB clock forced on. (R/W)

**MODEM_SYSCON_CLK_WIFIMAC_FO** Wi-Fi MAC clock forced on. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_FO** Wi-Fi baseband clock forced on. (R/W)

The library does not write it.

Evidence:

- *upstream* `modules/hal/espressif/components/soc/esp32c5/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_MODEM_RST_CONF_REG (0x600a9c10)

Resets of the modem blocks

| Bits | 31 | 30 | 29 | 28 | 27 | 26 | 25 | 24 | 23 | 22 | 21:19 | 18 | 17 | 16 | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7:0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Field | MODEM_SYSCON_RST_DATA_DUMP | MODEM_SYSCON_RST_BLE_TIMER | MODEM_SYSCON_RST_MODEM_SEC | (unknown) | MODEM_SYSCON_RST_MODEM_BAH | MODEM_SYSCON_RST_MODEM_CCM | MODEM_SYSCON_RST_MODEM_ECB | MODEM_SYSCON_RST_ZBMAC | MODEM_SYSCON_RST_ZBMAC_APB | MODEM_SYSCON_RST_ETM | (unknown) | MODEM_SYSCON_RST_BTBB | MODEM_SYSCON_RST_BTBB_APB | MODEM_SYSCON_RST_BTMAC | MODEM_SYSCON_RST_BTMAC_APB | MODEM_SYSCON_RST_FE | MODEM_SYSCON_RST_FE_AHB | MODEM_SYSCON_RST_FE_ADC | MODEM_SYSCON_RST_FE_DAC | MODEM_SYSCON_RST_FE_PWDET_ADC | MODEM_SYSCON_RST_WIFIMAC | MODEM_SYSCON_RST_WIFIBB | (unknown) |

**MODEM_SYSCON_RST_DATA_DUMP** Resets the data dump engine. (R/W)

**MODEM_SYSCON_RST_BLE_TIMER** Resets the BLE timer. (R/W)

**MODEM_SYSCON_RST_MODEM_SEC** Resets the modem security block. (R/W)

**MODEM_SYSCON_RST_MODEM_BAH** Resets the BAH unit. (R/W)

**MODEM_SYSCON_RST_MODEM_CCM** Resets the CCM unit. (R/W)

**MODEM_SYSCON_RST_MODEM_ECB** Resets the ECB unit. (R/W)

**MODEM_SYSCON_RST_ZBMAC** Resets the 802.15.4 MAC. (R/W)

**MODEM_SYSCON_RST_ZBMAC_APB** Resets the 802.15.4 MAC's APB interface. (R/W)

**MODEM_SYSCON_RST_ETM** Resets the event task matrix. (R/W)

**MODEM_SYSCON_RST_BTBB** Resets the Bluetooth baseband. (R/W)

**MODEM_SYSCON_RST_BTBB_APB** Resets the Bluetooth baseband's APB interface. (R/W)

**MODEM_SYSCON_RST_BTMAC** Resets the Bluetooth MAC. (R/W)

**MODEM_SYSCON_RST_BTMAC_APB** Resets the Bluetooth MAC's APB interface. (R/W)

**MODEM_SYSCON_RST_FE** Resets the front end. (R/W)

**MODEM_SYSCON_RST_FE_AHB** Resets the front end's AHB interface. (R/W)

**MODEM_SYSCON_RST_FE_ADC** Resets the front end's ADC. (R/W)

**MODEM_SYSCON_RST_FE_DAC** Resets the front end's DAC. (R/W)

**MODEM_SYSCON_RST_FE_PWDET_ADC** Resets the power detector ADC. (R/W)

**MODEM_SYSCON_RST_WIFIMAC** Resets the Wi-Fi MAC. (R/W)

**MODEM_SYSCON_RST_WIFIBB** Resets the Wi-Fi baseband. (R/W)

The library does not write it. The C6's equivalent is at 0x600a9810.

Evidence:

- *upstream* `modules/hal/espressif/components/soc/esp32c5/include/modem/modem_syscon_reg.h`

#### Register MODEM_SYSCON_CLK_CONF1_REG (0x600a9c14)

Clock enables of the front end, the Bluetooth blocks and the Wi-Fi baseband

| Bits | 31:22 | 21 | 20 | 19 | 18 | 17 | 16 | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Field | (unknown) | MODEM_SYSCON_CLK_FE_DAC_EN | MODEM_SYSCON_CLK_FE_ADC_EN | MODEM_SYSCON_CLK_FE_PWDET_ADC_EN | MODEM_SYSCON_CLK_BTMAC_EN | MODEM_SYSCON_CLK_BTBB_EN | MODEM_SYSCON_CLK_BT_APB_EN | MODEM_SYSCON_CLK_FE_APB_EN | MODEM_SYSCON_CLK_FE_160M_EN | MODEM_SYSCON_CLK_FE_80M_EN | MODEM_SYSCON_CLK_FE_40M_EN | MODEM_SYSCON_CLK_FE_20M_EN | MODEM_SYSCON_CLK_WIFI_APB_EN | MODEM_SYSCON_CLK_WIFIMAC_EN | MODEM_SYSCON_CLK_WIFIBB_160X1_EN | MODEM_SYSCON_CLK_WIFIBB_80X1_EN | MODEM_SYSCON_CLK_WIFIBB_40X1_EN | MODEM_SYSCON_CLK_WIFIBB_80X_EN | MODEM_SYSCON_CLK_WIFIBB_40X_EN | MODEM_SYSCON_CLK_WIFIBB_80M_EN | MODEM_SYSCON_CLK_WIFIBB_44M_EN | MODEM_SYSCON_CLK_WIFIBB_40M_EN | MODEM_SYSCON_CLK_WIFIBB_22M_EN |

**MODEM_SYSCON_CLK_FE_DAC_EN** Front end DAC clock. (R/W)

**MODEM_SYSCON_CLK_FE_ADC_EN** Front end ADC clock. (R/W)

**MODEM_SYSCON_CLK_FE_PWDET_ADC_EN** Power detector ADC clock. (R/W)

**MODEM_SYSCON_CLK_BTMAC_EN** Bluetooth MAC clock. (R/W)

**MODEM_SYSCON_CLK_BTBB_EN** Bluetooth baseband clock. (R/W)

**MODEM_SYSCON_CLK_BT_APB_EN** Bluetooth APB clock. (R/W)

**MODEM_SYSCON_CLK_FE_APB_EN** Front end APB clock. (R/W)

**MODEM_SYSCON_CLK_FE_160M_EN** Front end 160 MHz clock. (R/W)

**MODEM_SYSCON_CLK_FE_80M_EN** Front end 80 MHz clock. (R/W)

**MODEM_SYSCON_CLK_FE_40M_EN** Front end 40 MHz clock. (R/W)

**MODEM_SYSCON_CLK_FE_20M_EN** Front end 20 MHz clock. (R/W)

**MODEM_SYSCON_CLK_WIFI_APB_EN** Wi-Fi APB clock. (R/W)

**MODEM_SYSCON_CLK_WIFIMAC_EN** Wi-Fi MAC clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_160X1_EN** Wi-Fi baseband 160X1 clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_80X1_EN** Wi-Fi baseband 80X1 clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_40X1_EN** Wi-Fi baseband 40X1 clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_80X_EN** Wi-Fi baseband 80X clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_40X_EN** Wi-Fi baseband 40X clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_80M_EN** Wi-Fi baseband 80 MHz clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_44M_EN** Wi-Fi baseband 44 MHz clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_40M_EN** Wi-Fi baseband 40 MHz clock. (R/W)

**MODEM_SYSCON_CLK_WIFIBB_22M_EN** Wi-Fi baseband 22 MHz clock. (R/W)

The library does not write it. The HAL lists all 22 bits.

Evidence:

- *upstream* `modules/hal/espressif/components/soc/esp32c5/include/modem/modem_syscon_reg.h`

<!-- svd:end -->

<!-- svd:registers:HP system: dump memory ownership -->

### HP system: dump memory ownership

The HP system block's SRAM usage register decides whether the CPU or the MAC dump engine owns each 128 KiB block (`zsdr_priv.h`:169, 174; `doc/dev/sample-memory.md`:37) of the HP SRAM. The library names the register `DUMP_USAGE_REG` (= HP_SYSTEM_SRAM_USAGE_CONF_REG) and its fields `DUMP_USAGE_M`, `DUMP_USAGE_S` and `DUMP_USAGE_ALLOC` (= HP_SYSTEM_MAC_DUMP_ALLOC). The names and fields are the HAL's, which documents them as above.
Evidence: `lib/zsdr/src/zsdr_priv.h`:173-180; *upstream* `modules/hal/espressif/components/soc/esp32c5/register/soc/hp_system_reg.h`:53-78

#### Register HP_SYSTEM_SRAM_USAGE_CONF_REG (0x60095004)

HP memory usage configuration

| Bits | 31:17 | 16 | 15:12 | 11:8 | 7:1 | 0 |
|---|---|---|---|---|---|---|
| Field | (unknown) | HP_SYSTEM_MAC_DUMP_ALLOC | (unknown) | HP_SYSTEM_SRAM_USAGE | (unknown) | HP_SYSTEM_CACHE_USAGE |

**HP_SYSTEM_MAC_DUMP_ALLOC** Adds a 64 KiB offset to the dump engine's address (HAL). The library sets it, which puts the samples at 0x40830000 (`DUMP_ALLOC_OFFSET`). (R/W)

**HP_SYSTEM_SRAM_USAGE** One bit per block: 0 the CPU uses the memory, 1 the MAC dump engine accesses it (HAL). The library sets bit 1 (value 2), block 1. (R/W)

**HP_SYSTEM_CACHE_USAGE** Reserved; "only for internal debugging purposes" (HAL). (RO)

The library writes 2 to the SRAM_USAGE field with MAC_DUMP_ALLOC set to hand block 1 to the dump engine: the samples then start at 0x40830000. The CPU loses all of block 1 (0x40820000 to 0x4083ffff) while the owner bit is set, and block 2 holds ROM data (`doc/dev/sample-memory.md`). The diag ring path restores the register's earlier value after the engine has started, and the engine keeps running (`lib/zsdr/src/zsdr_diag.c`).

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:173-180; `lib/zsdr/src/zsdr_rx.c` `zsdr_dump_arm()`
- *measured* `doc/dev/sample-memory.md`
- *upstream* `modules/hal/espressif/components/soc/esp32c5/register/soc/hp_system_reg.h`:53-78
- HP_SYSTEM_MAC_DUMP_ALLOC: *working* `lib/zsdr/src/zsdr_priv.h`:176
- HP_SYSTEM_MAC_DUMP_ALLOC: *upstream* `modules/hal/espressif/components/soc/esp32c5/register/soc/hp_system_reg.h`:53-78
- HP_SYSTEM_SRAM_USAGE: *working* `lib/zsdr/src/zsdr_priv.h`:173-180
- HP_SYSTEM_SRAM_USAGE: *upstream* `modules/hal/espressif/components/soc/esp32c5/register/soc/hp_system_reg.h`:53-78
- HP_SYSTEM_CACHE_USAGE: *upstream* `modules/hal/espressif/components/soc/esp32c5/register/soc/hp_system_reg.h`:53-78

<!-- svd:end -->

