/*
 * Copyright (c) 2026 Giuseppe Fabiano <gfabiano40@gmail.com>
 * Copyright (c) 2026 Carlo Caione <ccaione@baylibre.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Driver for the Semtech SX1280 2.4 GHz transceiver, LoRa modem only. Adapted from the native
 * SX128x driver of Zephyr pull request #120893, with the glue of the native SX126x driver: no
 * common lora_radio layer, GFSK, CAD, duty-cycle receive or back-to-back queues. The chip stays
 * in STDBY_RC between operations.
 */

#define DT_DRV_COMPAT semtech_sx1280

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/lora.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/sys/byteorder.h>

#include <zsdr/lora_sx128x.h>
#include <zsdr/sx128x_modes.h>

#include "sx128x_regs.h"

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(sx128x, CONFIG_LORA_LOG_LEVEL);

#define SX128X_BUSY_TIMEOUT_MS      1000
/* BUSY drops within some 100 us; spinning for less than a sleep costs saves nothing */
#define SX128X_BUSY_SPIN_US         1000U
#define SX128X_RESET_PULSE_MS       10
#define SX128X_RESET_WAIT_MS        10
/*
 * The radio abandons a transmission that takes twice its time on air plus this; the host waits
 * the same margin again before it assumes the interrupt was lost.
 */
#define SX128X_TX_TIMEOUT_MARGIN_MS 100
#define SX128X_RX_CONTINUOUS        0xFFFF

#define SX128X_IRQ_RX_END (SX128X_IRQ_RX_DONE | SX128X_IRQ_CRC_ERROR | SX128X_IRQ_HEADER_ERROR)
#define SX128X_IRQ_MASK   (SX128X_IRQ_TX_DONE | SX128X_IRQ_RX_TX_TIMEOUT | SX128X_IRQ_RX_END)

enum sx128x_state {
	SX128X_IDLE,
	SX128X_TX,
	SX128X_RX,
	SX128X_RX_ASYNC,
	SX128X_CW,
	SX128X_TX_CONT,
};

enum sx128x_rf {
	SX128X_RF_OFF,
	SX128X_RF_TX,
	SX128X_RF_RX,
};

struct sx128x_config {
	struct spi_dt_spec spi;
	struct gpio_dt_spec reset;
	struct gpio_dt_spec busy;
	struct gpio_dt_spec dio1;
	struct gpio_dt_spec tx_enable;
	struct gpio_dt_spec rx_enable;
	int8_t tx_power_max_dbm;
	bool regulator_ldo;
};

/* The selected FLRC, GFSK or BLE configuration (sx128x_modes.h) */
struct sx128x_mode_cfg {
	enum sx128x_mode kind;
	union {
		struct sx128x_flrc_cfg flrc;
		struct sx128x_gfsk_cfg gfsk;
		struct sx128x_ble_cfg ble;
	} u;
};

struct sx128x_data {
	const struct device *dev;
	/* One SPI transaction at a time; the chip takes a command only while BUSY is low */
	struct k_mutex bus_lock;
	/* The operation state below; held while setting up or finishing an operation */
	struct k_mutex lock;
	struct k_work irq_work;
	struct gpio_callback dio1_cb;
	/* Given when a blocking send or receive is over */
	struct k_sem done;

	enum sx128x_state state;
	/* A blocking call waits for done and resets the state itself */
	bool waiter;
	bool finished;
	int result;

	bool configured;
	/* The chip needs lora_config's registers again (extension options, after a CW) */
	bool dirty;
	struct lora_modem_config config;
	struct sx128x_ext ext;
	bool ext_set;

	/* The packet type the chip holds; every LoRa entry point rewrites LoRa if it is another */
	enum sx128x_mode chip_mode;
	struct sx128x_mode_cfg mode_cfg;
	bool mode_cfg_set;
	struct sx128x_rx_info rx_info;

	struct k_poll_signal *tx_signal;
	lora_recv_cb rx_cb;
	void *rx_cb_user_data;

	uint8_t rx_buf[SX128X_MODE_MAX_FRAME];
	int16_t rssi_dbm;
	int8_t snr_qdb;
	/* Receptions that ended in a CRC or a header error, since boot */
	uint32_t crc_errors;
	uint32_t header_errors;
	/* The same for FLRC, GFSK and BLE: the LoRa counters stay LoRa's */
	uint32_t mode_crc_errors;
	uint32_t mode_header_errors;
	/* 0x09C6..0x09C9 as the reset left them: the CRC polynomial and seed, which BLE overlays */
	uint8_t crc_regs_reset[SX128X_CRC_REGS_LEN];
};

static int bandwidth_info(enum lora_signal_bandwidth bandwidth, uint8_t *reg,
			  uint32_t *bandwidth_hz)
{
	/* The *_KHZ names are nominal; the real bandwidths are 203.125/406.25/812.5/1625 kHz */
	switch (bandwidth) {
	case BW_200_KHZ:
		*reg = SX128X_LORA_BW_203;
		*bandwidth_hz = 203125;
		return 0;
	case BW_400_KHZ:
		*reg = SX128X_LORA_BW_406;
		*bandwidth_hz = 406250;
		return 0;
	case BW_800_KHZ:
		*reg = SX128X_LORA_BW_812;
		*bandwidth_hz = 812500;
		return 0;
	case BW_1600_KHZ:
		*reg = SX128X_LORA_BW_1625;
		*bandwidth_hz = 1625000;
		return 0;
	default:
		return -EINVAL;
	}
}

/* 4/5LI, 4/6LI and 4/8LI are 5, 6 and 8 in sx128x_ext::li_cr */
static int li_cr_code(uint8_t li_cr)
{
	switch (li_cr) {
	case 5:
		return SX128X_LORA_CR_LI_4_5;
	case 6:
		return SX128X_LORA_CR_LI_4_6;
	case 8:
		return SX128X_LORA_CR_LI_4_8;
	default:
		return -EINVAL;
	}
}

static uint8_t encode_preamble_len(uint16_t symbols)
{
	uint8_t exponent = 0;
	uint32_t mant = symbols ? symbols : 1;

	while (mant > 15 && exponent < 15) {
		mant = (mant + 1) / 2;
		exponent++;
	}

	return (uint8_t)((exponent << 4) | MIN(mant, 15));
}

/* ---- SPI ---- */

static int sx128x_wait_busy(const struct device *dev)
{
	const struct sx128x_config *cfg = dev->config;
	uint32_t timeout_us = SX128X_BUSY_TIMEOUT_MS * USEC_PER_MSEC;

	if (WAIT_FOR(gpio_pin_get_dt(&cfg->busy) == 0, SX128X_BUSY_SPIN_US, NULL) ||
	    WAIT_FOR(gpio_pin_get_dt(&cfg->busy) == 0, timeout_us - SX128X_BUSY_SPIN_US,
		     k_msleep(1))) {
		return 0;
	}

	LOG_WRN("Busy timeout after %u ms", SX128X_BUSY_TIMEOUT_MS);
	return -ETIMEDOUT;
}

static int spi_transfer(const struct spi_dt_spec *spi, const uint8_t *hdr, size_t hdr_len,
			uint8_t *buf, size_t len, bool read)
{
	uint8_t rx_hdr[4];

	__ASSERT_NO_MSG(hdr_len <= sizeof(rx_hdr));

	struct spi_buf tx_bufs[] = {
		{.buf = (uint8_t *)hdr, .len = hdr_len},
		{.buf = read ? NULL : buf, .len = len},
	};
	struct spi_buf rx_bufs[] = {
		{.buf = rx_hdr, .len = hdr_len},
		{.buf = buf, .len = len},
	};
	int count = (len == 0) ? 1 : 2;
	struct spi_buf_set tx_set = {.buffers = tx_bufs, .count = count};
	struct spi_buf_set rx_set = {.buffers = rx_bufs, .count = count};

	return spi_transceive_dt(spi, &tx_set, read ? &rx_set : NULL);
}

/* One transaction: BUSY low, header and data, then BUSY low again after a write */
static int sx128x_xfer(const struct device *dev, const uint8_t *hdr, size_t hdr_len, uint8_t *buf,
		       size_t len, bool read)
{
	const struct sx128x_config *cfg = dev->config;
	struct sx128x_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->bus_lock, K_FOREVER);

	ret = sx128x_wait_busy(dev);
	if (ret == 0) {
		ret = spi_transfer(&cfg->spi, hdr, hdr_len, buf, len, read);
		if (ret < 0) {
			LOG_ERR("SPI transfer failed: %d", ret);
		}
	}
	if (ret == 0 && !read) {
		ret = sx128x_wait_busy(dev);
	}

	k_mutex_unlock(&data->bus_lock);
	return ret;
}

static int sx128x_write_cmd(const struct device *dev, uint8_t opcode, const uint8_t *buf,
			    size_t len)
{
	return sx128x_xfer(dev, &opcode, 1, (uint8_t *)buf, len, false);
}

static int sx128x_read_cmd(const struct device *dev, uint8_t opcode, uint8_t *buf, size_t len)
{
	/* The byte after the opcode shifts out the status */
	uint8_t hdr[2] = {opcode, 0x00};

	return sx128x_xfer(dev, hdr, sizeof(hdr), buf, len, true);
}

static int sx128x_write_regs(const struct device *dev, uint16_t addr, const uint8_t *buf,
			     size_t len)
{
	uint8_t hdr[3] = {SX128X_CMD_WRITE_REGISTER};

	sys_put_be16(addr, &hdr[1]);
	return sx128x_xfer(dev, hdr, sizeof(hdr), (uint8_t *)buf, len, false);
}

static int sx128x_read_regs(const struct device *dev, uint16_t addr, uint8_t *buf, size_t len)
{
	uint8_t hdr[4] = {SX128X_CMD_READ_REGISTER, 0, 0, 0x00};

	sys_put_be16(addr, &hdr[1]);
	return sx128x_xfer(dev, hdr, sizeof(hdr), buf, len, true);
}

