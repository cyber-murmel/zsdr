/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * FLRC, GFSK and BLE packet modes of the SX1280 driver (drivers/lora/sx128x), next to the LoRa
 * API of <zsdr/lora_sx128x.h>. Everything here follows the SX1280/SX1281/SX1282 datasheet
 * Rev 3.0, sections 6.3, 7.1 to 7.3, 11.6, 11.7 and 13.1 to 13.3.
 *
 * Usage: lora_config() once (it carries the channel and the output power, both reused here),
 * then sx128x_flrc_config(), sx128x_gfsk_config() or sx128x_ble_config(), then
 * sx128x_mode_tx() and sx128x_mode_rx(). Every LoRa entry point rewrites the LoRa packet type and
 * parameters first if another mode was selected in between, so lora_send() and lora_recv() keep
 * working after a mode call, and a mode call after a LoRa one writes its own configuration again.
 * The output power goes through the driver's clamp to tx-power-max-dbm, as for LoRa.
 */

#ifndef ZSDR_SX128X_MODES_H_
#define ZSDR_SX128X_MODES_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The packet type the chip holds, SetPacketType() values */
enum sx128x_mode {
	SX128X_MODE_GFSK = 0x00,
	SX128X_MODE_LORA = 0x01,
	SX128X_MODE_FLRC = 0x03,
	SX128X_MODE_BLE = 0x04,
};

/** Bit mask of the three sync word correlators, for the sync_match fields */
#define SX128X_SYNC_MATCH_1   0x1
#define SX128X_SYNC_MATCH_2   0x2
#define SX128X_SYNC_MATCH_3   0x4
#define SX128X_SYNC_MATCH_ALL 0x7

/**
 * Largest buffer sx128x_mode_tx() and sx128x_mode_rx() handle: a BLE PDU of 255 bytes plus its 2
 * byte header. The chip's data buffer holds 256 bytes, so a BLE frame of 257 bytes is refused on
 * transmission and cut (rx_info.truncated) on reception.
 */
#define SX128X_MODE_MAX_FRAME 257
/** The chip's data buffer */
#define SX128X_MODE_FIFO_SIZE 256

/** The two header types of FLRC and GFSK */
enum sx128x_header {
	SX128X_HEADER_FIXED = 0x00,
	SX128X_HEADER_VARIABLE = 0x20,
};

/** BT of the Gaussian filter, modParam3 of FLRC, GFSK and BLE */
enum sx128x_bt {
	SX128X_BT_OFF = 0x00,
	SX128X_BT_1_0 = 0x10,
	SX128X_BT_0_5 = 0x20,
};

/* ---- FLRC ---- */

/** FLRC bitrate and bandwidth pair, modParam1 (Table 13-31); see sx128x_flrc_rb_hz() */
enum sx128x_flrc_rate {
	SX128X_FLRC_BR_1300_BW_1200 = 0x45,
	SX128X_FLRC_BR_1040_BW_1200 = 0x69,
	SX128X_FLRC_BR_650_BW_600 = 0x86,
	SX128X_FLRC_BR_520_BW_600 = 0xAA,
	SX128X_FLRC_BR_325_BW_300 = 0xC7,
	SX128X_FLRC_BR_260_BW_300 = 0xEB,
};

/** FLRC coding rate, modParam2 (Table 13-32) */
enum sx128x_flrc_cr {
	SX128X_FLRC_CR_1_2 = 0x00,
	SX128X_FLRC_CR_3_4 = 0x02,
	SX128X_FLRC_CR_1_0 = 0x04,
};

/** AGC preamble length in bits, packetParam1 (Table 13-34); 4 bits is reserved */
enum sx128x_flrc_preamble {
	SX128X_FLRC_PREAMBLE_8 = 0x10,
	SX128X_FLRC_PREAMBLE_12 = 0x20,
	SX128X_FLRC_PREAMBLE_16 = 0x30,
	SX128X_FLRC_PREAMBLE_20 = 0x40,
	SX128X_FLRC_PREAMBLE_24 = 0x50,
	SX128X_FLRC_PREAMBLE_28 = 0x60,
	SX128X_FLRC_PREAMBLE_32 = 0x70,
};

/**
 * FLRC CRC field, packetParam6, as the raw code. The datasheet contradicts itself on the length:
 * Table 13-39 (p114) lists off and 1, 2 and 3 bytes for 0x00, 0x10, 0x20 and 0x30, while the text
 * on p114, section 7.3.2 and Fig 7-6/7-7 say the CRC field has 2, 3 or 4 bytes. Measured on air
 * (time on air at 650 kb/s, 2026-12-10): codes 1, 2 and 3 add 2, 3 and 4 bytes, as the text says.
 */
