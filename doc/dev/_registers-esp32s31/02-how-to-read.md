## How to read this page

### Conventions

The layout, the "(unknown)" marks, the access letters and the Evidence lines are those of the S3
page ([Conventions](../registers-esp32s3.md#conventions)). The S31 differs in these points:

- Espressif has no SVD for the ESP32-S31 yet. [esp32s31.svd](../../registers/esp32s31.svd) stands
  alone, where the S3's and C6's files are additions to Espressif's, so `doc/registers/svdmerge.py`
  does not merge it.
- "(documented)" marks bits that the HAL headers
  (`modules/hal/espressif/components/soc/esp32s31/`) document in a register this page only adds
  to. The HAL registers on this page (HP_SYS, MODEM_WIDGETS) are there only where the library's
  undocumented use needs them.
- Names are spelled as in the library's constants (`DUMP_CTRL_REG`, `AGC_FORCE_REG`) where there is
  one, as in the HAL headers for the documented registers, and this page's elsewhere (MAC_R448C_REG,
  TX_TONE_CTRL1_REG, TX_TONE_CTRL2_REG, TX_TONE_STOP_REG: no code names them).
- The S31's modem block at 0x20100000 mirrors the C5's at 0x600a0000, which the C5 and C6 pages
  describe; this page records what was measured on the S31.
- The Init row, where present, is the value read on the bench, not the reset value. The S31 pages
  mostly give observed values in the text instead (see below).
- There are no analog I2C blocks on this page: the S31 uses the C6's blocks 0x62 and 0x67 (see
  [ESP32-C6 registers](../registers-esp32c6.md) and [Analog I2C](../analog-i2c.md)), whose S31
  differences are not catalogued here.

### Generator

The register part is generated from [esp32s31.svd](../../registers/esp32s31.svd) the same way as
the S3's ([Generator](../registers-esp32s3.md#generator)).

### Evidence sources

- Evidence paths, "Bench" dates and the confidence levels (measured, working, upstream,
  decompile, speculative) read as on the S3 page
  ([Evidence sources](../registers-esp32s3.md#evidence-sources),
  [Confidence levels](../registers-esp32s3.md#confidence-levels)).
- Almost everything here is *working* or *measured*: no vendor code or ROM program touches the
  dump engine's S31 registers, and the library's constants come from upstream esp-sdr
  (`targets/esp32s31`, commit 9b61e7465, as `lib/zsdr/src/zsdr_s31.c` says) or from the bench.
- Observations marked 2026-12-19 are two JTAG sysbus register dumps of one Function core board
  (a stopped one after a 5 s stream, a streaming one) made while looking for the 136 TU
  freeze (see [Wi-Fi MAC](#wi-fi-mac)): `tmp/web-rx80/d_stop1.txt` and `d_run1.txt` in the
  workspace, scratch files that are not in the repository. A register that reads the same in both
  states is not the freeze's timer and not a stream flag; over a thousand registers differ between the two,
  almost all AGC and measurement state.
- JTAG reads while a stream runs hang the chip intermittently, so a full streaming dump is rare:
  the S31 page lists the hazards at the Wi-Fi MAC.

| Bench dates | Board |
|---|---|
| 2026-11-08 to 2026-11-26 | VIEWE ESP32-S31 board (the DAC reader and TX DC measurements) |
| 2026-12-19 | the Function core board, ESP32-S31 rev v0.0, over USB-Serial-JTAG and OpenOCD |