static int sx128x_write_buffer(const struct device *dev, uint8_t offset, const uint8_t *buf,
			       size_t len)
{
	uint8_t hdr[2] = {SX128X_CMD_WRITE_BUFFER, offset};

	return sx128x_xfer(dev, hdr, sizeof(hdr), (uint8_t *)buf, len, false);
}

static int sx128x_read_buffer(const struct device *dev, uint8_t offset, uint8_t *buf, size_t len)
{
	uint8_t hdr[3] = {SX128X_CMD_READ_BUFFER, offset, 0x00};

	return sx128x_xfer(dev, hdr, sizeof(hdr), buf, len, true);
}

/* ---- RF switch ---- */

static void sx128x_pin_set(const struct gpio_dt_spec *pin, int value)
{
	if (pin->port != NULL) {
		gpio_pin_set_dt(pin, value);
	}
}

/* Both lines are never high together, and both go low whenever the radio is not on air. */
static void sx128x_rf(const struct device *dev, enum sx128x_rf mode)
{
	const struct sx128x_config *cfg = dev->config;

	if (mode != SX128X_RF_RX) {
		sx128x_pin_set(&cfg->rx_enable, 0);
	}
	if (mode != SX128X_RF_TX) {
		sx128x_pin_set(&cfg->tx_enable, 0);
	}
	if (mode == SX128X_RF_TX) {
		sx128x_pin_set(&cfg->tx_enable, 1);
	} else if (mode == SX128X_RF_RX) {
		sx128x_pin_set(&cfg->rx_enable, 1);
	}
}

/* ---- Chip commands ---- */

static int sx128x_set_standby(const struct device *dev)
{
	uint8_t mode = SX128X_STDBY_RC;

	return sx128x_write_cmd(dev, SX128X_CMD_SET_STANDBY, &mode, 1);
}

static int sx128x_set_dio_irq_params(const struct device *dev, uint16_t mask)
{
	uint8_t buf[8] = {0};

	/* The global mask, then DIO1, DIO2 and DIO3: everything goes to DIO1 */
	sys_put_be16(mask, &buf[0]);
	sys_put_be16(mask, &buf[2]);
	return sx128x_write_cmd(dev, SX128X_CMD_SET_DIO_IRQ_PARAMS, buf, sizeof(buf));
}

static int sx128x_clear_irq_status(const struct device *dev, uint16_t mask)
{
	uint8_t buf[2];

	sys_put_be16(mask, buf);
	return sx128x_write_cmd(dev, SX128X_CMD_CLEAR_IRQ_STATUS, buf, sizeof(buf));
}

static int sx128x_get_irq_status(const struct device *dev, uint16_t *status)
{
	uint8_t buf[2];
	int ret = sx128x_read_cmd(dev, SX128X_CMD_GET_IRQ_STATUS, buf, sizeof(buf));

	if (ret == 0) {
		*status = sys_get_be16(buf);
	}
	return ret;
}

static int sx128x_set_rf_frequency(const struct device *dev, uint32_t freq_hz)
{
	uint32_t freq_reg =
		(uint32_t)(((uint64_t)freq_hz << SX128X_FREQ_STEP_SHIFT) / SX128X_XTAL_FREQ_HZ);
	uint8_t buf[3];

	sys_put_be24(freq_reg, buf);
	return sx128x_write_cmd(dev, SX128X_CMD_SET_RF_FREQUENCY, buf, sizeof(buf));
}

/*
 * The only function that issues SetTxParams: it clamps to the board's tx-power-max-dbm so that
 * no path can drive the external PA above its rated input.
 */
static int sx128x_set_tx_power(const struct device *dev, int8_t power_dbm)
{
	const struct sx128x_config *cfg = dev->config;
	int power = MIN((int)power_dbm, (int)cfg->tx_power_max_dbm);
	uint8_t buf[2];

	power = CLAMP(power, SX128X_TX_POWER_MIN_DBM, SX128X_TX_POWER_MAX_DBM);
	if (power != power_dbm) {
		LOG_WRN("TX power %d dBm limited to %d dBm", power_dbm, power);
	}

	buf[0] = (uint8_t)(power - SX128X_TX_POWER_MIN_DBM);
	buf[1] = SX128X_TX_RAMP_20_US;
	return sx128x_write_cmd(dev, SX128X_CMD_SET_TX_PARAMS, buf, sizeof(buf));
}

static int sx128x_config_carrier(const struct device *dev, uint32_t frequency, int8_t tx_power)
{
	int ret = sx128x_set_rf_frequency(dev, frequency);

	return ret < 0 ? ret : sx128x_set_tx_power(dev, tx_power);
}

/*
 * SetTx and SetRx take a 16 bit count of a period base: 1 ms steps while they reach, 4 ms steps
 * up to about 262 s and beyond that no timeout in the radio, so the host's wait ends the
 * operation. A count of 0 means no timeout; 0xFFFF would mean continuous receive, which
 * is never used (see sx128x_rx_arm()).
 */
static void sx128x_encode_timeout(uint32_t timeout_ms, uint8_t buf[3])
{
	uint32_t count;

	if (timeout_ms < SX128X_RX_CONTINUOUS) {
		buf[0] = SX128X_PERIOD_BASE_1MS;
		count = timeout_ms;
	} else if (DIV_ROUND_UP(timeout_ms, 4U) < SX128X_RX_CONTINUOUS) {
		buf[0] = SX128X_PERIOD_BASE_4MS;
		count = DIV_ROUND_UP(timeout_ms, 4U);
	} else {
		buf[0] = SX128X_PERIOD_BASE_1MS;
		count = 0;
	}

	sys_put_be16((uint16_t)count, &buf[1]);
}

static int sx128x_set_tx(const struct device *dev, uint32_t timeout_ms)
{
	uint8_t buf[3];

	sx128x_encode_timeout(timeout_ms, buf);
	return sx128x_write_cmd(dev, SX128X_CMD_SET_TX, buf, sizeof(buf));
}

/* Single receive: the radio stops at the first packet, or at the timeout if there is one. */
static int sx128x_set_rx(const struct device *dev, uint32_t timeout_ms)
{
	uint8_t buf[3];

	sx128x_encode_timeout(timeout_ms, buf);
	return sx128x_write_cmd(dev, SX128X_CMD_SET_RX, buf, sizeof(buf));
}

/* ---- Modem configuration ---- */

static int sx128x_validate_config(const struct lora_modem_config *config)
{
	uint8_t bw_reg;
	uint32_t bw_hz;

	if (config == NULL) {
		return -EINVAL;
	}
	if (bandwidth_info(config->bandwidth, &bw_reg, &bw_hz) < 0) {
		LOG_ERR("Unsupported bandwidth: %d", config->bandwidth);
		return -EINVAL;
	}
	if (config->datarate < SF_5 || config->datarate > SF_12 || config->coding_rate < CR_4_5 ||
	    config->coding_rate > CR_4_8 || config->preamble_len == 0 ||
	    config->frequency < SX128X_FREQ_MIN_HZ || config->frequency > SX128X_FREQ_MAX_HZ) {
		return -EINVAL;
	}
	if (config->cad.mode != LORA_CAD_MODE_NONE) {
		return -ENOTSUP;
	}

	return 0;
}

static int sx128x_set_sync_word(const struct device *dev)
{
	struct sx128x_data *data = dev->data;
	const struct lora_modem_config *config = &data->config;
	uint16_t sync_word;
	uint8_t buf[2];

	if (data->ext_set && data->ext.sync_word != 0) {
		sync_word = data->ext.sync_word;
	} else if (config->sync_word != 0) {
		/* Same nibble layout as the SX126x, and as the other backends */
		sync_word = 0x0404 | ((config->sync_word & 0xF0) << 8) |
			    ((config->sync_word & 0x0F) << 4);
	} else {
		sync_word = config->public_network ? SX128X_LORA_SYNC_WORD_PUBLIC
						   : SX128X_LORA_SYNC_WORD_PRIVATE;
	}

	sys_put_be16(sync_word, buf);
	return sx128x_write_regs(dev, SX128X_REG_LORA_SYNC_WORD, buf, sizeof(buf));
}

/* Write data->config and data->ext to the chip. Called with the lock held. */
static int sx128x_apply(const struct device *dev)
{
	struct sx128x_data *data = dev->data;
	const struct lora_modem_config *config = &data->config;
	uint8_t bw_reg = 0;
	uint32_t bw_hz;
	uint8_t coding_rate_code = config->coding_rate;
	uint8_t mod[3];
	uint8_t sf_config;
	uint8_t freq_error = SX128X_LORA_FREQ_ERROR_VAL;
	uint8_t type = SX128X_PACKET_TYPE_LORA;
	int ret;

	bandwidth_info(config->bandwidth, &bw_reg, &bw_hz);
	if (data->ext_set && data->ext.li_cr != 0) {
		coding_rate_code = li_cr_code(data->ext.li_cr);
	}

	mod[0] = (uint8_t)(config->datarate << 4);
	mod[1] = bw_reg;
	mod[2] = coding_rate_code;

	/* Per datasheet, SF dependent tuning goes in after SetModulationParams */
	sf_config = config->datarate <= SF_6 ? 0x1E : config->datarate <= SF_8 ? 0x37 : 0x32;

	ret = sx128x_write_cmd(dev, SX128X_CMD_SET_PACKET_TYPE, &type, 1);
	if (ret == 0) {
		data->chip_mode = SX128X_MODE_LORA;
		ret = sx128x_config_carrier(dev, config->frequency, config->tx_power);
	}
	if (ret == 0) {
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_MODULATION_PARAMS, mod, sizeof(mod));
	}
	if (ret == 0) {
		ret = sx128x_write_regs(dev, SX128X_REG_LORA_SF_CONFIG, &sf_config, 1);
	}
	if (ret == 0) {
		ret = sx128x_write_regs(dev, SX128X_REG_LORA_FREQ_ERROR, &freq_error, 1);
	}
	if (ret == 0) {
		ret = sx128x_set_sync_word(dev);
	}
	data->dirty = ret != 0;

	return ret;
}

