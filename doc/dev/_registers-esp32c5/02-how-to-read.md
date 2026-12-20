## How to read this page

### Conventions

The layout, the "(unknown)" marks, the access letters and the Evidence lines are those of the S3
page ([Conventions](../registers-esp32s3.md#conventions)). The C5 differs in these points:

- Espressif has no SVD for the ESP32-C5's radio. [esp32c5.svd](../../registers/esp32c5.svd) stands
  alone, where the S3's and C6's files are additions to Espressif's, so `doc/registers/svdmerge.py`
  does not merge it.
- The HAL documents the modem syscon (`modem_syscon_reg.h`) and the HP system's SRAM usage register
  (`hp_system_reg.h`), in `modules/hal/espressif/components/soc/esp32c5/`. Those registers are named
  as the HAL names them (MODEM_SYSCON_CLK_CONF_REG, MODEM_SYSCON_MODEM_RST_CONF_REG,
  HP_SYSTEM_SRAM_USAGE_CONF_REG) and only the ones the radio's clocks, resets and dump memory need
  are listed. The library's own names for two of them differ: `DUMP_CLK_FORCE_REG` is
  MODEM_SYSCON_CLK_CONF_REG and `DUMP_USAGE_REG` is HP_SYSTEM_SRAM_USAGE_CONF_REG.
- Other registers are named as the library's constants where there is one (`DUMP_CTRL_REG`,
  `DAC_TRIG_REG`, `AGC_FORCE_REG`, `IQE_SUM_I_REG`), else as the C6 page names the equivalent
  register, else by this page (FE_TONE%s_REG, FE_IQE_ACC_II_REG, WIFIMAC_DUMP_TRIG_REG: no code
  names them). The C5's offsets in the front end differ from the C6's, so a C6 register name never
  implies the C6 address.
- The Init row is absent: no register here was read back as a whole on the bench.
- The analog I2C blocks are the C5's, not the C6's: the PLL is block 0x63 alone (the C5 does not
  use 0x62), the receive filter is 0x67 and the bias is 0x6a. The vendor PHY's block list (0x61
  crystal, 0x63 RF PLL, 0x65 5 GHz clock generator, 0x66 ADC and DAC, 0x67 receive filter, 0x68
  clock generator, 0x69 SAR, 0x6a bias, 0x6b transmit, 0x6e PA) is in `libphy.a` `phy_i2c.o`; this
  page catalogues only the blocks the library or the PLL work touches. See
  [Analog I2C](../analog-i2c.md) for the access routines.

### Generator

The register part is generated from [esp32c5.svd](../../registers/esp32c5.svd) the same way as
the S3's ([Generator](../registers-esp32s3.md#generator)).

### Evidence sources

- Evidence paths, "Bench" dates and the confidence levels (measured, working, upstream,
  decompile, speculative) read as on the S3 page
  ([Evidence sources](../registers-esp32s3.md#evidence-sources),
  [Confidence levels](../registers-esp32s3.md#confidence-levels)).
- *Decompile* here is the stock C5 blobs, `libphy.a` and `librftest.a`, as decompiled in the
  workspace (`discovery/decomp/esp32c5/`), cited by object and function. The dump engine's
  control word comes from `librftest.a` `mac_common.o` `adctrig()`; the front end's offsets from
  `libphy.a` `phy_reg.o`, `phy_rx_cal.o` and `phy_tx_cal.o`; the analog I2C blocks from
  `phy_i2c.o`, `phy_rfpll.o` and `phy_hw_freq.o`.
- *Working* is the library (`lib/zsdr/src/zsdr_priv.h` and its callers), whose constants came from
  upstream esp-sdr and the bench. No register here is marked from the C6 alone: where the C6 page
  was the guide, the C5 decompile or a measurement stands as the evidence instead, and where
  neither exists the bits stay "(unknown)".
- Registers the library or the decompile touch only by address, and the diag selectors at
  0x600a9404 and 0x600a9408, are not catalogued; their intro paragraphs say so.

| Bench dates | Board |
|---|---|
| 2026-10-15 | the C5-Zero, loop transmit and TX DC measurements (memory note `c5-tx-replay.md`, not in the repository) |
| 2026-12-04 | the C5-Zero, LO lock range (memory note `esp32c5-bringup.md`, not in the repository) |
| undated | the C5-Zero, dump rate times and the diagnostic-bus ablation (`doc/samples/snapshots.md`, `doc/dev/ring-measurements.md`) |
