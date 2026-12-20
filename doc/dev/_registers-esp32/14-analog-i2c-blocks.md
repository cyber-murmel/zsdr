<!-- svd:registers:Analog I2C block 0x62 (RF PLL) -->

### Analog I2C block 0x62 (RF PLL)

Host 1. Only one bit is documented here. The ROM's `rom_rfpll_reset()`, `rom_write_rfpll_sdm()` and
`rom_restart_cal()` write other registers of this block and of 0x63; their meaning is not decoded.
(*decompile*: ESP32 ROM `rom_rfpll_reset()` at 0x40004680, `rom_write_rfpll_sdm()` at 0x40004740.)

#### Register RFPLL_R0 (0x62:0)

Bit 7: capacitor hold

| Bits | 7 | 6:0 |
|---|---|---|
| Field | RFPLL_CAP_HOLD | (unknown) |

**RFPLL_CAP_HOLD** Holds the capacitor code; set by the vendor's channel set-up, released by zsdr before a retune. (R/W)

`set_chanfreq` leaves the hold set; zsdr releases it before a direct retune.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h` (RFPLL_CAP_HOLD); *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`
- RFPLL_CAP_HOLD: *working* `lib/zsdr/src/zsdr_priv.h`; *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`

<!-- svd:end -->

<!-- svd:registers:Analog I2C block 0x65 (clock generator) -->

### Analog I2C block 0x65 (clock generator)

Host 4. Upstream and zsdr use the `ram_chip_i2c_*` functions for it; upstream says they are needed (the ROM functions address host 4 too).

#### Register CKGEN_R0 (0x65:0)

Bit 4: 5/6 divider

| Bits | 7:5 | 4 | 3:0 |
|---|---|---|---|
| Field | (unknown) | CKGEN_DIV56 | (unknown) |

**CKGEN_DIV56** 5/6 divider: 1 selects 5/6, 0 the normal divider. (R/W)

The 5/6 divider: 1 selects 5/6, 0 the normal divider. zsdr sets it through `rx_lo_select()`.

Evidence:

- *upstream* `modules/lib/esp-sdr/docs/rx-controls.md`; `modules/lib/esp-sdr/main/common/rx_lo.h`
- *working* `lib/zsdr/src/zsdr.c`, `lib/zsdr/src/zsdr_rx.c` (`rx_lo_select()`)
- CKGEN_DIV56: *upstream* `modules/lib/esp-sdr/main/common/rx_lo.h`; *working* `lib/zsdr/src/zsdr.c`

<!-- svd:end -->

<!-- svd:registers:Analog I2C block 0x67 (analog baseband) -->

### Analog I2C block 0x67 (analog baseband)

Host 1. The low-pass filter's corner codes.

#### Register BBTOP_R1 (0x67:1)

Low-pass filter code

| Bits | 7 | 6:0 |
|---|---|---|
| Field | (unknown) | BBTOP_DCAP |

**BBTOP_DCAP** Low-pass corner code; a larger code gives a lower corner. (R/W)

Bits 6:0 are the code; bit 7 is not known and must be preserved. R2 has the same layout. At 2472 MHz, the upstream curve is (code: corner in MHz) 8: 67, 12: 55, 16: 48, 24: 38, 32: 32,
48: 25, 64: 20, 80: 17, 96: 15, 112: 14, 127: 12.

Evidence:

- *working* `lib/zsdr/src/zsdr_priv.h` (BBTOP block 0x67, host 1); *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`
- BBTOP_DCAP: *working* `lib/zsdr/src/zsdr_priv.h`; *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`

#### Register BBTOP_R2 (0x67:2)

Low-pass filter code, same layout as R1

| Bits | 7 | 6:0 |
|---|---|---|
| Field | (unknown) | BBTOP_DCAP |

**BBTOP_DCAP** Low-pass corner code. (R/W)

Bits 6:0 as in R1; bit 7 must be preserved.

Evidence:

- *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`
- BBTOP_DCAP: *upstream* `modules/lib/esp-sdr/main/targets/esp32/receiver.c`

<!-- svd:end -->