/* The packet parameters of the next operation; payload_len is used with an explicit header. */
static int sx128x_set_packet_params(const struct device *dev, uint8_t payload_len)
{
	struct sx128x_data *data = dev->data;
	const struct lora_modem_config *config = &data->config;
	bool implicit = data->ext_set && data->ext.implicit_header;
	bool crc = data->ext_set ? data->ext.crc : !config->packet_crc_disable;
	bool iq_inverted = data->ext_set ? data->ext.iq_inverted : config->iq_inverted;
	uint8_t buf[7] = {
		encode_preamble_len(config->preamble_len),
		implicit ? SX128X_LORA_HEADER_IMPLICIT : SX128X_LORA_HEADER_EXPLICIT,
		implicit ? data->ext.payload_len : payload_len,
		crc ? SX128X_LORA_CRC_ON : SX128X_LORA_CRC_OFF,
		iq_inverted ? SX128X_LORA_IQ_INVERTED : SX128X_LORA_IQ_STD,
		0x00,
		0x00,
	};

	return sx128x_write_cmd(dev, SX128X_CMD_SET_PACKET_PARAMS, buf, sizeof(buf));
}

/* Everything an operation needs before the radio is keyed. Called with the lock held. */
static int sx128x_prepare(const struct device *dev, uint8_t payload_len)
{
	struct sx128x_data *data = dev->data;
	uint8_t base[2] = {0, 0};
	int ret = 0;

	if (!data->configured) {
		return -EINVAL;
	}
	if (data->dirty || data->chip_mode != SX128X_MODE_LORA) {
		ret = sx128x_apply(dev);
	}
	if (ret == 0) {
		ret = sx128x_set_dio_irq_params(dev, SX128X_IRQ_MASK);
	}
	if (ret == 0) {
		ret = sx128x_clear_irq_status(dev, SX128X_IRQ_ALL);
	}
	if (ret == 0) {
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_BUFFER_BASE_ADDRESS, base, sizeof(base));
	}
	if (ret == 0) {
		ret = sx128x_set_packet_params(dev, payload_len);
	}
	return ret;
}

static int sx128x_lora_config(const struct device *dev, const struct lora_modem_config *config)
{
	struct sx128x_data *data = dev->data;
	int ret = sx128x_validate_config(config);

	if (ret < 0) {
		return ret;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		k_mutex_unlock(&data->lock);
		return -EBUSY;
	}

	data->config = *config;
	ret = sx128x_apply(dev);
	data->configured = ret == 0;
	k_mutex_unlock(&data->lock);

	return ret;
}

/* ---- Reception ---- */

static int sx128x_read_mode_packet(const struct device *dev, uint16_t irq);

/* Read a finished reception out of the chip: the length, or a negative errno */
static int sx128x_read_packet(const struct device *dev, uint16_t irq)
{
	struct sx128x_data *data = dev->data;
	uint8_t status[5];
	uint8_t buffer_status[2];
	uint8_t len;
	int ret;

	if (data->chip_mode != SX128X_MODE_LORA) {
		return sx128x_read_mode_packet(dev, irq);
	}
	if ((irq & SX128X_IRQ_HEADER_ERROR) != 0) {
		data->header_errors++;
		return -EIO;
	}
	if ((irq & SX128X_IRQ_CRC_ERROR) != 0) {
		data->crc_errors++;
		/* The packet is dropped, but its signal quality is still of interest */
		if (sx128x_read_cmd(dev, SX128X_CMD_GET_PACKET_STATUS, status, sizeof(status)) == 0) {
			data->rssi_dbm = -((int16_t)status[0]) / 2;
			data->snr_qdb = (int8_t)status[1];
		}
		return -EIO;
	}

	ret = sx128x_read_cmd(dev, SX128X_CMD_GET_RX_BUFFER_STATUS, buffer_status,
			     sizeof(buffer_status));
	if (ret < 0) {
		return ret;
	}
	/* With an implicit header the chip does not know the length */
	len = (data->ext_set && data->ext.implicit_header) ? data->ext.payload_len :
									   buffer_status[0];
	len = MIN(len, sizeof(data->rx_buf));

	ret = sx128x_read_buffer(dev, buffer_status[1], data->rx_buf, len);
	if (ret < 0) {
		return ret;
	}

	ret = sx128x_read_cmd(dev, SX128X_CMD_GET_PACKET_STATUS, status, sizeof(status));
	if (ret < 0) {
		return ret;
	}
	/* LoRa: rssiSync is -value/2 dBm, then the SNR in quarter dB */
	data->rssi_dbm = -((int16_t)status[0]) / 2;
	data->snr_qdb = (int8_t)status[1];

	return len;
}

/*
 * Arm one single receive. Never continuous receive: under heavy co-channel traffic (above about
 * 220 packets per second) it can stop until the chip is reset (SX1280 datasheet errata 16.1),
 * and a corrupted header raises HeaderError without RxDone and leaves the receiver stuck
 * (errata 16.2). So each packet or error ends in standby and the next SetRx starts from there.
 */
static int sx128x_rx_arm(const struct device *dev, uint32_t timeout_ms)
{
	int ret = sx128x_set_standby(dev);

	if (ret == 0) {
		sx128x_rf(dev, SX128X_RF_RX);
		ret = sx128x_set_rx(dev, timeout_ms);
	}
	if (ret < 0) {
		sx128x_rf(dev, SX128X_RF_OFF);
	}
	return ret;
}

/* ---- Interrupt handling ---- */

static void sx128x_finish(const struct device *dev, int result)
{
	struct sx128x_data *data = dev->data;

	sx128x_rf(dev, SX128X_RF_OFF);
	data->finished = true;
	data->result = result;
	if (data->waiter) {
		k_sem_give(&data->done);
		return;
	}
	data->state = SX128X_IDLE;
	if (data->tx_signal != NULL) {
		struct k_poll_signal *signal = data->tx_signal;

		data->tx_signal = NULL;
		k_poll_signal_raise(signal, result);
	}
}

static void sx128x_irq_event(const struct device *dev, uint16_t irq)
{
	struct sx128x_data *data = dev->data;

	switch (data->state) {
	case SX128X_TX:
		if (data->finished) {
			break;
		}
		if ((irq & SX128X_IRQ_TX_DONE) != 0) {
			sx128x_finish(dev, 0);
		} else if ((irq & SX128X_IRQ_RX_TX_TIMEOUT) != 0) {
			LOG_ERR("TX timeout");
			sx128x_finish(dev, -ETIMEDOUT);
		}
		break;
	case SX128X_RX:
		if (data->finished) {
			break;
		}
		if ((irq & SX128X_IRQ_RX_END) != 0) {
			int ret = sx128x_read_packet(dev, irq);

			sx128x_set_standby(dev);
			sx128x_finish(dev, ret);
		} else if ((irq & SX128X_IRQ_RX_TX_TIMEOUT) != 0) {
			sx128x_finish(dev, -EAGAIN);
		}
		break;
	case SX128X_RX_ASYNC:
		if ((irq & SX128X_IRQ_RX_END) != 0) {
			int ret = sx128x_read_packet(dev, irq);

			sx128x_rf(dev, SX128X_RF_OFF);
			if (ret > 0 && data->rx_cb != NULL) {
				data->rx_cb(dev, data->rx_buf, ret, data->rssi_dbm,
					    data->snr_qdb / 4, data->rx_cb_user_data);
			}
		} else if ((irq & SX128X_IRQ_RX_TX_TIMEOUT) == 0) {
			break;
		}
		/* The callback may have stopped the reception */
		if (data->state == SX128X_RX_ASYNC && sx128x_rx_arm(dev, 0) < 0) {
			LOG_ERR("Re-arming receive failed, reception ended");
			data->rx_cb = NULL;
			data->state = SX128X_IDLE;
		}
		break;
	default:
		break;
	}
}

static void sx128x_irq_work_handler(struct k_work *work)
{
	struct sx128x_data *data = CONTAINER_OF(work, struct sx128x_data, irq_work);
	const struct device *dev = data->dev;
	const struct sx128x_config *cfg = dev->config;
	uint16_t irq = 0;

	k_mutex_lock(&data->lock, K_FOREVER);

	if (sx128x_get_irq_status(dev, &irq) < 0) {
		LOG_ERR("Failed to get IRQ status");
		goto out;
	}
	if (irq == 0) {
		goto out;
	}
	sx128x_clear_irq_status(dev, irq);
	LOG_DBG("IRQ status 0x%04x", irq);

	sx128x_irq_event(dev, irq);

	/* The interrupt is an edge: a flag raised while this ran holds the line without a new one */
	if (gpio_pin_get_dt(&cfg->dio1) > 0) {
		k_work_submit(&data->irq_work);
	}
out:
	k_mutex_unlock(&data->lock);
}

static void sx128x_dio1_isr(const struct device *gpio, struct gpio_callback *callback,
			    uint32_t pins)
{
	struct sx128x_data *data = CONTAINER_OF(callback, struct sx128x_data, dio1_cb);

	k_work_submit(&data->irq_work);
}

/* ---- Transmission ---- */

