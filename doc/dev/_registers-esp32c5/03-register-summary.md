<!-- svd:summary -->

| Name | Description | Address | Access |
|---|---|---|---|
| **Dump engine** | | | |
| [DUMP_CTRL_REG](#register-dump_ctrl_reg-0x600a9004) | Run, trigger, done and count of a capture or of the diag ring | 0x600a9004 | R/W |
| [DUMP_MODE_REG](#register-dump_mode_reg-0x600a9008) | Write index, source and rate | 0x600a9008 | varies |
| [DUMP_DAC_TRIG_REG](#register-dump_dac_trig_reg-0x600a900c) | Start, repeat and count of the DAC reader | 0x600a900c | R/W |
| [DUMP_CONFIG_REG](#register-dump_config_reg-0x600a9018) | Diag lane select | 0x600a9018 | R/W |
| **Dump clock enable** | | | |
| [DUMP_CLK_EN_REG](#register-dump_clk_en_reg-0x600a0800) | Enables the dump's clock | 0x600a0800 | R/W |
| **Modem syscon: dump clocks and resets** | | | |
| [MODEM_SYSCON_CLK_CONF_REG](#register-modem_syscon_clk_conf_reg-0x600a9c04) | Clock enables of the modem blocks | 0x600a9c04 | R/W |
| [MODEM_SYSCON_CLK_CONF_FORCE_ON_REG](#register-modem_syscon_clk_conf_force_on_reg-0x600a9c08) | Force-on of the modem blocks' clocks | 0x600a9c08 | R/W |
| [MODEM_SYSCON_MODEM_RST_CONF_REG](#register-modem_syscon_modem_rst_conf_reg-0x600a9c10) | Resets of the modem blocks | 0x600a9c10 | R/W |
| [MODEM_SYSCON_CLK_CONF1_REG](#register-modem_syscon_clk_conf1_reg-0x600a9c14) | Clock enables of the front end, the Bluetooth blocks and the Wi-Fi baseband | 0x600a9c14 | R/W |
| **HP system: dump memory ownership** | | | |
| [HP_SYSTEM_SRAM_USAGE_CONF_REG](#register-hp_system_sram_usage_conf_reg-0x60095004) | HP memory usage configuration | 0x60095004 | varies |
| **Front end** | | | |
| [FE_PWR_INDEX_REG](#register-fe_pwr_index_reg-0x600a0408) | Transmit power index and its force | 0x600a0408 | R/W |
| [FE_DAC_SRC_REG](#register-fe_dac_src_reg-0x600a040c) | Source of the DAC | 0x600a040c | R/W |
| [FE_TONE0_REG, FE_TONE1_REG](#register-fe_tone0_reg-fe_tone1_reg-0x600a041c-0x600a0420) | Tones 0 and 1: enable, attenuation, frequency | 0x600a041c, 0x600a0420 | R/W |
| [FE_TONE_FREQ_LO_REG](#register-fe_tone_freq_lo_reg-0x600a0428) | Low two bits of the tone frequencies | 0x600a0428 | R/W |
| [FE_RX_FILTER_MODE_REG](#register-fe_rx_filter_mode_reg-0x600a0430) | Receive filter mode | 0x600a0430 | R/W |
| [FE_RXIQ_REG](#register-fe_rxiq_reg-0x600a0438) | Receive I/Q correction: gain and phase | 0x600a0438 | R/W |
| [FE_RXIQ_SCALE_REG](#register-fe_rxiq_scale_reg-0x600a043c) | Receive I/Q scale | 0x600a043c | R/W |
| [FE_IQE_CTRL0_REG](#register-fe_iqe_ctrl0_reg-0x600a044c) | I/Q estimator: select | 0x600a044c | R/W |
| [FE_IQE_CTRL1_REG](#register-fe_iqe_ctrl1_reg-0x600a0450) | I/Q estimator: source, count, start and enable | 0x600a0450 | R/W |
| [FE_IQE_ACC_II_REG](#register-fe_iqe_acc_ii_reg-0x600a0454) | I/Q estimator: correlation I*I | 0x600a0454 | R/W |
| [FE_IQE_ACC_IQ_REG](#register-fe_iqe_acc_iq_reg-0x600a0458) | I/Q estimator: correlation I*Q | 0x600a0458 | R/W |
| [FE_IQE_ACC_QI_REG](#register-fe_iqe_acc_qi_reg-0x600a045c) | I/Q estimator: correlation Q*I | 0x600a045c | R/W |
| [FE_IQE_ACC_QQ_REG](#register-fe_iqe_acc_qq_reg-0x600a0460) | I/Q estimator: correlation Q*Q | 0x600a0460 | R/W |
| [FE_IQE_SUM_I_REG](#register-fe_iqe_sum_i_reg-0x600a0464) | I/Q estimator: sum of the I samples | 0x600a0464 | R/W |
| [FE_IQE_SUM_Q_REG](#register-fe_iqe_sum_q_reg-0x600a0468) | I/Q estimator: sum of the Q samples | 0x600a0468 | R/W |
| [FE_IQE_POW_REG](#register-fe_iqe_pow_reg-0x600a046c) | I/Q estimator: power sum | 0x600a046c | R/W |
| [FE_IQE_POW_I_REG](#register-fe_iqe_pow_i_reg-0x600a0470) | I/Q estimator: power of I | 0x600a0470 | R/W |
| [FE_IQE_POW_Q_REG](#register-fe_iqe_pow_q_reg-0x600a0474) | I/Q estimator: power of Q | 0x600a0474 | R/W |
| [FE_IQE_STATUS_REG](#register-fe_iqe_status_reg-0x600a047c) | I/Q estimator: status | 0x600a047c | RO |
| [FE_FORCE_REG](#register-fe_force_reg-0x600a0890) | Force and clock enable of the transmit and receive chains | 0x600a0890 | R/W |
| [FE_DAC_SCALE_REG](#register-fe_dac_scale_reg-0x600a0c04) | Scale of the DAC samples | 0x600a0c04 | R/W |
| [FE_TXDC_REG](#register-fe_txdc_reg-0x600a0c08) | Transmit DC value, inject and I/Q swap | 0x600a0c08 | R/W |
| [FE_TXIQ_REG](#register-fe_txiq_reg-0x600a0c0c) | Transmit I/Q correction | 0x600a0c0c | R/W |
| **AGC force** | | | |
| [AGC_FORCE_REG](#register-agc_force_reg-0x600a702c) | Receive gain, its force and the maximum gain | 0x600a702c | R/W |
| **BTBB page (0x600a2000)** | | | |
| [BTBB_RAC_REG](#register-btbb_rac_reg-0x600a20ac) | Bits 31:29 written by the BLE dump mode | 0x600a20ac | R/W |
| [BTBB_RB4_REG](#register-btbb_rb4_reg-0x600a20b4) | Dump gate in bit 0 | 0x600a20b4 | R/W |
| **Wi-Fi MAC page (0x600a4000)** | | | |
| [WIFIMAC_DUMP_TRIG_REG](#register-wifimac_dump_trig_reg-0x600a4e38) | MAC dump trigger | 0x600a4e38 | R/W |
| **Analog I2C block 0x63 (RF PLL)** | | | |
| [RFPLL_R0](#register-rfpll_r0-0x630) | Calibration start and SDM latch | 0x63:0 | R/W |
| [RFPLL_R2, RFPLL_R3, RFPLL_R4, RFPLL_R5](#register-rfpll_r2-rfpll_r3-rfpll_r4-rfpll_r5-0x632-0x633-0x634-0x635) | SDM word, one byte | 0x63:2, 0x63:3, 0x63:4, 0x63:5 | R/W |
| [RFPLL_R6](#register-rfpll_r6-0x636) | VCO code | 0x63:6 | R/W |
| [RFPLL_R11](#register-rfpll_r11-0x6311) | Calibrated capacitor code | 0x63:11 | RO |
| [RFPLL_R12](#register-rfpll_r12-0x6312) | Lock detector | 0x63:12 | RO |
| [RFPLL_R19](#register-rfpll_r19-0x6319) | SDM enable | 0x63:19 | R/W |
| **Analog I2C block 0x67 (RX filter)** | | | |
| [BBTOP_R6, BBTOP_R7](#register-bbtop_r6-bbtop_r7-0x676-0x677) | Receive filter capacitor code, I (R6) and Q (R7) | 0x67:6, 0x67:7 | R/W |
| [BBTOP_R8, BBTOP_R9](#register-bbtop_r8-bbtop_r9-0x678-0x679) | Receive filter value from the table's R12 and R13 default plus 4 | 0x67:8, 0x67:9 | R/W |
| [BBTOP_R10, BBTOP_R11](#register-bbtop_r10-bbtop_r11-0x6710-0x6711) | Receive filter capacitor code, copy of R6 and R7 | 0x67:10, 0x67:11 | R/W |
| [BBTOP_R12, BBTOP_R13](#register-bbtop_r12-bbtop_r13-0x6712-0x6713) | Default of the receive filter value, I (R12) and Q (R13) | 0x67:12, 0x67:13 | R/W |
| [BBTOP_R14, BBTOP_R15, BBTOP_R16, BBTOP_R17, BBTOP_R18, BBTOP_R19, BBTOP_R20, BBTOP_R21](#register-bbtop_r14-bbtop_r15-bbtop_r16-bbtop_r17-bbtop_r18-bbtop_r19-bbtop_r20-bbtop_r21-0x6714-0x6715-0x6716-0x6717-0x6718-0x6719-0x6720-0x6721) | Receive filter capacitor code, filt_cap[6] and [7] (R14 to R17), [4] and [5] (R18 to R21) | 0x67:14, 0x67:15, 0x67:16, 0x67:17, 0x67:18, 0x67:19, 0x67:20, 0x67:21 | R/W |
| **Analog I2C block 0x6a (bias)** | | | |
| [BIAS_R0](#register-bias_r0-0x6a0) | VCO band code in 7:4 | 0x6a:0 | R/W |
| [BIAS_R1](#register-bias_r1-0x6a1) | Regulator setting | 0x6a:1 | R/W |
| [BIAS_R3](#register-bias_r3-0x6a3) | Power amplifier DC bias code | 0x6a:3 | R/W |

<!-- svd:end -->
