/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Unit test of the FLRC, GFSK and BLE modes of drivers/lora/sx128x (zsdr/sx128x_modes.h) on
 * native_sim. The driver talks to a fake chip: an spi-emul target that logs every SPI transaction
 * byte for byte and answers the few reads, and the GPIO emulator that carries DIO1. The expected
 * bytes are written out from the datasheet tables, not computed from the driver's own constants.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/lora.h>
#include <zephyr/drivers/spi_emul.h>
#include <zephyr/ztest.h>

#include <zsdr/lora_sx128x.h>
#include <zsdr/sx128x_modes.h>

#define SX_NODE   DT_NODELABEL(sx1280)
#define DIO1_PIN  2
#define LOG_MAX   256
#define TXN_MAX   48

/* ---- The fake chip ---- */

struct txn {
	uint8_t n;
	uint8_t b[TXN_MAX];
};

static struct {
	struct txn log[LOG_MAX];
	int nlog;
	uint8_t pkt_type;
	uint16_t irq;
	/* The frame SetRx() delivers */
	bool rx_timeout;
	bool rx_crc_irq;
	uint8_t rx_data[64];
	uint8_t rx_data_len;
	uint8_t rx_reported_len;
	uint8_t rx_rssi;
	uint8_t rx_errors;
	uint8_t rx_sync;
} chip;

static const struct device *gpio_dev(void)
{
	return DEVICE_DT_GET(DT_NODELABEL(gpio0));
}

static void chip_irq_update(void)
{
	gpio_emul_input_set(gpio_dev(), DIO1_PIN, chip.irq != 0 ? 1 : 0);
}

static void chip_irq_raise(uint16_t bits)
{
	chip.irq |= bits;
	chip_irq_update();
}

static void chip_reply(const struct spi_buf_set *rx, const uint8_t *src, size_t n)
{
	if (rx == NULL || rx->count < 2 || rx->buffers[1].buf == NULL) {
		return;
	}
	size_t len = MIN(n, rx->buffers[1].len);

	memcpy(rx->buffers[1].buf, src, len);
}

static int chip_io(const struct emul *target, const struct spi_config *config,
		   const struct spi_buf_set *tx, const struct spi_buf_set *rx)
{
	struct txn *t = &chip.log[chip.nlog % LOG_MAX];
	size_t n = 0;

	ARG_UNUSED(target);
	ARG_UNUSED(config);

	for (size_t i = 0; tx != NULL && i < tx->count; i++) {
		if (tx->buffers[i].buf == NULL) {
			continue;
		}
		size_t len = MIN(tx->buffers[i].len, (size_t)TXN_MAX - n);

		memcpy(&t->b[n], tx->buffers[i].buf, len);
		n += len;
	}
	t->n = (uint8_t)n;
	chip.nlog++;

	switch (t->b[0]) {
	case 0x8A: /* SetPacketType */
		chip.pkt_type = t->b[1];
		break;
	case 0x03: { /* GetPacketType: status byte, then the type */
		chip_reply(rx, &chip.pkt_type, 1);
		break;
	}
	case 0x15: { /* GetIrqStatus */
		uint8_t v[2] = {(uint8_t)(chip.irq >> 8), (uint8_t)chip.irq};

		chip_reply(rx, v, 2);
		break;
	}
	case 0x97: /* ClearIrqStatus */
		chip.irq &= ~(uint16_t)((t->b[1] << 8) | t->b[2]);
		chip_irq_update();
		break;
	case 0x83: /* SetTx */
		chip_irq_raise(BIT(0));
		break;
	case 0x82: /* SetRx */
		if (chip.rx_timeout) {
			chip_irq_raise(BIT(14));
		} else {
			chip_irq_raise(BIT(1) | (chip.rx_crc_irq ? BIT(6) : 0));
		}
		break;
	case 0x1D: { /* GetPacketStatus: RFU, rssiSync, errors, status, sync */
		uint8_t v[5] = {0, chip.rx_rssi, chip.rx_errors, 0, chip.rx_sync};

		chip_reply(rx, v, sizeof(v));
		break;
	}
	case 0x17: { /* GetRxBufferStatus: payload length, start pointer */
		uint8_t v[2] = {chip.rx_reported_len, 0};

		chip_reply(rx, v, 2);
		break;
	}
	case 0x1B: /* ReadBuffer */
		chip_reply(rx, chip.rx_data, chip.rx_data_len);
		break;
	default:
		break;
	}

	return 0;
}