static uint32_t sx128x_airtime(const struct device *dev, uint32_t data_len)
{
	struct sx128x_data *data = dev->data;
	const struct lora_modem_config *config = &data->config;
	bool implicit = data->ext_set && data->ext.implicit_header;
	bool crc = data->ext_set ? data->ext.crc : !config->packet_crc_disable;
	uint32_t spreading_factor = config->datarate;
	uint32_t coding_rate_index = config->coding_rate;
	uint32_t preamble, bw_hz, payload_syms;
	uint64_t tsym_us, total_us;
	uint8_t bw_reg;
	int32_t bits;
	uint32_t low_rate_optimize;

	if (!data->configured || bandwidth_info(config->bandwidth, &bw_reg, &bw_hz) < 0) {
		return 0;
	}
	if (data->ext_set && data->ext.li_cr != 0) {
		coding_rate_index = data->ext.li_cr == 5 ? 1 : data->ext.li_cr == 6 ? 2 : 4;
	}

	/* The radio sends the preamble it can encode, which may be longer */
	preamble = encode_preamble_len(config->preamble_len);
	preamble = (preamble & 0x0F) << (preamble >> 4);

	/*
	 * LDRO is not settable on the SX128x; above SF10 the payload takes SF - 2 bits per symbol,
	 * as with the low data rate optimization of the sub-GHz parts (datasheet 7.4.4.1).
	 */
	low_rate_optimize = spreading_factor > SF_10 ? 1 : 0;
	bits = 8 * (int32_t)data_len - 4 * (int32_t)spreading_factor + 28 + (crc ? 16 : 0) -
	       (implicit ? 20 : 0);
	bits = MAX(bits, 0);
	payload_syms = 8 + DIV_ROUND_UP((uint32_t)bits,
					4 * (spreading_factor - 2 * low_rate_optimize)) *
				   (coding_rate_index + 4);

	tsym_us = ((uint64_t)1 << spreading_factor) * USEC_PER_SEC / bw_hz;
	/* The preamble takes 4.25 more symbols than it holds */
	total_us = ((4 * (uint64_t)preamble + 17) * tsym_us) / 4 + payload_syms * tsym_us;

	return (uint32_t)DIV_ROUND_UP(total_us, 1000);
}

static int sx128x_send_begin(const struct device *dev, const uint8_t *buf, uint32_t len,
			     struct k_poll_signal *signal, bool waiter)
{
	struct sx128x_data *data = dev->data;
	int ret;

	if (len == 0 || len > SX128X_MAX_PAYLOAD_LEN) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		ret = -EBUSY;
		goto out;
	}
	if (data->ext_set && data->ext.implicit_header && len != data->ext.payload_len) {
		ret = -EINVAL;
		goto out;
	}

	ret = sx128x_prepare(dev, (uint8_t)len);
	if (ret == 0) {
		ret = sx128x_write_buffer(dev, 0, buf, len);
	}
	if (ret == 0) {
		data->state = SX128X_TX;
		data->waiter = waiter;
		data->finished = false;
		data->tx_signal = signal;
		k_sem_reset(&data->done);

		sx128x_rf(dev, SX128X_RF_TX);
		ret = sx128x_set_tx(dev, 2 * sx128x_airtime(dev, len) + SX128X_TX_TIMEOUT_MARGIN_MS);
		if (ret < 0) {
			sx128x_rf(dev, SX128X_RF_OFF);
			sx128x_set_standby(dev);
			data->state = SX128X_IDLE;
			data->waiter = false;
			data->tx_signal = NULL;
		}
	}
out:
	k_mutex_unlock(&data->lock);
	return ret;
}

static int sx128x_lora_send_async(const struct device *dev, uint8_t *buf, uint32_t len,
				  struct k_poll_signal *async)
{
	return sx128x_send_begin(dev, buf, len, async, false);
}

static int sx128x_lora_send(const struct device *dev, uint8_t *buf, uint32_t len)
{
	struct sx128x_data *data = dev->data;
	int ret = sx128x_send_begin(dev, buf, len, NULL, true);

	if (ret < 0) {
		return ret;
	}

	ret = k_sem_take(&data->done,
			 K_MSEC(2 * sx128x_airtime(dev, len) + 2 * SX128X_TX_TIMEOUT_MARGIN_MS));

	k_mutex_lock(&data->lock, K_FOREVER);
	if (ret < 0 && k_sem_take(&data->done, K_NO_WAIT) < 0) {
		/* The interrupt was lost: stop the radio */
		LOG_ERR("TX wait timeout");
		sx128x_rf(dev, SX128X_RF_OFF);
		sx128x_set_standby(dev);
		data->result = -ETIMEDOUT;
	}
	ret = data->result;
	data->state = SX128X_IDLE;
	data->waiter = false;
	k_mutex_unlock(&data->lock);

	return ret;
}

/* ---- Receive API ---- */

static int sx128x_lora_recv(const struct device *dev, uint8_t *buf, uint8_t size,
			    k_timeout_t timeout, int16_t *rssi, int8_t *snr)
{
	struct sx128x_data *data = dev->data;
	uint32_t timeout_ms;
	int ret;

	if (K_TIMEOUT_EQ(timeout, K_NO_WAIT)) {
		return -EAGAIN;
	}
	timeout_ms = K_TIMEOUT_EQ(timeout, K_FOREVER) ? 0 : k_ticks_to_ms_ceil32(timeout.ticks);

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		k_mutex_unlock(&data->lock);
		return -EBUSY;
	}

	ret = sx128x_prepare(dev, SX128X_MAX_PAYLOAD_LEN);
	if (ret == 0) {
		data->state = SX128X_RX;
		data->waiter = true;
		data->finished = false;
		k_sem_reset(&data->done);
		ret = sx128x_rx_arm(dev, timeout_ms);
		if (ret < 0) {
			data->state = SX128X_IDLE;
			data->waiter = false;
		}
	}
	k_mutex_unlock(&data->lock);
	if (ret < 0) {
		return ret;
	}

	ret = k_sem_take(&data->done, timeout_ms == 0 ? K_FOREVER
						       : K_MSEC(timeout_ms + SX128X_TX_TIMEOUT_MARGIN_MS));

	k_mutex_lock(&data->lock, K_FOREVER);
	if (ret < 0 && k_sem_take(&data->done, K_NO_WAIT) < 0) {
		/* Nothing came: stop the receiver */
		sx128x_rf(dev, SX128X_RF_OFF);
		sx128x_set_standby(dev);
		data->result = -EAGAIN;
	}
	ret = data->result;
	if (ret > 0) {
		ret = MIN(ret, size);
		memcpy(buf, data->rx_buf, ret);
		if (rssi != NULL) {
			*rssi = data->rssi_dbm;
		}
		if (snr != NULL) {
			*snr = data->snr_qdb / 4;
		}
	}
	data->state = SX128X_IDLE;
	data->waiter = false;
	k_mutex_unlock(&data->lock);

	return ret;
}

static int sx128x_lora_recv_async(const struct device *dev, lora_recv_cb callback, void *user_data)
{
	struct sx128x_data *data = dev->data;
	int ret = 0;

	k_mutex_lock(&data->lock, K_FOREVER);

	if (callback == NULL) {
		/* Also called from inside the callback, on the thread that holds the lock */
		if (data->state == SX128X_RX_ASYNC) {
			sx128x_rf(dev, SX128X_RF_OFF);
			sx128x_set_standby(dev);
			data->state = SX128X_IDLE;
		}
		data->rx_cb = NULL;
		data->rx_cb_user_data = NULL;
		goto out;
	}
	if (data->state != SX128X_IDLE) {
		ret = -EBUSY;
		goto out;
	}

	ret = sx128x_prepare(dev, SX128X_MAX_PAYLOAD_LEN);
	if (ret == 0) {
		data->rx_cb = callback;
		data->rx_cb_user_data = user_data;
		data->state = SX128X_RX_ASYNC;
		ret = sx128x_rx_arm(dev, 0);
		if (ret < 0) {
			data->rx_cb = NULL;
			data->state = SX128X_IDLE;
		}
	}
out:
	k_mutex_unlock(&data->lock);
	return ret;
}

/* Not in LoRa, after a mode call: -ENOTSUP, the LoRa readings are not those of the chip's mode */
static int sx128x_lora_rssi(const struct device *dev, int16_t *rssi)
{
	struct sx128x_data *data = dev->data;
	uint8_t raw;
	int ret;

	if (data->chip_mode != SX128X_MODE_LORA) {
		return -ENOTSUP;
	}
	ret = sx128x_read_cmd(dev, SX128X_CMD_GET_RSSI_INST, &raw, 1);

	if (ret == 0) {
		/* RSSI is -value/2 dBm */
		*rssi = -((int16_t)raw) / 2;
	}
	return ret;
}

static int sx128x_lora_test_cw(const struct device *dev, uint32_t frequency, int8_t tx_power,
			       uint16_t duration)
{
	struct sx128x_data *data = dev->data;
	uint8_t type = SX128X_PACKET_TYPE_LORA;
	int ret;

	if (frequency < SX128X_FREQ_MIN_HZ || frequency > SX128X_FREQ_MAX_HZ) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		k_mutex_unlock(&data->lock);
		return -EBUSY;
	}

	ret = sx128x_write_cmd(dev, SX128X_CMD_SET_PACKET_TYPE, &type, 1);
	if (ret == 0) {
		data->chip_mode = SX128X_MODE_LORA;
		ret = sx128x_config_carrier(dev, frequency, tx_power);
	}
	if (ret == 0) {
		sx128x_rf(dev, SX128X_RF_TX);
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_TX_CONTINUOUS_WAVE, NULL, 0);
	}
	if (ret < 0) {
		sx128x_rf(dev, SX128X_RF_OFF);
		sx128x_set_standby(dev);
		data->dirty = true;
		k_mutex_unlock(&data->lock);
		return ret;
	}
	data->state = SX128X_CW;
	k_mutex_unlock(&data->lock);

	k_sleep(K_SECONDS(duration));

	k_mutex_lock(&data->lock, K_FOREVER);
	sx128x_rf(dev, SX128X_RF_OFF);
	ret = sx128x_set_standby(dev);
	/* The carrier is the test's, not lora_config's: write that back before the next use */
	data->dirty = true;
	data->state = SX128X_IDLE;
	k_mutex_unlock(&data->lock);

	return ret;
}

static DEVICE_API(lora, sx128x_lora_api) = {
	.config = sx128x_lora_config,
	.airtime = sx128x_airtime,
	.send = sx128x_lora_send,
	.send_async = sx128x_lora_send_async,
	.recv = sx128x_lora_recv,
	.recv_async = sx128x_lora_recv_async,
	.rssi = sx128x_lora_rssi,
	.test_cw = sx128x_lora_test_cw,
};