enum sx128x_flrc_crc {
	SX128X_FLRC_CRC_OFF = 0x00,
	SX128X_FLRC_CRC_CODE1 = 0x10,
	SX128X_FLRC_CRC_CODE2 = 0x20,
	SX128X_FLRC_CRC_CODE3 = 0x30,
};

/** Smallest and largest FLRC payload (Table 13-38) */
#define SX128X_FLRC_PAYLOAD_MIN 6
#define SX128X_FLRC_PAYLOAD_MAX 127

struct sx128x_flrc_cfg {
	enum sx128x_flrc_rate rate;
	enum sx128x_flrc_cr cr;
	enum sx128x_bt bt;
	enum sx128x_flrc_preamble agc_preamble;
	/**
	 * 32 bit sync word on air after the built-in 21 bit preamble; false: preamble only. Only 31 of
	 * the 32 bits are configurable (section 7.3.2, Fig 7-6): the value written to the sync word
	 * registers does not reach the air unchanged in all bits; Phase 4 tells which bit is fixed.
	 */
	bool sync_word_32;
	/** SX128X_SYNC_MATCH_* mask of the sync words the receiver accepts; 0 with a sync word
	 * disables the detection. Must be 0 without sync_word_32.
	 */
	uint8_t sync_match;
	/** The three sync words, written to 0x09CF, 0x09D4 and 0x09D9 when sync_word_32 is set */
	uint32_t sync_word[3];
	/**
	 * Sync word tolerance, 0 to 15 (else -EINVAL), written to the low nibble of register 0x09CD with
	 * the upper bits read back and kept. The register is NOT in datasheet Rev 3.0: it is known from
	 * open drivers only, so treat it as unverified until Phase 4.
	 */
	bool sync_tolerance_set;
	uint8_t sync_tolerance;
	enum sx128x_header header;
	/**
	 * 6 to 127. Fixed header: the length of every packet. Variable header: the longest packet
	 * the receiver takes; a transmission gives its own length.
	 */
	uint8_t payload_len;
	/** Raw CRC code, see enum sx128x_flrc_crc; the default is SX128X_FLRC_CRC_CODE1 */
	enum sx128x_flrc_crc crc;
	/** Write crc_poly (0x09C6/7) and crc_seed (0x09C8/9) when a CRC is on;
	 * else the values the chip had after reset */
	bool crc_custom;
	uint16_t crc_poly;
	uint16_t crc_seed;
	/* Whitening: not a field, the datasheet gives FLRC none and it is always sent as disabled */
};

/** Bitrate Rb in Hz of an FLRC rate code (Table 6-5), 0 for an invalid code */
uint32_t sx128x_flrc_rb_hz(enum sx128x_flrc_rate rate);

/**
 * Fill @p cfg with 1.3 Mb/s, CR 1/2, BT 0.5, 32 bit AGC preamble, one sync word, CRC code 1.
 * Below 1.3 Mb/s the AGC preamble must be at least 16 bits (else -EINVAL).
 */
void sx128x_flrc_cfg_default(struct sx128x_flrc_cfg *cfg);

/**
 * @brief Select FLRC and store its configuration
 *
 * The chip is programmed (packet type, channel, power, modulation, registers) by the next
 * sx128x_mode_tx() or sx128x_mode_rx().
 *
 * @retval 0 on success
 * @retval -EINVAL for an invalid field
 * @retval -EBUSY while a transmission or reception runs
 */
int sx128x_flrc_config(const struct device *dev, const struct sx128x_flrc_cfg *cfg);

/* ---- GFSK ---- */

/** GFSK and BLE bitrate and bandwidth pair, modParam1 (Table 13-1) */
enum sx128x_gfsk_rate {
	SX128X_GFSK_BR_2000_BW_2400 = 0x04,
	SX128X_GFSK_BR_1600_BW_2400 = 0x28,
	SX128X_GFSK_BR_1000_BW_2400 = 0x4C,
	SX128X_GFSK_BR_1000_BW_1200 = 0x45,
	SX128X_GFSK_BR_800_BW_2400 = 0x70,
	SX128X_GFSK_BR_800_BW_1200 = 0x69,
	SX128X_GFSK_BR_500_BW_1200 = 0x8D,
	SX128X_GFSK_BR_500_BW_600 = 0x86,
	SX128X_GFSK_BR_400_BW_1200 = 0xB1,
	SX128X_GFSK_BR_400_BW_600 = 0xAA,
	SX128X_GFSK_BR_250_BW_600 = 0xCE,
	SX128X_GFSK_BR_250_BW_300 = 0xC7,
	SX128X_GFSK_BR_125_BW_300 = 0xEF,
};