static const struct spi_emul_api chip_api = {.io = chip_io};

static int chip_init(const struct emul *target, const struct device *parent)
{
	ARG_UNUSED(target);
	ARG_UNUSED(parent);
	return 0;
}

EMUL_DT_DEFINE(SX_NODE, chip_init, NULL, NULL, &chip_api, NULL);

/* ---- Helpers ---- */

static const struct device *dev(void)
{
	return DEVICE_DT_GET(SX_NODE);
}

static void log_clear(void)
{
	chip.nlog = 0;
}

/* Is there a transaction of exactly these bytes since log_clear()? */
static bool has(const uint8_t *e, size_t n)
{
	for (int i = 0; i < chip.nlog && i < LOG_MAX; i++) {
		if (chip.log[i].n == n && memcmp(chip.log[i].b, e, n) == 0) {
			return true;
		}
	}
	return false;
}

#define HAS(...)                                                                                   \
	({                                                                                         \
		const uint8_t _e[] = {__VA_ARGS__};                                                \
		has(_e, sizeof(_e));                                                               \
	})

#define EXPECT_HAS(...) zassert_true(HAS(__VA_ARGS__), "missing transaction " #__VA_ARGS__)

/* Number of SetTxParams or all transactions starting with an opcode, and the highest power byte */
static int count_op(uint8_t op)
{
	int c = 0;

	for (int i = 0; i < chip.nlog && i < LOG_MAX; i++) {
		c += chip.log[i].b[0] == op;
	}
	return c;
}

static void lora_cfg_set(int8_t power)
{
	struct lora_modem_config c = {
		.frequency = 2450000000U,
		.bandwidth = BW_800_KHZ,
		.datarate = SF_7,
		.coding_rate = CR_4_5,
		.preamble_len = 12,
		.tx_power = power,
		.tx = true,
	};

	zassert_equal(lora_config(dev(), &c), 0);
}

static void flrc_cfg(struct sx128x_flrc_cfg *c)
{
	*c = (struct sx128x_flrc_cfg){
		.rate = SX128X_FLRC_BR_1300_BW_1200,
		.cr = SX128X_FLRC_CR_1_2,
		.bt = SX128X_BT_0_5,
		.agc_preamble = SX128X_FLRC_PREAMBLE_16,
		.sync_word_32 = true,
		.sync_match = SX128X_SYNC_MATCH_1,
		.sync_word = {0x11223344, 0x55667788, 0x99AABBCC},
		.header = SX128X_HEADER_VARIABLE,
		.payload_len = 20,
		.crc_bytes = 2,
	};
}

static void gfsk_cfg(struct sx128x_gfsk_cfg *c)
{
	*c = (struct sx128x_gfsk_cfg){
		.rate = SX128X_GFSK_BR_1000_BW_2400,
		.mod_index = SX128X_MOD_IND_0_50,
		.bt = SX128X_BT_0_5,
		.preamble_bits = 16,
		.sync_len = 4,
		.sync_match = SX128X_SYNC_MATCH_1,
		.sync_word = {{1, 2, 3, 4, 5}, {6, 7, 8, 9, 10}, {11, 12, 13, 14, 15}},
		.header = SX128X_HEADER_VARIABLE,
		.payload_len = 20,
		.crc_bytes = 2,
		.whitening = true,
	};
}