/* ---- FLRC, GFSK and BLE (zsdr/sx128x_modes.h) ---- */

static const struct {
	uint8_t code;
	uint32_t rb_hz;
} gfsk_rates[] = {
	{SX128X_GFSK_BR_2000_BW_2400, 2000000}, {SX128X_GFSK_BR_1600_BW_2400, 1600000},
	{SX128X_GFSK_BR_1000_BW_2400, 1000000}, {SX128X_GFSK_BR_1000_BW_1200, 1000000},
	{SX128X_GFSK_BR_800_BW_2400, 800000},   {SX128X_GFSK_BR_800_BW_1200, 800000},
	{SX128X_GFSK_BR_500_BW_1200, 500000},   {SX128X_GFSK_BR_500_BW_600, 500000},
	{SX128X_GFSK_BR_400_BW_1200, 400000},   {SX128X_GFSK_BR_400_BW_600, 400000},
	{SX128X_GFSK_BR_250_BW_600, 250000},    {SX128X_GFSK_BR_250_BW_300, 250000},
	{SX128X_GFSK_BR_125_BW_300, 125000},
};

uint32_t sx128x_gfsk_rb_hz(enum sx128x_gfsk_rate rate)
{
	for (size_t i = 0; i < ARRAY_SIZE(gfsk_rates); i++) {
		if (gfsk_rates[i].code == rate) {
			return gfsk_rates[i].rb_hz;
		}
	}
	return 0;
}

uint32_t sx128x_flrc_rb_hz(enum sx128x_flrc_rate rate)
{
	switch (rate) {
	case SX128X_FLRC_BR_1300_BW_1200:
		return 1300000;
	case SX128X_FLRC_BR_1040_BW_1200:
		return 1040000;
	case SX128X_FLRC_BR_650_BW_600:
		return 650000;
	case SX128X_FLRC_BR_520_BW_600:
		return 520000;
	case SX128X_FLRC_BR_325_BW_300:
		return 325000;
	case SX128X_FLRC_BR_260_BW_300:
		return 260000;
	default:
		return 0;
	}
}

void sx128x_flrc_cfg_default(struct sx128x_flrc_cfg *cfg)
{
	*cfg = (struct sx128x_flrc_cfg){
		.rate = SX128X_FLRC_BR_1300_BW_1200,
		.cr = SX128X_FLRC_CR_1_2,
		.bt = SX128X_BT_0_5,
		.agc_preamble = SX128X_FLRC_PREAMBLE_32,
		.sync_word_32 = true,
		.sync_match = SX128X_SYNC_MATCH_1,
		.sync_word = {0x8C432E8C, 0x8C432E8C, 0x8C432E8C},
		.header = SX128X_HEADER_VARIABLE,
		.payload_len = SX128X_FLRC_PAYLOAD_MAX,
		.crc = SX128X_FLRC_CRC_CODE1,
	};
}

void sx128x_gfsk_cfg_default(struct sx128x_gfsk_cfg *cfg)
{
	*cfg = (struct sx128x_gfsk_cfg){
		.rate = SX128X_GFSK_BR_1000_BW_2400,
		.mod_index = SX128X_MOD_IND_0_50,
		.bt = SX128X_BT_0_5,
		.preamble_bits = 16,
		.sync_len = 4,
		.sync_match = SX128X_SYNC_MATCH_1,
		.sync_word = {{0x2D, 0xD4, 0x2D, 0xD4}, {0x2D, 0xD4, 0x2D, 0xD4},
			      {0x2D, 0xD4, 0x2D, 0xD4}},
		.header = SX128X_HEADER_VARIABLE,
		.payload_len = 255,
		.crc_bytes = 2,
	};
}

void sx128x_ble_cfg_default(struct sx128x_ble_cfg *cfg)
{
	*cfg = (struct sx128x_ble_cfg){
		.rate = SX128X_GFSK_BR_1000_BW_1200,
		.mod_index = SX128X_MOD_IND_0_50,
		.bt = SX128X_BT_0_5,
		.state = SX128X_BLE_PAYLOAD_MAX_255,
		.crc = true,
		.whitening = true,
		.access_address = 0x8E89BED6,
		.crc_init_set = true,
		.crc_init = 0x555555,
	};
}

static bool bt_valid(enum sx128x_bt filter)
{
	return filter == SX128X_BT_OFF || filter == SX128X_BT_1_0 || filter == SX128X_BT_0_5;
}

static int sx128x_flrc_validate(const struct sx128x_flrc_cfg *cfg)
{
	if (cfg == NULL || sx128x_flrc_rb_hz(cfg->rate) == 0 || !bt_valid(cfg->bt) ||
	    (cfg->cr != SX128X_FLRC_CR_1_2 && cfg->cr != SX128X_FLRC_CR_3_4 &&
	     cfg->cr != SX128X_FLRC_CR_1_0)) {
		return -EINVAL;
	}
	/* Table 13-34: 4 bits (0x00) is reserved, the others are 0x10 to 0x70 */
	if (cfg->agc_preamble < SX128X_FLRC_PREAMBLE_8 || cfg->agc_preamble > SX128X_FLRC_PREAMBLE_32 ||
	    (cfg->agc_preamble & 0x0F) != 0) {
		return -EINVAL;
	}
	if (cfg->sync_match > SX128X_SYNC_MATCH_ALL || (!cfg->sync_word_32 && cfg->sync_match != 0)) {
		return -EINVAL;
	}
	/* Below 1.3 Mb/s the AGC preamble is at least 16 bits */
	if (cfg->rate != SX128X_FLRC_BR_1300_BW_1200 && cfg->agc_preamble < SX128X_FLRC_PREAMBLE_16) {
		return -EINVAL;
	}
	if ((cfg->header != SX128X_HEADER_FIXED && cfg->header != SX128X_HEADER_VARIABLE) ||
	    cfg->payload_len < SX128X_FLRC_PAYLOAD_MIN || cfg->payload_len > SX128X_FLRC_PAYLOAD_MAX ||
	    (cfg->crc != SX128X_FLRC_CRC_OFF && cfg->crc != SX128X_FLRC_CRC_CODE1 &&
	     cfg->crc != SX128X_FLRC_CRC_CODE2 && cfg->crc != SX128X_FLRC_CRC_CODE3) ||
	    (cfg->sync_tolerance_set && cfg->sync_tolerance > SX128X_SYNC_TOLERANCE_MAX)) {
		return -EINVAL;
	}
	return 0;
}

static int sx128x_gfsk_validate(const struct sx128x_gfsk_cfg *cfg)
{
	if (cfg == NULL || sx128x_gfsk_rb_hz(cfg->rate) == 0 || !bt_valid(cfg->bt) ||
	    cfg->mod_index > SX128X_MOD_IND_4_00) {
		return -EINVAL;
	}
	if (cfg->preamble_bits < 4 || cfg->preamble_bits > 32 || (cfg->preamble_bits % 4) != 0 ||
	    cfg->sync_len < 1 || cfg->sync_len > SX128X_GFSK_SYNC_SLOT_LEN ||
	    cfg->sync_match > SX128X_SYNC_MATCH_ALL) {
		return -EINVAL;
	}
	/* At least 8 preamble bits from 1 Mb/s up, 16 below */
	if (cfg->preamble_bits < (sx128x_gfsk_rb_hz(cfg->rate) >= 1000000 ? 8 : 16)) {
		return -EINVAL;
	}
	if ((cfg->header != SX128X_HEADER_FIXED && cfg->header != SX128X_HEADER_VARIABLE) ||
	    cfg->crc_bytes > 2 ||
	    (cfg->header == SX128X_HEADER_VARIABLE && cfg->payload_len == 0) ||
	    (cfg->sync_tolerance_set && cfg->sync_tolerance > SX128X_SYNC_TOLERANCE_MAX)) {
		return -EINVAL;
	}
	return 0;
}

static int sx128x_ble_validate(const struct sx128x_ble_cfg *cfg)
{
	if (cfg == NULL || sx128x_gfsk_rb_hz(cfg->rate) == 0 || !bt_valid(cfg->bt) ||
	    cfg->mod_index > SX128X_MOD_IND_4_00 || cfg->crc_init > 0xFFFFFF) {
		return -EINVAL;
	}
	if (cfg->state != SX128X_BLE_PAYLOAD_MAX_31 && cfg->state != SX128X_BLE_PAYLOAD_MAX_37 &&
	    cfg->state != SX128X_BLE_TX_TEST_MODE && cfg->state != SX128X_BLE_PAYLOAD_MAX_255) {
		return -EINVAL;
	}
	if (cfg->test_payload > SX128X_BLE_EYESHORT_0_1 || (cfg->test_payload & 0x03) != 0) {
		return -EINVAL;
	}
	return 0;
}

/* Store the configuration and have the next mode operation program the chip */
static int sx128x_mode_store(const struct device *dev, const struct sx128x_mode_cfg *stored)
{
	struct sx128x_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		k_mutex_unlock(&data->lock);
		return -EBUSY;
	}
	data->mode_cfg = *stored;
	data->mode_cfg_set = true;
	data->dirty = true;
	k_mutex_unlock(&data->lock);

	return 0;
}

int sx128x_flrc_config(const struct device *dev, const struct sx128x_flrc_cfg *cfg)
{
	struct sx128x_mode_cfg stored = {.kind = SX128X_MODE_FLRC};
	int ret = sx128x_flrc_validate(cfg);

	if (ret < 0) {
		return ret;
	}
	stored.u.flrc = *cfg;
	return sx128x_mode_store(dev, &stored);
}

int sx128x_gfsk_config(const struct device *dev, const struct sx128x_gfsk_cfg *cfg)
{
	struct sx128x_mode_cfg stored = {.kind = SX128X_MODE_GFSK};
	int ret = sx128x_gfsk_validate(cfg);

	if (ret < 0) {
		return ret;
	}
	stored.u.gfsk = *cfg;
	return sx128x_mode_store(dev, &stored);
}

