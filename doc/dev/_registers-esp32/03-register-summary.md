<!-- svd:summary -->

| Name | Description | Address | Access |
|---|---|---|---|
| **Dump engine** | | | |
| [DUMP_CTRL_REG](#register-dump_ctrl_reg-0x3ff73d90) | Receive side: run, trigger and count of a capture | 0x3ff73d90 | varies |
| [DUMP_WRITE_INDEX_REG](#register-dump_write_index_reg-0x3ff73d94) | Words written by a capture | 0x3ff73d94 | RO |
| [DUMP_DAC_TRIG_REG](#register-dump_dac_trig_reg-0x3ff73d98) | Unknown; no blob references it | 0x3ff73d98 | R/W |
| [DUMP_CONFIG_REG](#register-dump_config_reg-0x3ff73dc4) | Lane selectors: the sources packed into a dump word | 0x3ff73dc4 | R/W |
| **SRAM bank ownership** | | | |
| [DPORT_IRAM_DRAM_AHB_SEL_REG](#register-dport_iram_dram_ahb_sel_reg-0x3ff000a8) | Hands SRAM1 to the dump engine | 0x3ff000a8 | R/W |
| **AGC force** | | | |
| [AGC_FORCE_REG](#register-agc_force_reg-0x3ff5c02c) | Forced receive gain index, force bit and largest calibrated index | 0x3ff5c02c | R/W |
| **Front end** | | | |
| [FE_R60_REG](#register-fe_r60_reg-0x3ff46060) | Unknown; bits 27:26 set to 1 by the I/Q estimator | 0x3ff46060 | R/W |
| [FE_IQ_EST_REG](#register-fe_iq_est_reg-0x3ff4607c) | I/Q estimator: enable, start, count and source | 0x3ff4607c | varies |
| [FE_CORR0_REG, FE_CORR1_REG, FE_CORR2_REG, FE_CORR3_REG](#register-fe_corr0_reg-fe_corr1_reg-fe_corr2_reg-fe_corr3_reg-0x3ff46080-0x3ff46084-0x3ff46088-0x3ff4608c) | Tone correlator results; meaning speculative | 0x3ff46080, 0x3ff46084, 0x3ff46088, 0x3ff4608c | RO |
| [FE_PBUS_CMD_REG](#register-fe_pbus_cmd_reg-0x3ff46094) | PBUS test command: arguments and a strobe | 0x3ff46094 | R/W |
| [FE_FORCE_REG](#register-fe_force_reg-0x3ff460a0) | Forced TX and RX state and receive clock enables | 0x3ff460a0 | varies |
| [FE_TONE1_REG](#register-fe_tone1_reg-0x3ff460b8) | Tone generator 1: frequency, gain and enable | 0x3ff460b8 | R/W |
| [FE_TONE2_REG](#register-fe_tone2_reg-0x3ff460bc) | Tone generator 2: same layout as TONE1 | 0x3ff460bc | R/W |
| [FE_TONE3_REG](#register-fe_tone3_reg-0x3ff460c4) | A third generator: only its enable bit is known | 0x3ff460c4 | R/W |
| [FE_SNR_CORR0_REG, FE_SNR_CORR1_REG, FE_SNR_CORR2_REG, FE_SNR_CORR3_REG](#register-fe_snr_corr0_reg-fe_snr_corr1_reg-fe_snr_corr2_reg-fe_snr_corr3_reg-0x3ff460cc-0x3ff460d0-0x3ff460d4-0x3ff460d8) | Second correlator set; meaning speculative | 0x3ff460cc, 0x3ff460d0, 0x3ff460d4, 0x3ff460d8 | RO |
| [FE_IQ_SUM_I_REG](#register-fe_iq_sum_i_reg-0x3ff460dc) | I/Q estimator: sum of I, signed | 0x3ff460dc | RO |
| [FE_IQ_SUM_Q_REG](#register-fe_iq_sum_q_reg-0x3ff460e0) | I/Q estimator: sum of Q, signed | 0x3ff460e0 | RO |
| [FE_IQ_SUM_IQ2_REG](#register-fe_iq_sum_iq2_reg-0x3ff460e4) | I/Q estimator: sum of I^2 + Q^2, divided by 8 | 0x3ff460e4 | RO |
| [FE_IQ_SUM_I2_REG](#register-fe_iq_sum_i2_reg-0x3ff460ec) | I/Q estimator: sum of I^2, divided by 4 | 0x3ff460ec | RO |
| [FE_IQ_SUM_Q2_REG](#register-fe_iq_sum_q2_reg-0x3ff460f0) | I/Q estimator: sum of Q^2, divided by 4 | 0x3ff460f0 | RO |
| **Front end, page 0x3ff45000** | | | |
| [FE_P5_TONE_FINE_REG](#register-fe_p5_tone_fine_reg-0x3ff450a8) | The 2 low bits of the tone generators' 12-bit frequency words | 0x3ff450a8 | R/W |
| [FE_P5_RX_IQ_CORR_REG](#register-fe_p5_rx_iq_corr_reg-0x3ff450dc) | Receive I/Q correction: amplitude and phase | 0x3ff450dc | R/W |
| **Analog I2C master** | | | |
| [I2C_ANA_MST_CMD0_REG, I2C_ANA_MST_CMD1_REG, I2C_ANA_MST_CMD2_REG, I2C_ANA_MST_CMD3_REG, I2C_ANA_MST_CMD4_REG](#register-i2c_ana_mst_cmd0_reg-i2c_ana_mst_cmd1_reg-i2c_ana_mst_cmd2_reg-i2c_ana_mst_cmd3_reg-i2c_ana_mst_cmd4_reg-0x3ff4e000-0x3ff4e004-0x3ff4e008-0x3ff4e00c-0x3ff4e010) | Command word of host n | 0x3ff4e000, 0x3ff4e004, 0x3ff4e008, 0x3ff4e00c, 0x3ff4e010 | varies |
| [I2C_ANA_MST_R44_REG](#register-i2c_ana_mst_r44_reg-0x3ff4e044) | Read-path selection; meaning speculative | 0x3ff4e044 | R/W |
| [I2C_ANA_MST_RC4_REG](#register-i2c_ana_mst_rc4_reg-0x3ff4e0c4) | Unknown; bit 8 cleared by the RAM I2C functions | 0x3ff4e0c4 | R/W |
| **Analog I2C block 0x62 (RF PLL)** | | | |
| [RFPLL_R0](#register-rfpll_r0-0x620) | Bit 7: capacitor hold | 0x62:0 | R/W |
| **Analog I2C block 0x65 (clock generator)** | | | |
| [CKGEN_R0](#register-ckgen_r0-0x650) | Bit 4: 5/6 divider | 0x65:0 | R/W |
| **Analog I2C block 0x67 (analog baseband)** | | | |
| [BBTOP_R1](#register-bbtop_r1-0x671) | Low-pass filter code | 0x67:1 | R/W |
| [BBTOP_R2](#register-bbtop_r2-0x672) | Low-pass filter code, same layout as R1 | 0x67:2 | R/W |

<!-- svd:end -->
