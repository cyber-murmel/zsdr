<!-- svd:summary -->

| Name | Description | Address | Access |
|---|---|---|---|
| **Dump engine** | | | |
| [DUMP_CTRL_REG](#register-dump_ctrl_reg-0x20109004) | Run, trigger, count and circular mode of a capture or of the diag ring | 0x20109004 | R/W |
| [DUMP_MODE_REG](#register-dump_mode_reg-0x20109008) | Write index, source and rate | 0x20109008 | varies |
| [DUMP_DAC_TRIG_REG](#register-dump_dac_trig_reg-0x2010900c) | DAC reader: run, loop, repeat and count | 0x2010900c | varies |
| [DUMP_CONFIG_REG](#register-dump_config_reg-0x20109018) | Lane selectors: the sources packed into a dump word | 0x20109018 | R/W |
| **Modem syscon: dump clocks and resets** | | | |
| [MODEM_SYSCON_CLK_CONF_REG](#register-modem_syscon_clk_conf_reg-0x20109c04) | Clock enables of the modem blocks | 0x20109c04 | R/W |
| [MODEM_SYSCON_CLK_CONF_FORCE_ON_REG](#register-modem_syscon_clk_conf_force_on_reg-0x20109c08) | Force-on of the modem clocks | 0x20109c08 | R/W |
| [MODEM_SYSCON_CLK_CONF_POWER_ST_REG](#register-modem_syscon_clk_conf_power_st_reg-0x20109c0c) | Power state maps of the clock domains | 0x20109c0c | R/W |
| [MODEM_SYSCON_MODEM_RST_CONF_REG](#register-modem_syscon_modem_rst_conf_reg-0x20109c10) | Resets of the modem blocks | 0x20109c10 | R/W |
| [MODEM_SYSCON_CLK_CONF1_REG](#register-modem_syscon_clk_conf1_reg-0x20109c14) | More clock enables | 0x20109c14 | R/W |
| **Dump source gate** | | | |
| [DUMP_SRC_GATE_REG](#register-dump_src_gate_reg-0x201008cc) | Gate of the MAC's dump source | 0x201008cc | R/W |
| **Dump clock enable** | | | |
| [DUMP_CLK_EN_REG](#register-dump_clk_en_reg-0x20100800) | Enables the dump's clock | 0x20100800 | R/W |
| **Dump source select** | | | |
| [DUMP_SRC_SEL_REG](#register-dump_src_sel_reg-0x201070b8) | Source select | 0x201070b8 | R/W |
| **HP system: dump groups and diag probe** | | | |
| [HP_SYSTEM_CLK_EN_REG](#register-hp_system_clk_en_reg-0x20586004) | HP system clock enable | 0x20586004 | R/W |
| [HP_SYSTEM_MODEM_DIAG_EN_REG](#register-hp_system_modem_diag_en_reg-0x20586028) | Modem diag bus enable | 0x20586028 | R/W |
| [HP_SYSTEM_TCM_RAM_PWR_CTRL0_REG](#register-hp_system_tcm_ram_pwr_ctrl0_reg-0x2058603c) | TCM clock force | 0x2058603c | R/W |
| [HP_SYSTEM_PROBEA_CTRL_REG](#register-hp_system_probea_ctrl_reg-0x20586050) | Probe A control | 0x20586050 | R/W |
| [HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG](#register-hp_system_tcm_data_dump_ctrl_reg-0x20586114) | Hands TCM groups to the dump engine | 0x20586114 | R/W |
| **AGC force** | | | |
| [AGC_FORCE_REG](#register-agc_force_reg-0x2010702c) | Forced gain index and the table's top | 0x2010702c | varies |
| [AGC_INIT_REG](#register-agc_init_reg-0x20107094) | The AGC's starting index | 0x20107094 | R/W |
| [AGC_THRESH_REG](#register-agc_thresh_reg-0x2010713c) | The index the AGC falls back to on a quiet band | 0x2010713c | R/W |
| **DAC scale** | | | |
| [DAC_SCALE_REG](#register-dac_scale_reg-0x20100c04) | DAC digital scale, one byte per branch | 0x20100c04 | R/W |
| **TX DC value** | | | |
| [TXDCDC_REG](#register-txdcdc_reg-0x20100c08) | TX DC value, the DAC input of the paced path | 0x20100c08 | R/W |
| **Transmit tone** | | | |
| [TX_TONE_STOP_REG](#register-tx_tone_stop_reg-0x2010040c) | Tone stop bits | 0x2010040c | R/W |
| [TX_TONE_CTRL1_REG](#register-tx_tone_ctrl1_reg-0x2010041c) | Tone 1 | 0x2010041c | R/W |
| [TX_TONE_CTRL2_REG](#register-tx_tone_ctrl2_reg-0x20100420) | Tone 2 | 0x20100420 | R/W |
| **Diag bus probe** | | | |
| [DIAG_PROBE_REG](#register-diag_probe_reg-0x20107c04) | Diag bus probe control | 0x20107c04 | R/W |
| **Baseband watchdog** | | | |
| [BB_WDT_LIMITS_REG](#register-bb_wdt_limits_reg-0x20107c3c) | Watchdog limits and check enable | 0x20107c3c | R/W |
| [BB_WDT_CTRL_REG](#register-bb_wdt_ctrl_reg-0x20107c40) | Watchdog reset, interrupt and timeout clear | 0x20107c40 | R/W |
| **Modem timer block (undocumented)** | | | |
| [MODEM_TIMER_SLOT0_A_REG](#register-modem_timer_slot0_a_reg-0x20108438) | Slot 0 word (the three other slots follow at +0xa0) | 0x20108438 | R/W |
| [MODEM_TIMER_VERSION_REG](#register-modem_timer_version_reg-0x201087fc) | Version word (inferred from its value and place) | 0x201087fc | R/W |
| **Modem low power control** | | | |
| [MODEM_LPCON_COEX_LP_CLK_CONF_REG](#register-modem_lpcon_coex_lp_clk_conf_reg-0x2010f008) | Clock of the coexistence timers (inferred from the C5) | 0x2010f008 | R/W |
| **Modem widgets: diag bus select** | | | |
| [MODEM_WIDGETS_CLK_CONF_REG](#register-modem_widgets_clk_conf_reg-0x20109400) | Widgets clock | 0x20109400 | R/W |
| [MODEM_WIDGETS_MODEM_DIAG_FIX_SEL_REG](#register-modem_widgets_modem_diag_fix_sel_reg-0x20109404) | Fixed diag bus selection | 0x20109404 | R/W |
| [MODEM_WIDGETS_MODEM_DIAG_EXCHANGE_REG](#register-modem_widgets_modem_diag_exchange_reg-0x20109408) | Diag bus lane exchange | 0x20109408 | R/W |
| **Wi-Fi MAC** | | | |
| [MAC_R448C_REG](#register-mac_r448c_reg-0x2010448c) | Unknown, bits 31:2 equal 0x550000 (136 TU at 40 MHz) | 0x2010448c | R/W |
| [MAC_R4C8C_REG](#register-mac_r4c8c_reg-0x20104c8c) | Extended coexistence word (inferred) | 0x20104c8c | R/W |
| [MAC_RX_REG](#register-mac_rx_reg-0x20104ddc) | Receiver enable | 0x20104ddc | R/W |
| [MAC_POWER_REG](#register-mac_power_reg-0x20104de0) | MAC power register (unknown fields) | 0x20104de0 | R/W |

<!-- svd:end -->