int sx128x_ble_config(const struct device *dev, const struct sx128x_ble_cfg *cfg)
{
	struct sx128x_mode_cfg stored = {.kind = SX128X_MODE_BLE};
	int ret = sx128x_ble_validate(cfg);

	if (ret < 0) {
		return ret;
	}
	stored.u.ble = *cfg;
	return sx128x_mode_store(dev, &stored);
}

enum sx128x_mode sx128x_get_mode(const struct device *dev)
{
	struct sx128x_data *data = dev->data;

	return data->chip_mode;
}

static int sx128x_write_be(const struct device *dev, uint16_t addr, uint32_t val, size_t len)
{
	uint8_t buf[4];

	for (size_t i = 0; i < len; i++) {
		buf[i] = (uint8_t)(val >> (8 * (len - 1 - i)));
	}
	return sx128x_write_regs(dev, addr, buf, len);
}

static int sx128x_mode_crc_regs(const struct device *dev, bool custom, uint16_t poly,
				uint16_t seed)
{
	struct sx128x_data *data = dev->data;
	int ret;

	if (!custom) {
		/* BLE writes its CRC init over these, so put the reset state back */
		return sx128x_write_regs(dev, SX128X_REG_CRC_POLY, data->crc_regs_reset,
					 sizeof(data->crc_regs_reset));
	}
	ret = sx128x_write_be(dev, SX128X_REG_CRC_POLY, poly, 2);
	if (ret == 0) {
		ret = sx128x_write_be(dev, SX128X_REG_CRC_SEED, seed, 2);
	}
	return ret;
}

/* Low nibble of 0x09CD; the upper bits keep what the chip has */
static int sx128x_write_sync_tolerance(const struct device *dev, uint8_t tolerance)
{
	uint8_t val;
	int ret = sx128x_read_regs(dev, SX128X_REG_SYNC_TOLERANCE, &val, 1);

	if (ret < 0) {
		return ret;
	}
	val = (uint8_t)((val & 0xF0) | (tolerance & SX128X_SYNC_TOLERANCE_MAX));
	return sx128x_write_regs(dev, SX128X_REG_SYNC_TOLERANCE, &val, 1);
}

static int sx128x_flrc_regs(const struct device *dev, const struct sx128x_flrc_cfg *cfg)
{
	static const uint16_t slot[3] = {SX128X_REG_FLRC_SYNC_1, SX128X_REG_FLRC_SYNC_2,
					 SX128X_REG_FLRC_SYNC_3};
	int ret = 0;

	for (int i = 0; ret == 0 && cfg->sync_word_32 && i < 3; i++) {
		ret = sx128x_write_be(dev, slot[i], cfg->sync_word[i], 4);
	}
	if (ret == 0 && cfg->sync_tolerance_set) {
		ret = sx128x_write_sync_tolerance(dev, cfg->sync_tolerance);
	}
	if (ret == 0 && cfg->crc != SX128X_FLRC_CRC_OFF) {
		ret = sx128x_mode_crc_regs(dev, cfg->crc_custom, cfg->crc_poly, cfg->crc_seed);
	}
	return ret;
}

static int sx128x_gfsk_regs(const struct device *dev, const struct sx128x_gfsk_cfg *cfg)
{
	static const uint16_t slot[3] = {SX128X_REG_GFSK_SYNC_1, SX128X_REG_GFSK_SYNC_2,
					 SX128X_REG_GFSK_SYNC_3};
	int ret = 0;

	/* A word of n bytes sits in the last n bytes of its 5 byte slot */
	for (int i = 0; ret == 0 && cfg->sync_match != 0 && i < 3; i++) {
		ret = sx128x_write_regs(dev, slot[i] + SX128X_GFSK_SYNC_SLOT_LEN - cfg->sync_len,
					cfg->sync_word[i], cfg->sync_len);
	}
	if (ret == 0 && cfg->sync_tolerance_set) {
		ret = sx128x_write_sync_tolerance(dev, cfg->sync_tolerance);
	}
	if (ret == 0 && cfg->crc_bytes != 0) {
		ret = sx128x_mode_crc_regs(dev, cfg->crc_custom, cfg->crc_poly, cfg->crc_seed);
	}
	return ret;
}

/* Write the selected mode to the chip: type, channel, power, modulation, registers */
static int sx128x_mode_apply(const struct device *dev)
{
	struct sx128x_data *data = dev->data;
	const struct sx128x_mode_cfg *stored = &data->mode_cfg;
	uint8_t type = (uint8_t)stored->kind;
	uint8_t mod[3];
	int ret;

	switch (stored->kind) {
	case SX128X_MODE_FLRC:
		mod[0] = stored->u.flrc.rate;
		mod[1] = stored->u.flrc.cr;
		mod[2] = stored->u.flrc.bt;
		break;
	case SX128X_MODE_GFSK:
		mod[0] = stored->u.gfsk.rate;
		mod[1] = stored->u.gfsk.mod_index;
		mod[2] = stored->u.gfsk.bt;
		break;
	default:
		mod[0] = stored->u.ble.rate;
		mod[1] = stored->u.ble.mod_index;
		mod[2] = stored->u.ble.bt;
		break;
	}

	ret = sx128x_write_cmd(dev, SX128X_CMD_SET_PACKET_TYPE, &type, 1);
	if (ret == 0) {
		data->chip_mode = stored->kind;
		/* The channel and the power of lora_config(), the power through the clamp */
		ret = sx128x_config_carrier(dev, data->config.frequency, data->config.tx_power);
	}
	if (ret == 0) {
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_MODULATION_PARAMS, mod, sizeof(mod));
	}
	if (ret == 0) {
		switch (stored->kind) {
		case SX128X_MODE_FLRC:
			ret = sx128x_flrc_regs(dev, &stored->u.flrc);
			break;
		case SX128X_MODE_GFSK:
			ret = sx128x_gfsk_regs(dev, &stored->u.gfsk);
			break;
		default:
			ret = sx128x_write_be(dev, SX128X_REG_FLRC_SYNC_1, stored->u.ble.access_address,
					      4);
			if (ret == 0 && stored->u.ble.crc_init_set) {
				ret = sx128x_write_be(dev, SX128X_REG_BLE_CRC_INIT,
						      stored->u.ble.crc_init, 3);
			} else if (ret == 0) {
				/* No seed of FLRC or GFSK carries over: the reset state */
				ret = sx128x_write_regs(dev, SX128X_REG_BLE_CRC_INIT,
							&data->crc_regs_reset[1],
							SX128X_BLE_CRC_INIT_LEN);
			}
			break;
		}
	}
	data->dirty = ret != 0;

	return ret;
}

static uint8_t sync_match_code(uint8_t mask)
{
	return (uint8_t)(mask << 4);
}

static uint8_t crc_code(uint8_t bytes)
{
	return (uint8_t)(bytes << SX128X_CRC_BYTES_SHIFT);
}

/* SetPacketParams of the next operation; @p len is the payload length of a transmission */
static int sx128x_mode_set_packet_params(const struct device *dev, uint8_t len, bool is_tx)
{
	struct sx128x_data *data = dev->data;
	const struct sx128x_mode_cfg *stored = &data->mode_cfg;
	uint8_t buf[7] = {0};

	switch (stored->kind) {
	case SX128X_MODE_FLRC: {
		const struct sx128x_flrc_cfg *cfg = &stored->u.flrc;

		buf[0] = cfg->agc_preamble;
		buf[1] = cfg->sync_word_32 ? SX128X_FLRC_SYNC_32 : SX128X_FLRC_SYNC_NONE;
		buf[2] = sync_match_code(cfg->sync_match);
		buf[3] = cfg->header;
		buf[4] = is_tx ? len : cfg->payload_len;
		buf[5] = cfg->crc;
		/* No whitening in FLRC: the datasheet wants the parameter always set to disabled */
		buf[6] = SX128X_FLRC_WHITENING_OFF;
		break;
	}
	case SX128X_MODE_GFSK: {
		const struct sx128x_gfsk_cfg *cfg = &stored->u.gfsk;

		buf[0] = (uint8_t)(((cfg->preamble_bits / 4) - 1) << 4);
		buf[1] = (uint8_t)((cfg->sync_len - 1) * 2);
		buf[2] = sync_match_code(cfg->sync_match);
		buf[3] = cfg->header;
		buf[4] = is_tx ? len : cfg->payload_len;
		buf[5] = crc_code(cfg->crc_bytes);
		buf[6] = cfg->whitening ? SX128X_GFSK_WHITENING_ON : SX128X_GFSK_WHITENING_OFF;
		break;
	}
	default: {
		const struct sx128x_ble_cfg *cfg = &stored->u.ble;

		/* Four parameters; the other three must be sent as 0 */
		buf[0] = cfg->state;
		buf[1] = cfg->crc ? SX128X_BLE_CRC_3B : 0x00;
		buf[2] = cfg->test_payload;
		buf[3] = cfg->whitening ? SX128X_GFSK_WHITENING_ON : SX128X_GFSK_WHITENING_OFF;
		break;
	}
	}

	return sx128x_write_cmd(dev, SX128X_CMD_SET_PACKET_PARAMS, buf, sizeof(buf));
}

/* Longest BLE payload of a connection state, Table 13-20 */
static uint16_t ble_payload_max(enum sx128x_ble_state state)
{
	switch (state) {
	case SX128X_BLE_PAYLOAD_MAX_31:
		return 31;
	case SX128X_BLE_PAYLOAD_MAX_37:
		return 37;
	default:
		return 255;
	}
}