static void before(void *f)
{
	ARG_UNUSED(f);
	log_clear();
	chip.rx_timeout = false;
	chip.rx_crc_irq = false;
	chip.rx_data_len = 0;
	chip.rx_reported_len = 0;
	chip.rx_rssi = 0;
	chip.rx_errors = 0;
	chip.rx_sync = 0;
	lora_cfg_set(10);
	log_clear();
}

ZTEST_SUITE(sx128x_modes, NULL, NULL, before, NULL, NULL);

static const uint8_t frame8[8] = {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7};

/* ---- Tests ---- */

ZTEST(sx128x_modes, test_init)
{
	zassert_true(device_is_ready(dev()));
	zassert_equal(sx128x_get_mode(dev()), SX128X_MODE_LORA);
}

ZTEST(sx128x_modes, test_flrc_rates_cr_bt)
{
	static const uint8_t rates[] = {0x45, 0x69, 0x86, 0xAA, 0xC7, 0xEB};
	static const uint32_t rb[] = {1300000, 1040000, 650000, 520000, 325000, 260000};
	static const uint8_t crs[] = {0x00, 0x02, 0x04};
	static const uint8_t bts[] = {0x00, 0x10, 0x20};
	struct sx128x_flrc_cfg c;

	for (int r = 0; r < 6; r++) {
		zassert_equal(sx128x_flrc_rb_hz((enum sx128x_flrc_rate)rates[r]), rb[r]);
		for (int k = 0; k < 3; k++) {
			for (int b = 0; b < 3; b++) {
				flrc_cfg(&c);
				c.rate = rates[r];
				c.cr = crs[k];
				c.bt = bts[b];
				zassert_equal(sx128x_flrc_config(dev(), &c), 0);
				log_clear();
				zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
				zassert_true(HAS(0x8B, rates[r], crs[k], bts[b]),
					     "rate %02x cr %02x bt %02x", rates[r], crs[k], bts[b]);
				zassert_true(HAS(0x8A, 0x03));
				zassert_equal(sx128x_get_mode(dev()), SX128X_MODE_FLRC);
			}
		}
	}
}

ZTEST(sx128x_modes, test_flrc_frame_and_registers)
{
	struct sx128x_flrc_cfg c;

	flrc_cfg(&c);
	c.sync_match = SX128X_SYNC_MATCH_1 | SX128X_SYNC_MATCH_3;
	c.sync_tolerance_set = true;
	c.sync_tolerance = 0x05;
	c.crc_custom = true;
	c.crc_poly = 0x1021;
	c.crc_seed = 0xFFEE;
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);

	EXPECT_HAS(0x8A, 0x03);
	/* 2.45 GHz * 2^18 / 52 MHz */
	EXPECT_HAS(0x86, 0xBC, 0x76, 0x27);
	EXPECT_HAS(0x8B, 0x45, 0x00, 0x20);
	EXPECT_HAS(0x18, 0x09, 0xCF, 0x11, 0x22, 0x33, 0x44);
	EXPECT_HAS(0x18, 0x09, 0xD4, 0x55, 0x66, 0x77, 0x88);
	EXPECT_HAS(0x18, 0x09, 0xD9, 0x99, 0xAA, 0xBB, 0xCC);
	EXPECT_HAS(0x18, 0x09, 0xCD, 0x05);
	EXPECT_HAS(0x18, 0x09, 0xC6, 0x10, 0x21);
	EXPECT_HAS(0x18, 0x09, 0xC8, 0xFF, 0xEE);
	/* preamble 16, sync 32 bit, match 1+3 (0x50), variable header, length 8, CRC 2 B, no whitening */
	EXPECT_HAS(0x8C, 0x30, 0x04, 0x50, 0x20, 0x08, 0x20, 0x08);
	EXPECT_HAS(0x1A, 0x00, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7);
	/* 100 ms in 1 ms steps */
	EXPECT_HAS(0x83, 0x02, 0x00, 0x64);
	EXPECT_HAS(0x8F, 0x00, 0x00);
}

