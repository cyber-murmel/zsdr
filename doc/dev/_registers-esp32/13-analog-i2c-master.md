<!-- svd:registers:Analog I2C master -->

### Analog I2C master

Base 0x3ff4e000. The master takes one command word per host at 0x3ff4e000 + 4 * host. How many hosts
exist is unknown; the evidence names hosts 0 to 4. The library's blocks use hosts: 0x62 and 0x67 host 1
(`lib/zsdr/src/zsdr_priv.h`) and 0x65 host 4 (upstream). Only the ROM's `rom_rfpll_reset()` uses 0x63
(host 0) and 0x68 (host 3).

**Command word.** Block in bits 7:0, register in 15:8, data in 23:16, write flag in bit 24; bit 25
is busy and is polled until it clears. A read returns the data in bits 23:16. The ROM's
`rom_chip_i2c_readReg()` and `rom_chip_i2c_writeReg()` (0x40004110, 0x40004168) compute the same address for every host, with no host limit: the ROM functions address every host.

**RAM versions.** For host below 2 with `phy_init_flag` 0, `ram_chip_i2c_readReg()` and
`ram_chip_i2c_writeReg()` call `phy_dis_hw_set_freq()` and clear bit 8 of 0x3ff4e0c4. The read path also
sets bits 17:12 of 0x3ff4e044 (clearing 17:8 first) and clears one bit per block from a table
(blocks 0x62 to 0x6d: bits 11, 9, 8, 16, 17, 18, 15, none, 13, 12, none, 14). The ROM versions do not;
that its reads therefore miss something is speculative.
All of this is *decompile*: ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`, `ram_chip_i2c_writeReg()`) and the
ROM functions in esp32_rev300_rom.elf.

#### Register I2C_ANA_MST_CMD0_REG, I2C_ANA_MST_CMD1_REG, I2C_ANA_MST_CMD2_REG, I2C_ANA_MST_CMD3_REG, I2C_ANA_MST_CMD4_REG (0x3ff4e000, 0x3ff4e004, 0x3ff4e008, 0x3ff4e00c, 0x3ff4e010)

Command word of host n

| Bits | 31:26 | 25 | 24 | 23:16 | 15:8 | 7:0 |
|---|---|---|---|---|---|---|
| Field | (unknown) | I2C_ANA_MST_BUSY | I2C_ANA_MST_WRITE | I2C_ANA_MST_DATA | I2C_ANA_MST_REG | I2C_ANA_MST_BLOCK |

**I2C_ANA_MST_BUSY** Polled until it clears. (RO)

**I2C_ANA_MST_WRITE** 1 for a write. (R/W)

**I2C_ANA_MST_DATA** Data to write; the data read back. (R/W)

**I2C_ANA_MST_REG** Register within the block. (R/W)

**I2C_ANA_MST_BLOCK** Block number (0x62 and up). (R/W)

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`, `ram_chip_i2c_writeReg()`)
- I2C_ANA_MST_BUSY: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_writeReg()`)
- I2C_ANA_MST_WRITE: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_writeReg()`)
- I2C_ANA_MST_DATA: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`)
- I2C_ANA_MST_REG: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`)
- I2C_ANA_MST_BLOCK: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`)

#### Register I2C_ANA_MST_R44_REG (0x3ff4e044)

Read-path selection; meaning speculative

| Bits | 31:18 | 17:8 | 7:0 |
|---|---|---|---|
| Field | (unknown) | I2C_ANA_MST_B17_8 | (unknown) |

**I2C_ANA_MST_B17_8** Block select bits of the read path; per-bit meaning unknown. (R/W)

The RAM `ram_chip_i2c_readReg()` clears bits 17:8, sets bits 17:12, then clears one bit per block
from a table before it reads.

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`)
- I2C_ANA_MST_B17_8: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`)

#### Register I2C_ANA_MST_RC4_REG (0x3ff4e0c4)

Unknown; bit 8 cleared by the RAM I2C functions

| Bits | 31:9 | 8 | 7:0 |
|---|---|---|---|
| Field | (unknown) | I2C_ANA_MST_B8 | (unknown) |

**I2C_ANA_MST_B8** Cleared for host below 2 when `phy_init_flag` is 0. Meaning unknown. (R/W)

Evidence:

- *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_readReg()`, `ram_chip_i2c_writeReg()`)
- I2C_ANA_MST_B8: *decompile* ESP32 `libphy.a` `phy_chip_v7_ana.o` (`ram_chip_i2c_writeReg()`)

<!-- svd:end -->