static int sx128x_mode_check_tx_len(const struct sx128x_mode_cfg *stored, const uint8_t *buf,
				    uint16_t len)
{
	switch (stored->kind) {
	case SX128X_MODE_FLRC:
		if (len < SX128X_FLRC_PAYLOAD_MIN || len > SX128X_FLRC_PAYLOAD_MAX ||
		    (stored->u.flrc.header == SX128X_HEADER_FIXED && len != stored->u.flrc.payload_len)) {
			return -EINVAL;
		}
		return 0;
	case SX128X_MODE_GFSK:
		if (len > 255) {
			return -EINVAL;
		}
		return (stored->u.gfsk.header == SX128X_HEADER_FIXED && len != stored->u.gfsk.payload_len)
			       ? -EINVAL
			       : 0;
	default:
		/* The PDU header is part of the buffer: its length byte must say what follows */
		if (len < 2 || len > SX128X_MODE_FIFO_SIZE || buf[1] != len - 2 ||
		    len - 2 > ble_payload_max(stored->u.ble.state)) {
			return -EINVAL;
		}
		return 0;
	}
}

/* Everything a mode operation needs before the radio is keyed. Called with the lock held. */
static int sx128x_mode_prepare(const struct device *dev, uint8_t len, bool is_tx)
{
	struct sx128x_data *data = dev->data;
	uint8_t base[2] = {0, 0};
	int ret = 0;

	if (!data->configured || !data->mode_cfg_set) {
		return -EINVAL;
	}
	if (data->dirty || data->chip_mode != data->mode_cfg.kind) {
		ret = sx128x_mode_apply(dev);
	}
	if (ret == 0) {
		ret = sx128x_set_dio_irq_params(dev, SX128X_IRQ_MASK);
	}
	if (ret == 0) {
		ret = sx128x_clear_irq_status(dev, SX128X_IRQ_ALL);
	}
	if (ret == 0) {
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_BUFFER_BASE_ADDRESS, base, sizeof(base));
	}
	if (ret == 0) {
		ret = sx128x_mode_set_packet_params(dev, len, is_tx);
	}
	return ret;
}

/* A finished reception of FLRC, GFSK or BLE: the length, or a negative errno */
static int sx128x_read_mode_packet(const struct device *dev, uint16_t irq)
{
	struct sx128x_data *data = dev->data;
	struct sx128x_rx_info *info = &data->rx_info;
	uint8_t status[5];
	uint8_t buffer_status[2];
	size_t len;
	int ret;

	*info = (struct sx128x_rx_info){0};
	if ((irq & SX128X_IRQ_HEADER_ERROR) != 0) {
		data->mode_header_errors++;
		return -EIO;
	}
	if ((irq & SX128X_IRQ_CRC_ERROR) != 0) {
		data->mode_crc_errors++;
	}

	/* packetStatus[7:0] is RFU, then rssiSync, the errors, the status and the sync byte */
	ret = sx128x_read_cmd(dev, SX128X_CMD_GET_PACKET_STATUS, status, sizeof(status));
	if (ret < 0) {
		return ret;
	}
	info->rssi_dbm = -((int16_t)status[1]) / 2;
	info->errors = status[2];
	info->sync = status[4];
	info->sync_slot = (status[4] & 0x07) == 0x01 ? 1 : (status[4] & 0x07) == 0x02 ? 2
						     : (status[4] & 0x07) == 0x04 ? 3 : 0;
	info->sync_error = (status[2] & SX128X_PKT_ERR_SYNC) != 0;
	info->length_error = (status[2] & SX128X_PKT_ERR_LENGTH) != 0;
	info->crc_error = (status[2] & SX128X_PKT_ERR_CRC) != 0 || (irq & SX128X_IRQ_CRC_ERROR) != 0;
	info->abort = (status[2] & SX128X_PKT_ERR_ABORT) != 0;
	info->header_received = (status[2] & SX128X_PKT_HEADER_RX) != 0;
	data->rssi_dbm = info->rssi_dbm;
	data->snr_qdb = 0;

	ret = sx128x_read_cmd(dev, SX128X_CMD_GET_RX_BUFFER_STATUS, buffer_status,
			     sizeof(buffer_status));
	if (ret < 0) {
		return ret;
	}
	len = buffer_status[0];
	if (data->mode_cfg.kind == SX128X_MODE_BLE) {
		/* The length is the PDU's; the FIFO also holds its 2 byte header */
		len += 2;
	}
	/* The data buffer ends at 256: a frame that runs past it is cut, and says so */
	if (len > SX128X_MODE_FIFO_SIZE - buffer_status[1]) {
		len = SX128X_MODE_FIFO_SIZE - buffer_status[1];
		info->truncated = true;
	}
	if (len > 0) {
		ret = sx128x_read_buffer(dev, buffer_status[1], data->rx_buf, len);
		if (ret < 0) {
			return ret;
		}
	}

	return (int)len;
}

/* The host's wait for the interrupt: the sum of K_MSEC arguments must not wrap */
static k_timeout_t sx128x_mode_wait(uint32_t timeout_ms, uint32_t margin_ms)
{
	return K_MSEC(MIN(timeout_ms, UINT32_MAX / 2) + margin_ms);
}

int sx128x_mode_tx(const struct device *dev, const uint8_t *buf, uint16_t len, uint32_t timeout_ms)
{
	struct sx128x_data *data = dev->data;
	int ret;

	if (timeout_ms == 0 || (buf == NULL && len != 0)) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		ret = -EBUSY;
		goto out;
	}
	if (!data->mode_cfg_set) {
		ret = -EINVAL;
		goto out;
	}
	ret = sx128x_mode_check_tx_len(&data->mode_cfg, buf, len);
	if (ret == 0) {
		ret = sx128x_mode_prepare(dev, (uint8_t)MIN(len, 255), true);
	}
	if (ret == 0 && len > 0) {
		ret = sx128x_write_buffer(dev, 0, buf, len);
	}
	if (ret == 0) {
		data->state = SX128X_TX;
		data->waiter = true;
		data->finished = false;
		data->tx_signal = NULL;
		k_sem_reset(&data->done);

		sx128x_rf(dev, SX128X_RF_TX);
		ret = sx128x_set_tx(dev, timeout_ms);
		if (ret < 0) {
			sx128x_rf(dev, SX128X_RF_OFF);
			sx128x_set_standby(dev);
			data->state = SX128X_IDLE;
			data->waiter = false;
		}
	}
out:
	k_mutex_unlock(&data->lock);
	if (ret < 0) {
		return ret;
	}

	ret = k_sem_take(&data->done, sx128x_mode_wait(timeout_ms, 2 * SX128X_TX_TIMEOUT_MARGIN_MS));

	k_mutex_lock(&data->lock, K_FOREVER);
	if (ret < 0 && k_sem_take(&data->done, K_NO_WAIT) < 0) {
		/* The interrupt was lost: stop the radio */
		LOG_ERR("TX wait timeout");
		sx128x_rf(dev, SX128X_RF_OFF);
		sx128x_set_standby(dev);
		data->result = -ETIMEDOUT;
	}
	ret = data->result;
	data->state = SX128X_IDLE;
	data->waiter = false;
	k_mutex_unlock(&data->lock);

	return ret;
}

int sx128x_mode_rx(const struct device *dev, uint8_t *buf, uint16_t size, uint32_t timeout_ms,
		   struct sx128x_rx_info *info)
{
	struct sx128x_data *data = dev->data;
	int ret;

	if (buf == NULL) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		k_mutex_unlock(&data->lock);
		return -EBUSY;
	}

	ret = sx128x_mode_prepare(dev, 0, false);
	if (ret == 0) {
		data->state = SX128X_RX;
		data->waiter = true;
		data->finished = false;
		k_sem_reset(&data->done);
		ret = sx128x_rx_arm(dev, timeout_ms);
		if (ret < 0) {
			data->state = SX128X_IDLE;
			data->waiter = false;
		}
	}
	k_mutex_unlock(&data->lock);
	if (ret < 0) {
		return ret;
	}

	ret = k_sem_take(&data->done, timeout_ms == 0 ? K_FOREVER
						       : sx128x_mode_wait(timeout_ms,
									  SX128X_TX_TIMEOUT_MARGIN_MS));

	k_mutex_lock(&data->lock, K_FOREVER);
	if (ret < 0 && k_sem_take(&data->done, K_NO_WAIT) < 0) {
		/* Nothing came: stop the receiver */
		sx128x_rf(dev, SX128X_RF_OFF);
		sx128x_set_standby(dev);
		data->result = -EAGAIN;
	}
	ret = data->result;
	if (ret >= 0) {
		bool cut = ret > size;

		ret = MIN(ret, size);
		memcpy(buf, data->rx_buf, ret);
		if (info != NULL) {
			*info = data->rx_info;
			info->truncated = info->truncated || cut;
		}
	}
	data->state = SX128X_IDLE;
	data->waiter = false;
	k_mutex_unlock(&data->lock);

	return ret;
}

/* ---- Extensions (zsdr/lora_sx128x.h) ---- */

int sx128x_set_ext(const struct device *dev, const struct sx128x_ext *ext)
{
	struct sx128x_data *data = dev->data;

	if (ext->li_cr != 0 && li_cr_code(ext->li_cr) < 0) {
		return -EINVAL;
	}
	if (ext->implicit_header && ext->payload_len == 0) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		k_mutex_unlock(&data->lock);
		return -EBUSY;
	}
	data->ext = *ext;
	data->ext_set = true;
	data->dirty = true;
	k_mutex_unlock(&data->lock);

	return 0;
}

int sx128x_read_reg(const struct device *dev, uint16_t addr, uint8_t *val)
{
	return sx128x_read_regs(dev, addr, val, 1);
}

int sx128x_write_reg(const struct device *dev, uint16_t addr, uint8_t val)
{
	return sx128x_write_regs(dev, addr, &val, 1);
}

int sx128x_get_packet_status(const struct device *dev, int16_t *rssi_dbm, int8_t *snr_qdb)
{
	struct sx128x_data *data = dev->data;

	*rssi_dbm = data->rssi_dbm;
	*snr_qdb = data->snr_qdb;
	return 0;
}

int sx128x_get_rx_errors(const struct device *dev, uint32_t *crc_errors, uint32_t *header_errors)
{
	struct sx128x_data *data = dev->data;

	*crc_errors = data->crc_errors;
	*header_errors = data->header_errors;
	return 0;
}