ZTEST(sx128x_modes, test_flrc_variants)
{
	struct sx128x_flrc_cfg c;

	/* No sync word, no CRC, fixed header of 12 bytes, 3 byte CRC in a second step */
	flrc_cfg(&c);
	c.sync_word_32 = false;
	c.sync_match = 0;
	c.header = SX128X_HEADER_FIXED;
	c.payload_len = 12;
	c.crc_bytes = 0;
	c.agc_preamble = SX128X_FLRC_PREAMBLE_32;
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), -EINVAL, "fixed length differs");
	uint8_t f12[12] = {0};

	zassert_equal(sx128x_mode_tx(dev(), f12, 12, 100), 0);
	EXPECT_HAS(0x8C, 0x70, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x08);
	zassert_false(HAS(0x18, 0x09, 0xCF, 0, 0, 0, 0), "sync words written without a sync word");

	flrc_cfg(&c);
	c.crc_bytes = 3;
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x8C, 0x30, 0x04, 0x10, 0x20, 0x08, 0x30, 0x08);
	c.crc_bytes = 1;
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x8C, 0x30, 0x04, 0x10, 0x20, 0x08, 0x10, 0x08);

	/* Payload under 6 bytes */
	zassert_equal(sx128x_mode_tx(dev(), frame8, 5, 100), -EINVAL);
}

ZTEST(sx128x_modes, test_config_checks)
{
	struct sx128x_flrc_cfg f;
	struct sx128x_gfsk_cfg g;
	struct sx128x_ble_cfg b;

	flrc_cfg(&f);
	f.rate = 0x01;
	zassert_equal(sx128x_flrc_config(dev(), &f), -EINVAL);
	flrc_cfg(&f);
	f.sync_word_32 = false;
	zassert_equal(sx128x_flrc_config(dev(), &f), -EINVAL, "match without sync word");
	flrc_cfg(&f);
	f.agc_preamble = 0x00;
	zassert_equal(sx128x_flrc_config(dev(), &f), -EINVAL, "4 bit preamble is reserved");
	flrc_cfg(&f);
	f.payload_len = 128;
	zassert_equal(sx128x_flrc_config(dev(), &f), -EINVAL);

	gfsk_cfg(&g);
	g.preamble_bits = 6;
	zassert_equal(sx128x_gfsk_config(dev(), &g), -EINVAL);
	gfsk_cfg(&g);
	g.sync_len = 6;
	zassert_equal(sx128x_gfsk_config(dev(), &g), -EINVAL);
	gfsk_cfg(&g);
	g.crc_bytes = 3;
	zassert_equal(sx128x_gfsk_config(dev(), &g), -EINVAL);

	sx128x_ble_cfg_default(&b);
	b.state = 0x11;
	zassert_equal(sx128x_ble_config(dev(), &b), -EINVAL);
}

ZTEST(sx128x_modes, test_gfsk_modulation)
{
	/* 0.25 Mb/s: 0xCE (BW 0.6 MHz), 1 Mb/s: 0x4C (BW 2.4 MHz), 2 Mb/s: 0x04 */
	static const struct {
		uint8_t rate;
		uint32_t hz;
	} rates[] = {{0xCE, 250000}, {0x4C, 1000000}, {0x04, 2000000}};
	static const struct {
		uint8_t code;
	} h[] = {{0x01} /* 0.5 */, {0x03} /* 1.0 */};
	struct sx128x_gfsk_cfg c;

	for (int r = 0; r < 3; r++) {
		zassert_equal(sx128x_gfsk_rb_hz((enum sx128x_gfsk_rate)rates[r].rate),
			      rates[r].hz);
		for (int i = 0; i < 2; i++) {
			gfsk_cfg(&c);
			c.rate = rates[r].rate;
			c.mod_index = h[i].code;
			zassert_equal(sx128x_gfsk_config(dev(), &c), 0);
			log_clear();
			zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
			zassert_true(HAS(0x8A, 0x00));
			zassert_true(HAS(0x8B, rates[r].rate, h[i].code, 0x20),
				     "rate %02x h %02x", rates[r].rate, h[i].code);
		}
	}
	/* The other BT codes */
	gfsk_cfg(&c);
	c.bt = SX128X_BT_OFF;
	zassert_equal(sx128x_gfsk_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x8B, 0x4C, 0x01, 0x00);
	c.bt = SX128X_BT_1_0;
	zassert_equal(sx128x_gfsk_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x8B, 0x4C, 0x01, 0x10);
}