/** Modulation index code, modParam2 (Table 13-2): h = 0.35, then 0.5 to 4 in steps of 0.25 */
enum sx128x_mod_index {
	SX128X_MOD_IND_0_35 = 0x00,
	SX128X_MOD_IND_0_50 = 0x01,
	SX128X_MOD_IND_0_75 = 0x02,
	SX128X_MOD_IND_1_00 = 0x03,
	SX128X_MOD_IND_1_25 = 0x04,
	SX128X_MOD_IND_1_50 = 0x05,
	SX128X_MOD_IND_1_75 = 0x06,
	SX128X_MOD_IND_2_00 = 0x07,
	SX128X_MOD_IND_2_25 = 0x08,
	SX128X_MOD_IND_2_50 = 0x09,
	SX128X_MOD_IND_2_75 = 0x0A,
	SX128X_MOD_IND_3_00 = 0x0B,
	SX128X_MOD_IND_3_25 = 0x0C,
	SX128X_MOD_IND_3_50 = 0x0D,
	SX128X_MOD_IND_3_75 = 0x0E,
	SX128X_MOD_IND_4_00 = 0x0F,
};

struct sx128x_gfsk_cfg {
	enum sx128x_gfsk_rate rate;
	enum sx128x_mod_index mod_index;
	enum sx128x_bt bt;
	/** 4 to 32, a multiple of 4; at least 8 from 1 Mb/s up, at least 16 below (else -EINVAL) */
	uint8_t preamble_bits;
	/** Sync word bytes, 1 to 5 */
	uint8_t sync_len;
	/** SX128X_SYNC_MATCH_* mask of the sync words the receiver accepts, 0: no sync detection */
	uint8_t sync_match;
	/**
	 * The three sync words, the last sync_len bytes of each 5 byte slot (0x09CE, 0x09D3,
	 * 0x09D8; the slot's last byte is the word's last byte). sync_word[n][0] is sent first.
	 * The datasheet gives the slot layout but not where a shorter word sits: this is the
	 * reading that agrees with the 32 bit slots of FLRC and BLE.
	 */
	uint8_t sync_word[3][5];
	/** As for FLRC: 0 to 15, low nibble of 0x09CD, not in Rev 3.0, unverified */
	bool sync_tolerance_set;
	uint8_t sync_tolerance;
	enum sx128x_header header;
	/** 0 to 255; with a variable header 1 to 255, 0 is -EINVAL */
	uint8_t payload_len;
	/**
	 * 0, 1 or 2. One byte is an 8 bit CRC. Table 13-13 (p100) puts the polynomial of an 8 bit CRC in
	 * the register at 0x9C6 ("Defines the 8-bit CRC polynomial") but names that register the MSB
	 * of the 16 bit one; the seed has the same doubt (0x9C8 or 0x9C9). The driver writes poly and
	 * seed as 16 bit values, MSB first, so an 8 bit value sits in the low byte, at 0x9C7 and 0x9C9.
	 * Phase 4 checks which byte the chip uses.
	 */
	uint8_t crc_bytes;
	/** Write crc_poly (0x09C6/7) and crc_seed (0x09C8/9) when a CRC is on;
	 * else the values the chip had after reset */
	bool crc_custom;
	uint16_t crc_poly;
	uint16_t crc_seed;
	bool whitening;
};

/** Bitrate Rb in Hz of a GFSK/BLE rate code (Table 13-1), 0 for an invalid code */
uint32_t sx128x_gfsk_rb_hz(enum sx128x_gfsk_rate rate);

/** Fill @p cfg with 1 Mb/s, h 0.5, BT 0.5, 16 bit preamble, 4 byte sync word 1, CRC 2 B */
void sx128x_gfsk_cfg_default(struct sx128x_gfsk_cfg *cfg);

/** Select GFSK and store its configuration; errors as for sx128x_flrc_config() */
int sx128x_gfsk_config(const struct device *dev, const struct sx128x_gfsk_cfg *cfg);

/* ---- BLE ---- */

/** Connection state, packetParam1 (Table 13-20): the longest payload and the test mode */
enum sx128x_ble_state {
	SX128X_BLE_PAYLOAD_MAX_31 = 0x00,
	SX128X_BLE_PAYLOAD_MAX_37 = 0x20,
	SX128X_BLE_TX_TEST_MODE = 0x40,
	SX128X_BLE_PAYLOAD_MAX_255 = 0x80,
};

/** Payload sent in SX128X_BLE_TX_TEST_MODE, packetParam3 (Table 13-22) */
enum sx128x_ble_test_payload {
	SX128X_BLE_PRBS_9 = 0x00,
	SX128X_BLE_EYELONG_1_0 = 0x04,
	SX128X_BLE_EYESHORT_1_0 = 0x08,
	SX128X_BLE_PRBS_15 = 0x0C,
	SX128X_BLE_ALL_1 = 0x10,
	SX128X_BLE_ALL_0 = 0x14,
	SX128X_BLE_EYELONG_0_1 = 0x18,
	SX128X_BLE_EYESHORT_0_1 = 0x1C,
};

