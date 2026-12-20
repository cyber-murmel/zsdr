## Open items

- 0x3ff73d98 (DUMP_DAC_TRIG_REG) has no documented bits: no blob references it.
- What the source selector (DUMP_SRC) selects other than 0 (the receive I/Q) is unknown, and so is the
  meaning of the DUMP_LANE0 to DUMP_LANE3 values other than 0x03020100. So are the values 0 and 1 of DPORT_MAC_DUMP_MODE and which half of the bank
  mode 2 leaves.
- The vendor's `adctrig()` and upstream's capture sequence differ (see DUMP_CTRL_REG): the vendor
  writes the count as n + 1, never writes DUMP_CONFIG_REG and waits 10 ms; upstream writes n. Which
  is right for the last sample has not been checked on an ESP32 by this project.
- The ROM's analog I2C functions address every host, like the RAM ones; the RAM read path adds the
  0x3ff4e044 select and the 0x3ff4e0c4 handling (see "Analog I2C master"). What the ROM read path
  misses without them is speculative.
- The RF PLL's divider and capacitor-code registers (block 0x62 and 0x63, written by
  `rom_rfpll_reset()`, `rom_write_rfpll_sdm()`, `rom_rfpll_set_freq()`, `rom_set_rf_freq_offset()`) are
  not decoded. The PBUS table registers (0x3ff46030 to 0x3ff46038) are touched by `ram_set_pbus_mem()`
  and not decoded.