ZTEST(sx128x_modes, test_gfsk_packet_and_registers)
{
	struct sx128x_gfsk_cfg c;

	gfsk_cfg(&c);
	c.sync_match = SX128X_SYNC_MATCH_1 | SX128X_SYNC_MATCH_2;
	c.crc_custom = true;
	c.crc_poly = 0x8005;
	c.crc_seed = 0x1D0F;
	zassert_equal(sx128x_gfsk_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);

	/* A 4 byte word sits in the last 4 bytes of its 5 byte slot: 0x09CF, 0x09D4, 0x09D9 */
	EXPECT_HAS(0x18, 0x09, 0xCF, 1, 2, 3, 4);
	EXPECT_HAS(0x18, 0x09, 0xD4, 6, 7, 8, 9);
	EXPECT_HAS(0x18, 0x09, 0xD9, 11, 12, 13, 14);
	EXPECT_HAS(0x18, 0x09, 0xC6, 0x80, 0x05);
	EXPECT_HAS(0x18, 0x09, 0xC8, 0x1D, 0x0F);
	/* preamble 16 bits 0x30, sync 4 B 0x06, match 1+2 0x30, variable 0x20, len 8, CRC 2 B, whitening on */
	EXPECT_HAS(0x8C, 0x30, 0x06, 0x30, 0x20, 0x08, 0x20, 0x00);

	/* 5 byte word fills its slot, no whitening, fixed header, CRC off, 32 bit preamble, no custom CRC */
	c.sync_len = 5;
	c.sync_match = SX128X_SYNC_MATCH_1;
	c.preamble_bits = 32;
	c.header = SX128X_HEADER_FIXED;
	c.payload_len = 8;
	c.crc_bytes = 0;
	c.whitening = false;
	zassert_equal(sx128x_gfsk_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x18, 0x09, 0xCE, 1, 2, 3, 4, 5);
	EXPECT_HAS(0x8C, 0x70, 0x08, 0x10, 0x00, 0x08, 0x00, 0x08);
	zassert_false(HAS(0x18, 0x09, 0xC6, 0x80, 0x05), "CRC registers with the CRC off");
}

ZTEST(sx128x_modes, test_ble)
{
	struct sx128x_ble_cfg c;
	const uint8_t pdu[5] = {0x02, 0x03, 0xAA, 0xBB, 0xCC};

	sx128x_ble_cfg_default(&c);
	c.rate = SX128X_GFSK_BR_1000_BW_1200;
	c.mod_index = SX128X_MOD_IND_0_50;
	c.bt = SX128X_BT_0_5;
	c.state = SX128X_BLE_PAYLOAD_MAX_255;
	c.crc = true;
	c.test_payload = SX128X_BLE_PRBS_9;
	c.whitening = true;
	c.access_address = 0x8E89BED6;
	c.crc_init_set = true;
	c.crc_init = 0x555555;
	zassert_equal(sx128x_ble_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), pdu, sizeof(pdu), 100), 0);

	EXPECT_HAS(0x8A, 0x04);
	EXPECT_HAS(0x8B, 0x45, 0x01, 0x20);
	EXPECT_HAS(0x18, 0x09, 0xCF, 0x8E, 0x89, 0xBE, 0xD6);
	EXPECT_HAS(0x18, 0x09, 0xC7, 0x55, 0x55, 0x55);
	/* connection state 255, CRC 3 B, PRBS9, whitening on, three zero parameters */
	EXPECT_HAS(0x8C, 0x80, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00);
	EXPECT_HAS(0x1A, 0x00, 0x02, 0x03, 0xAA, 0xBB, 0xCC);

	c.state = SX128X_BLE_PAYLOAD_MAX_37;
	c.crc = false;
	c.whitening = false;
	c.crc_init_set = false;
	zassert_equal(sx128x_ble_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), pdu, sizeof(pdu), 100), 0);
	EXPECT_HAS(0x8C, 0x20, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00);
	zassert_false(HAS(0x18, 0x09, 0xC7, 0x55, 0x55, 0x55));
}

