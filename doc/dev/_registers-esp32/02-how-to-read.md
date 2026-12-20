## How to read this page

### Conventions

The layout, the "(unknown)" marks, the access letters and the `block:reg` addressing of analog I2C
registers are those of the S3 page ([Conventions](../registers-esp32s3.md#conventions)). The
ESP32 differs in these points:

- Addresses use the range 0x3ff40000 to 0x3ff7ffff. The vendor blobs and `lib/zsdr/src/zsdr_priv.h`
  reach the same registers through the alias 0x60000000 to 0x6003ffff (0x60033d90 is 0x3ff73d90,
  0x60033dc4 is 0x3ff73dc4). The SVD and this page use the 0x3ff addresses, as Espressif's SVD does.
- The table's Init row, where present, is a value the vendor code writes, not the reset value.
- "(documented)" marks bits that Espressif's SVD documents in a register this page only adds to
  (DPORT_IRAM_DRAM_AHB_SEL_REG bits 4:0).
- Names are Espressif's where its SVD has the peripheral (DPORT), this project's elsewhere. The
  front-end names are chosen here: the ESP32 has no Espressif name for them.
- "Speculative" in a text means the same as the confidence level below: a guess about the meaning
  or the scale, not evidence.
- The analog blocks are not memory-mapped: see
  [Transceiver](../../radio/transceiver.md#analog-i2c-access) for how the library reaches them and
  which block is which. On the ESP32 the master is at 0x3ff4e000.

### Generator

The register part is generated from [esp32.svd](../../registers/esp32.svd) the same way as the
S3's ([Generator](../registers-esp32s3.md#generator)). The SVD merges into Espressif's `esp32.svd`
(FLASH_ENCRYPTION sits at 0x3ff46000, so the front end's address block starts at 0x60).

### Evidence sources

- Evidence paths, "Bench" dates and `git show <commit>:<path>` citations read as on the S3 page
  ([Evidence sources](../registers-esp32s3.md#evidence-sources)). No ESP32 board was on the bench: nothing
  on this page is *measured*.
- Upstream means `modules/lib/esp-sdr/main/targets/esp32/receiver.c` and `docs/rx-controls.md`.

#### Decompiled objects

- Entries marked decompile come from `objdump` of the ESP32 blobs and ROM:
  `modules/hal/espressif/zephyr/blobs/lib/esp32/libphy.a` (members `phy_chip_v7.o`, `phy_chip_v7_ana.o`,
  `phy_chip_v7_cal.o`) and `librftest.a` from esp-phy-lib e37ecdc9 (`esp32/librftest.a`, not in the HAL blobs; members `mac_common.o`, `wifi.o`).
- ROM addresses refer to `esp32_rev300_rom.elf`.
- Decompiled C drops the arguments of indirect calls, so argument values come from the disassembly.
  The ROM and RAM PHY functions call each other through `g_phyFuns` (`rom_phyFuns` at 0x3ffae0c0):
  the I2C write is slot 160 (block, host, register, data). The ROM I2C functions address every host
  (0x3ff4e000 + 4 * host); the RAM ones add handling around it (see "Analog I2C master").

### Confidence levels

The levels are those of the S3 page ([Confidence levels](../registers-esp32s3.md#confidence-levels)).
No entry is measured.