int sx128x_get_mode_rx_errors(const struct device *dev, uint32_t *crc_errors,
			      uint32_t *header_errors)
{
	struct sx128x_data *data = dev->data;

	*crc_errors = data->mode_crc_errors;
	*header_errors = data->mode_header_errors;
	return 0;
}

int sx128x_get_fei_hz(const struct device *dev, uint32_t bw_hz, int32_t *frequency_error_hz)
{
	struct sx128x_data *data = dev->data;
	uint8_t buf[3];
	int32_t raw;
	int ret;

	/* The FEI registers belong to the LoRa modem: -ENOTSUP after a mode call until LoRa runs again */
	if (data->chip_mode != SX128X_MODE_LORA) {
		return -ENOTSUP;
	}
	ret = sx128x_read_regs(dev, SX128X_REG_LORA_FEI, buf, sizeof(buf));
	if (ret < 0) {
		return ret;
	}

	raw = ((int32_t)(buf[0] & 0x0F) << 16) | ((int32_t)buf[1] << 8) | buf[2];
	if ((raw & BIT(19)) != 0) {
		raw -= BIT(20);
	}
	/* RadioLib: raw * 1.55 / (1600 / bw in kHz) */
	*frequency_error_hz = (int32_t)((int64_t)raw * bw_hz * 155 / 160000000);
	return 0;
}

int sx128x_tx_continuous_preamble(const struct device *dev)
{
	struct sx128x_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != SX128X_IDLE) {
		ret = -EBUSY;
		goto out;
	}

	ret = sx128x_prepare(dev, SX128X_MAX_PAYLOAD_LEN);
	if (ret == 0) {
		sx128x_rf(dev, SX128X_RF_TX);
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_TX_CONTINUOUS_PREAMBLE, NULL, 0);
		if (ret < 0) {
			sx128x_rf(dev, SX128X_RF_OFF);
			sx128x_set_standby(dev);
		} else {
			data->state = SX128X_TX_CONT;
		}
	}
out:
	k_mutex_unlock(&data->lock);
	return ret;
}

int sx128x_standby(const struct device *dev)
{
	struct sx128x_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);

	sx128x_rf(dev, SX128X_RF_OFF);
	ret = sx128x_set_standby(dev);

	switch (data->state) {
	case SX128X_TX:
	case SX128X_RX:
		if (!data->finished) {
			/* Wakes the blocked call, or raises the signal and ends the send */
			sx128x_finish(dev, -ECANCELED);
		}
		break;
	case SX128X_RX_ASYNC:
		data->rx_cb = NULL;
		data->state = SX128X_IDLE;
		break;
	case SX128X_TX_CONT:
		data->state = SX128X_IDLE;
		break;
	default:
		break;
	}

	k_mutex_unlock(&data->lock);
	return ret;
}

/* ---- Init ---- */

static int sx128x_gpio_out(const struct gpio_dt_spec *pin, gpio_flags_t flags, const char *name)
{
	int ret;

	if (pin->port == NULL) {
		return 0;
	}
	if (!gpio_is_ready_dt(pin)) {
		LOG_ERR("%s GPIO not ready", name);
		return -ENODEV;
	}
	ret = gpio_pin_configure_dt(pin, flags);
	if (ret < 0) {
		LOG_ERR("Failed to configure %s: %d", name, ret);
	}
	return ret;
}

static int sx128x_chip_init(const struct device *dev)
{
	const struct sx128x_config *cfg = dev->config;
	struct sx128x_data *data = dev->data;
	uint8_t type = SX128X_PACKET_TYPE_LORA;
	uint8_t regulator = cfg->regulator_ldo ? SX128X_REGULATOR_LDO : SX128X_REGULATOR_DCDC;
	int ret;

	if (cfg->reset.port != NULL) {
		gpio_pin_set_dt(&cfg->reset, 1);
		k_msleep(SX128X_RESET_PULSE_MS);
		gpio_pin_set_dt(&cfg->reset, 0);
	}
	/* Without a reset line the chip is as the power-on reset left it */
	k_msleep(SX128X_RESET_WAIT_MS);
	ret = sx128x_wait_busy(dev);
	if (ret < 0) {
		LOG_ERR("Reset failed: %d", ret);
		return ret;
	}

	ret = sx128x_set_standby(dev);
	if (ret == 0) {
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_REGULATOR_MODE, &regulator, 1);
	}
	if (ret == 0) {
		ret = sx128x_write_cmd(dev, SX128X_CMD_SET_PACKET_TYPE, &type, 1);
	}
	if (ret == 0) {
		ret = sx128x_clear_irq_status(dev, SX128X_IRQ_ALL);
	}
	if (ret < 0) {
		LOG_ERR("Chip setup failed: %d", ret);
		return ret;
	}

	/* Read the packet type back as a proof of SPI: a stuck MISO reads 0x00 or 0xFF */
	type = 0xFF;
	ret = sx128x_read_cmd(dev, SX128X_CMD_GET_PACKET_TYPE, &type, 1);
	if (ret < 0 || type != SX128X_PACKET_TYPE_LORA) {
		LOG_ERR("Packet type readback failed: ret=%d type=0x%02x", ret, type);
		return ret < 0 ? ret : -EIO;
	}

	/* The reset state of the CRC registers, before any mode writes them */
	ret = sx128x_read_regs(dev, SX128X_REG_CRC_POLY, data->crc_regs_reset,
			       sizeof(data->crc_regs_reset));
	if (ret < 0) {
		LOG_ERR("Chip setup failed: %d", ret);
		return ret;
	}

	return 0;
}

static int sx128x_init(const struct device *dev)
{
	const struct sx128x_config *cfg = dev->config;
	struct sx128x_data *data = dev->data;
	int ret;

	data->dev = dev;
	data->chip_mode = SX128X_MODE_LORA;
	k_mutex_init(&data->bus_lock);
	k_mutex_init(&data->lock);
	k_sem_init(&data->done, 0, 1);
	k_work_init(&data->irq_work, sx128x_irq_work_handler);

	if (!spi_is_ready_dt(&cfg->spi)) {
		LOG_ERR("SPI bus not ready");
		return -ENODEV;
	}

	/* First, so the PA's switch lines are low from here on, also if the rest fails */
	ret = sx128x_gpio_out(&cfg->tx_enable, GPIO_OUTPUT_INACTIVE, "TX enable");
	if (ret < 0) {
		return ret;
	}
	ret = sx128x_gpio_out(&cfg->rx_enable, GPIO_OUTPUT_INACTIVE, "RX enable");
	if (ret < 0) {
		return ret;
	}
	ret = sx128x_gpio_out(&cfg->reset, GPIO_OUTPUT_INACTIVE, "reset");
	if (ret < 0) {
		return ret;
	}
	if (!gpio_is_ready_dt(&cfg->busy) || !gpio_is_ready_dt(&cfg->dio1)) {
		LOG_ERR("BUSY or DIO1 GPIO not ready");
		return -ENODEV;
	}
	ret = gpio_pin_configure_dt(&cfg->busy, GPIO_INPUT);
	if (ret == 0) {
		ret = gpio_pin_configure_dt(&cfg->dio1, GPIO_INPUT);
	}
	if (ret < 0) {
		LOG_ERR("Failed to configure BUSY or DIO1: %d", ret);
		return ret;
	}

	gpio_init_callback(&data->dio1_cb, sx128x_dio1_isr, BIT(cfg->dio1.pin));
	ret = gpio_add_callback(cfg->dio1.port, &data->dio1_cb);
	if (ret < 0) {
		LOG_ERR("Failed to add DIO1 callback: %d", ret);
		return ret;
	}

	ret = sx128x_chip_init(dev);
	if (ret < 0) {
		return ret;
	}

	ret = gpio_pin_interrupt_configure_dt(&cfg->dio1, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret < 0) {
		LOG_ERR("Failed to enable the DIO1 interrupt: %d", ret);
		return ret;
	}

	LOG_INF("SX1280 initialized");
	return 0;
}

#define SX128X_TX_POWER_MAX(inst)                                                                  \
	DT_INST_PROP_OR(inst, tx_power_max_dbm, SX128X_TX_POWER_MAX_DBM)

#define SX128X_INIT(inst)                                                                          \
	BUILD_ASSERT(SX128X_TX_POWER_MAX(inst) >= SX128X_TX_POWER_MIN_DBM &&                       \
			     SX128X_TX_POWER_MAX(inst) <= SX128X_TX_POWER_MAX_DBM,                 \
		     "tx-power-max-dbm is outside the chip's -18 to 13 dBm range");                \
                                                                                                   \
	static struct sx128x_data sx128x_data_##inst;                                              \
                                                                                                   \
	static const struct sx128x_config sx128x_config_##inst = {                                 \
		.spi = SPI_DT_SPEC_INST_GET(inst, SPI_WORD_SET(8) | SPI_TRANSFER_MSB),             \
		.reset = GPIO_DT_SPEC_INST_GET_OR(inst, reset_gpios, {0}),                         \
		.busy = GPIO_DT_SPEC_INST_GET(inst, busy_gpios),                                   \
		.dio1 = GPIO_DT_SPEC_INST_GET(inst, dio1_gpios),                                   \
		.tx_enable = GPIO_DT_SPEC_INST_GET_OR(inst, tx_enable_gpios, {0}),                 \
		.rx_enable = GPIO_DT_SPEC_INST_GET_OR(inst, rx_enable_gpios, {0}),                 \
		.tx_power_max_dbm = SX128X_TX_POWER_MAX(inst),                                     \
		.regulator_ldo = DT_INST_PROP(inst, regulator_ldo),                                \
	};                                                                                         \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, sx128x_init, NULL, &sx128x_data_##inst,                        \
			      &sx128x_config_##inst, POST_KERNEL, CONFIG_LORA_INIT_PRIORITY,       \
			      &sx128x_lora_api);

DT_INST_FOREACH_STATUS_OKAY(SX128X_INIT)