ZTEST(sx128x_modes, test_power_clamp)
{
	struct sx128x_flrc_cfg c;

	/* before() set 10 dBm, the node limits to 3 dBm: 3 + 18 = 21, ramp 20 us */
	flrc_cfg(&c);
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x8E, 21, 0xE0);
	for (int i = 0; i < chip.nlog; i++) {
		if (chip.log[i].b[0] == 0x8E) {
			zassert_true(chip.log[i].b[1] <= 21, "power byte %u", chip.log[i].b[1]);
		}
	}

	/* A lower request passes unchanged: -5 dBm is 13 */
	lora_cfg_set(-5);
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x8E, 13, 0xE0);
}

ZTEST(sx128x_modes, test_rx_flrc)
{
	struct sx128x_flrc_cfg c;
	struct sx128x_rx_info info;
	uint8_t buf[32];

	flrc_cfg(&c);
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);

	/* Good frame, sync word 2, RSSI -40 dBm */
	memcpy(chip.rx_data, frame8, 8);
	chip.rx_data_len = 8;
	chip.rx_reported_len = 8;
	chip.rx_rssi = 80;
	chip.rx_sync = 0x02;
	log_clear();
	zassert_equal(sx128x_mode_rx(dev(), buf, sizeof(buf), 200, &info), 8);
	zassert_mem_equal(buf, frame8, 8);
	zassert_equal(info.rssi_dbm, -40);
	zassert_equal(info.sync_slot, 2);
	zassert_false(info.crc_error);
	zassert_false(info.length_error);
	zassert_false(info.abort);
	zassert_false(info.sync_error);
	/* The receive uses the configured payload length, 20 */
	EXPECT_HAS(0x8C, 0x30, 0x04, 0x10, 0x20, 0x14, 0x20, 0x08);
	EXPECT_HAS(0x82, 0x02, 0x00, 0xC8);
	zassert_equal(sx128x_get_mode(dev()), SX128X_MODE_FLRC);

	/* CRC error: reported, frame still returned; sync word 1 */
	chip.rx_crc_irq = true;
	chip.rx_errors = 0x10 | 0x04;
	chip.rx_sync = 0x01;
	zassert_equal(sx128x_mode_rx(dev(), buf, sizeof(buf), 200, &info), 8);
	zassert_true(info.crc_error);
	zassert_true(info.header_received);
	zassert_equal(info.sync_slot, 1);
	zassert_equal(info.errors, 0x14);
	chip.rx_crc_irq = false;

	/* Length error and abort, sync word 3, no sync detected flag */
	chip.rx_errors = 0x20 | 0x08 | 0x40;
	chip.rx_sync = 0x04;
	zassert_equal(sx128x_mode_rx(dev(), buf, sizeof(buf), 200, &info), 8);
	zassert_true(info.length_error);
	zassert_true(info.abort);
	zassert_true(info.sync_error);
	zassert_false(info.crc_error);
	zassert_equal(info.sync_slot, 3);

	/* A short buffer cuts the frame */
	chip.rx_errors = 0;
	zassert_equal(sx128x_mode_rx(dev(), buf, 4, 200, NULL), 4);

	/* Timeout */
	chip.rx_timeout = true;
	zassert_equal(sx128x_mode_rx(dev(), buf, sizeof(buf), 50, &info), -EAGAIN);
}