struct sx128x_ble_cfg {
	/** Modulation: BLE 4.2 is SX128X_GFSK_BR_1000_BW_1200, h 0.5, BT 0.5 */
	enum sx128x_gfsk_rate rate;
	enum sx128x_mod_index mod_index;
	enum sx128x_bt bt;
	enum sx128x_ble_state state;
	/** Append and check the 3 byte CRC */
	bool crc;
	/** Used in SX128X_BLE_TX_TEST_MODE only */
	enum sx128x_ble_test_payload test_payload;
	bool whitening;
	/** Written to 0x09CF to 0x09D2, most significant byte first */
	uint32_t access_address;
	/** Write crc_init (24 bit) to 0x09C7 to 0x09C9, most significant byte first */
	bool crc_init_set;
	uint32_t crc_init;
};

/** Fill @p cfg with BLE 4.2 on the advertising access address 0x8E89BED6, CRC init 0x555555 */
void sx128x_ble_cfg_default(struct sx128x_ble_cfg *cfg);

/** Select BLE and store its configuration; errors as for sx128x_flrc_config() */
int sx128x_ble_config(const struct device *dev, const struct sx128x_ble_cfg *cfg);

/* ---- Frames ---- */

/** What GetPacketStatus() says about a received frame (Tables 11-63 to 11-67) */
struct sx128x_rx_info {
	/** RSSI latched at the sync word, -rssiSync / 2 dBm */
	int16_t rssi_dbm;
	/** The sync word that matched, 1 to 3, 0 for none */
	uint8_t sync_slot;
	/** No sync address detected (error byte bit 6) */
	bool sync_error;
	/** CRC check failed; the frame is returned anyway, the chip keeps it in the FIFO */
	bool crc_error;
	/** The frame was longer than the buffer given to sx128x_mode_rx(), the rest was dropped */
	bool truncated;
	/** Longer than the configured payload length (variable header) */
	bool length_error;
	/** The reception was aborted */
	bool abort;
	/** The header was received (variable header) */
	bool header_received;
	/** The raw error byte, packetStatus[2], and sync byte, packetStatus[4] */
	uint8_t errors;
	uint8_t sync;
};

/**
 * @brief Send one frame in the selected mode and wait for TxDone
 *
 * FLRC: @p len is the payload length, 6 to 127; with a fixed header it must be the configured
 * one. GFSK: 0 to 255, likewise. BLE: the buffer holds the 2 byte PDU header followed by the
 * payload (the chip does not make the header). buf[1] must be len - 2 and len - 2 at most the
 * state's longest payload (31, 37 or 255); the whole frame must fit the 256 byte data buffer.
 *
 * @param timeout_ms SetTx() timeout in the radio; the call waits a margin longer for the interrupt.
 *        Must not be 0; the host wait is clamped so it cannot wrap.
 *
 * @retval 0 after TxDone
 * @retval -EINVAL for a bad length or timeout, or when no mode is configured or lora_config() was
 *         never called
 * @retval -EBUSY while a transmission or reception runs
 * @retval -ETIMEDOUT if the radio gave up or no interrupt came
 * @retval -ECANCELED after sx128x_standby()
 */
int sx128x_mode_tx(const struct device *dev, const uint8_t *buf, uint16_t len, uint32_t timeout_ms);

/**
 * @brief Receive one frame in the selected mode
 *
 * The radio goes to standby after the frame. BLE: the returned length and the data include the
 * 2 byte PDU header. A frame with a CRC or length error is returned like any other, the flags in
 * @p info tell; so is the RSSI, also through sx128x_get_packet_status().
 *
 * @param size Size of @p buf; a longer frame is cut
 * @param timeout_ms SetRx() timeout; 0 waits until a frame arrives
 * @param info Filled for a returned frame, may be NULL
 *
 * @return Number of bytes written to @p buf, or a negative errno: -EAGAIN on a timeout, -EIO for
 *         a HeaderError interrupt, -EBUSY, -EINVAL as for sx128x_mode_tx()
 */
int sx128x_mode_rx(const struct device *dev, uint8_t *buf, uint16_t size, uint32_t timeout_ms,
		   struct sx128x_rx_info *info);

/**
 * Receptions of FLRC, GFSK and BLE that ended in a CRC or a HeaderError interrupt, since boot.
 * Kept apart from sx128x_get_rx_errors(), which counts LoRa only.
 */
int sx128x_get_mode_rx_errors(const struct device *dev, uint32_t *crc_errors,
			      uint32_t *header_errors);

/** The mode the chip holds at the moment, SX128X_MODE_LORA after reset */
enum sx128x_mode sx128x_get_mode(const struct device *dev);

#ifdef __cplusplus
}
#endif

#endif /* ZSDR_SX128X_MODES_H_ */
