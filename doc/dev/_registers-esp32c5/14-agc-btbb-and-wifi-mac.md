<!-- svd:registers:AGC force -->

### AGC force

The AGC's gain control. The library only reads MAX_GAIN, to clamp its own gain index (`zsdr_rx.c:57-62`), and never writes it; on the C5 the gain is forced through librftest's `force_rx_gain()` (`zsdr_rx.c:76-83`). The value 89 is upstream's limit (`AGC_GAIN_MAX_VALID`, `zsdr_priv.h`:190). libphy names bits 23 and 28 of 0x600a7018 (`phy_reg.c:636-645, 1544-1545`). Not catalogued: the rest of the noise-floor and the spur registers.
Evidence: `lib/zsdr/src/zsdr_priv.h`:188-191; *decompile* C5 `libphy.a` `phy_reg.o` (`BB_02C_t`)

#### Register AGC_FORCE_REG (0x600a702c)

Receive gain, its force and the maximum gain

| Bits | 31:24 | 23 | 22:15 | 14:8 | 7:0 |
|---|---|---|---|---|---|
| Field | AGC_RX_GAIN | AGC_FORCE | (unknown) | AGC_MAX_GAIN | AGC_RX_COMP |

**AGC_RX_GAIN** The forced gain (the PHY writes 0x32 at start). (R/W)

**AGC_FORCE** Force the gain in RX_GAIN. (R/W)

**AGC_MAX_GAIN** Maximum gain the AGC may use, 0 to 89 valid. (R/W)

**AGC_RX_COMP** (unknown). The PHY's `rx_comp`. (R/W)

`phy_enable_agc()` pulses FORCE 1 then 0; `phy_agc_reg_init_new()` writes RX_GAIN 0x32 and pulses it; `phy_agc_max_gain_set()` writes MAX_GAIN; `phy_set_rx_comp_new()` writes RX_COMP, whose function is unknown.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h`:188-191; *decompile* C5 `libphy.a` `phy_reg.o` (`BB_02C_t`)
- AGC_RX_GAIN: *decompile* C5 `libphy.a` `phy_reg.o`
- AGC_FORCE: *decompile* C5 `libphy.a` `phy_reg.o`
- AGC_MAX_GAIN: *working* `lib/zsdr/src/zsdr_priv.h`:189-191
- AGC_RX_COMP: *decompile* C5 `libphy.a` `phy_reg.o`

<!-- svd:end -->

<!-- svd:registers:BTBB page (0x600a2000) -->

### BTBB page (0x600a2000)

The names RB4 and RAC are this page's, after the C6's RB4: no library constant names them.
Evidence: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`

#### Register BTBB_RAC_REG (0x600a20ac)

Bits 31:29 written by the BLE dump mode

| Bits | 31:29 | 28:0 |
|---|---|---|
| Field | BTBB_B31_29 | (unknown) |

**BTBB_B31_29** (unknown). 2 in the BLE dump mode. (R/W)

Only the vendor `adctrig()` writes it, for its BLE receiver mode (value 2 in bits 31:29). The library does not touch it.

Evidence:

- *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- BTBB_B31_29: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`

#### Register BTBB_RB4_REG (0x600a20b4)

Dump gate in bit 0

| Bits | 31:1 | 0 |
|---|---|---|
| Field | (unknown) | BTBB_DUMP_GATE |

**BTBB_DUMP_GATE** Dump the Bluetooth baseband (set for the BLE mode only). (R/W)

Any access stalls the CPU for 1.64 ms: the library does not touch it on the C5 (measured, C5 bring-up). The vendor `adctrig()` clears it in every mode but the BLE receiver dump, which sets it.

Evidence:

- *measured* C5 bring-up (memory note `esp32c5-bringup.md`, not in the repository); *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- BTBB_DUMP_GATE: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`

<!-- svd:end -->

<!-- svd:registers:Wi-Fi MAC page (0x600a4000) -->

### Wi-Fi MAC page (0x600a4000)

Only the dump trigger the vendor `adctrig()` writes for its MAC mode.
Evidence: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`

#### Register WIFIMAC_DUMP_TRIG_REG (0x600a4e38)

MAC dump trigger

| Bits | 31:9 | 8 | 7:0 |
|---|---|---|---|
| Field | (unknown) | WIFIMAC_EN | WIFIMAC_SRC |

**WIFIMAC_EN** Set by the vendor in the MAC dump mode. (R/W)

**WIFIMAC_SRC** MAC trigger selector: the third argument of `adctrig()`, 8 bits (`mac_common.c:982`). (R/W)

Written by the vendor in its test mode 7 (the MAC dump; the 5 goes to the SOURCE field of DUMP_MODE_REG): bit 8 and an 8-bit value in 7:0. The library does not use the MAC dump.

Evidence:

- *decompile* C5 `librftest.a` `mac_common.o` `adctrig()` (`WIFI_MAC_DUMP_TRIG`)
- WIFIMAC_EN: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`
- WIFIMAC_SRC: *decompile* C5 `librftest.a` `mac_common.o` `adctrig()`

<!-- svd:end -->