ZTEST(sx128x_modes, test_rx_ble_length)
{
	struct sx128x_ble_cfg c;
	struct sx128x_rx_info info;
	uint8_t buf[32];
	const uint8_t pdu[7] = {0x02, 0x05, 1, 2, 3, 4, 5};

	sx128x_ble_cfg_default(&c);
	zassert_equal(sx128x_ble_config(dev(), &c), 0);
	memcpy(chip.rx_data, pdu, sizeof(pdu));
	chip.rx_data_len = sizeof(pdu);
	chip.rx_reported_len = 5; /* the PDU length, without its 2 byte header */
	chip.rx_rssi = 61;
	chip.rx_sync = 0x01;
	zassert_equal(sx128x_mode_rx(dev(), buf, sizeof(buf), 100, &info), 7);
	zassert_mem_equal(buf, pdu, sizeof(pdu));
	zassert_equal(info.rssi_dbm, -30);
}

ZTEST(sx128x_modes, test_lora_after_flrc)
{
	uint8_t payload[6] = {1, 2, 3, 4, 5, 6};
	struct sx128x_flrc_cfg c;
	struct sx128x_gfsk_cfg g;
	uint8_t pp[8] = {0};
	uint8_t mp[4] = {0};
	uint8_t buf[16];
	int16_t rssi;
	int8_t snr;

	/* A LoRa frame, to learn its modulation and packet parameters (lora_config() writes them) */
	log_clear();
	lora_cfg_set(10);
	zassert_equal(lora_send(dev(), payload, sizeof(payload)), 0);
	for (int i = 0; i < chip.nlog; i++) {
		if (chip.log[i].b[0] == 0x8C) {
			memcpy(pp, chip.log[i].b, 8);
		}
		if (chip.log[i].b[0] == 0x8B) {
			memcpy(mp, chip.log[i].b, 4);
		}
	}
	zassert_equal(pp[0], 0x8C);
	zassert_equal(mp[0], 0x8B);
	/* SF7 (0x70), BW 800 (0x18), CR 4/5 (0x01) */
	EXPECT_HAS(0x8B, 0x70, 0x18, 0x01);

	/* FLRC in between, then LoRa again */
	flrc_cfg(&c);
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	zassert_equal(sx128x_get_mode(dev()), SX128X_MODE_FLRC);
	log_clear();
	zassert_equal(lora_send(dev(), payload, sizeof(payload)), 0);
	zassert_true(has(pp, 8), "LoRa packet parameters not sent again");
	zassert_true(has(mp, 4), "LoRa modulation parameters not sent again");
	EXPECT_HAS(0x8A, 0x01);
	EXPECT_HAS(0x8E, 21, 0xE0);
	zassert_equal(sx128x_get_mode(dev()), SX128X_MODE_LORA);

	/* The same after GFSK, for a receive */
	gfsk_cfg(&g);
	zassert_equal(sx128x_gfsk_config(dev(), &g), 0);
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	chip.rx_timeout = true;
	log_clear();
	zassert_equal(lora_recv(dev(), buf, sizeof(buf), K_MSEC(50), &rssi, &snr), -EAGAIN);
	EXPECT_HAS(0x8A, 0x01);
	zassert_true(has(pp, 8) || count_op(0x8C) >= 1, "LoRa packet parameters missing");
	EXPECT_HAS(0x8B, 0x70, 0x18, 0x01);
	zassert_equal(sx128x_get_mode(dev()), SX128X_MODE_LORA);

	/* And a mode call after LoRa writes its own configuration again */
	log_clear();
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 100), 0);
	EXPECT_HAS(0x8A, 0x00);
	EXPECT_HAS(0x8B, 0x4C, 0x01, 0x20);
}

ZTEST(sx128x_modes, test_no_mode_configured_errors)
{
	uint8_t buf[8];
	struct sx128x_flrc_cfg c;

	flrc_cfg(&c);
	zassert_equal(sx128x_flrc_config(dev(), &c), 0);
	zassert_equal(sx128x_mode_tx(dev(), frame8, 8, 0), -EINVAL, "timeout 0");
	zassert_equal(sx128x_mode_rx(dev(), NULL, 8, 10, NULL), -EINVAL);
	ARG_UNUSED(buf);
}
