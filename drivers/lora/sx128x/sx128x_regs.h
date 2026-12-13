/*
 * Copyright (c) 2026 Giuseppe Fabiano <gfabiano40@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * SX128X SPI command opcodes, IRQ bits and LoRa, FLRC, GFSK and BLE modulation/packet parameter
 * encodings, taken from the Semtech SX1280/SX1281 datasheet Rev 3.0. Adapted from Zephyr pull request #120893 (LoRa only).
 */

#ifndef LORA_SX128X_REGS_H_
#define LORA_SX128X_REGS_H_

#include <zephyr/sys/util.h>

/* SPI commands */
#define SX128X_CMD_WRITE_REGISTER             0x18
#define SX128X_CMD_READ_REGISTER              0x19
#define SX128X_CMD_WRITE_BUFFER               0x1A
#define SX128X_CMD_READ_BUFFER                0x1B
#define SX128X_CMD_SET_STANDBY                0x80
#define SX128X_CMD_SET_TX                     0x83
#define SX128X_CMD_SET_RX                     0x82
#define SX128X_CMD_SET_TX_CONTINUOUS_WAVE     0xD1
#define SX128X_CMD_SET_TX_CONTINUOUS_PREAMBLE 0xD2
#define SX128X_CMD_SET_PACKET_TYPE            0x8A
#define SX128X_CMD_GET_PACKET_TYPE            0x03
#define SX128X_CMD_SET_RF_FREQUENCY           0x86
#define SX128X_CMD_SET_TX_PARAMS              0x8E
#define SX128X_CMD_SET_BUFFER_BASE_ADDRESS    0x8F
#define SX128X_CMD_SET_MODULATION_PARAMS      0x8B
#define SX128X_CMD_SET_PACKET_PARAMS          0x8C
#define SX128X_CMD_GET_RX_BUFFER_STATUS       0x17
#define SX128X_CMD_GET_PACKET_STATUS          0x1D
#define SX128X_CMD_GET_RSSI_INST              0x1F
#define SX128X_CMD_SET_DIO_IRQ_PARAMS         0x8D
#define SX128X_CMD_GET_IRQ_STATUS             0x15
#define SX128X_CMD_CLEAR_IRQ_STATUS           0x97
#define SX128X_CMD_SET_REGULATOR_MODE         0x96

/* SetTx/SetRx PeriodBase */
#define SX128X_PERIOD_BASE_1MS 0x02
#define SX128X_PERIOD_BASE_4MS 0x03

/* Registers */
#define SX128X_REG_LORA_SF_CONFIG  0x0925
#define SX128X_REG_LORA_FREQ_ERROR 0x093C
#define SX128X_REG_LORA_SYNC_WORD  0x0944
#define SX128X_REG_LORA_FEI        0x0954 /* to 0x0956, 20 bit signed */

/* Written to SX128X_REG_LORA_FREQ_ERROR after SetModulationParams, per the datasheet */
#define SX128X_LORA_FREQ_ERROR_VAL 0x01

/* LoRa sync word register values for the public_network setting */
#define SX128X_LORA_SYNC_WORD_PUBLIC  0x3444
#define SX128X_LORA_SYNC_WORD_PRIVATE 0x1424

/* IRQ bits (16-bit) */
#define SX128X_IRQ_TX_DONE       BIT(0)
#define SX128X_IRQ_RX_DONE       BIT(1)
#define SX128X_IRQ_HEADER_ERROR  BIT(5)
#define SX128X_IRQ_CRC_ERROR     BIT(6)
#define SX128X_IRQ_RX_TX_TIMEOUT BIT(14)
#define SX128X_IRQ_ALL           0xFFFF

/* Packet types (SetPacketType / GetPacketType) */
#define SX128X_PACKET_TYPE_GFSK 0x00
#define SX128X_PACKET_TYPE_LORA 0x01
#define SX128X_PACKET_TYPE_FLRC 0x03
#define SX128X_PACKET_TYPE_BLE  0x04

/* FLRC, GFSK and BLE registers (13.1 to 13.3) */
#define SX128X_REG_SYNC_TOLERANCE 0x09CD
#define SX128X_SYNC_TOLERANCE_MAX 0x0F /* low nibble; not in datasheet Rev 3.0, from open drivers */
#define SX128X_REG_CRC_POLY       0x09C6 /* 2 bytes, MSB first */
#define SX128X_REG_CRC_SEED       0x09C8 /* 2 bytes, MSB first */
#define SX128X_REG_BLE_CRC_INIT   0x09C7 /* 3 bytes, MSB first */
#define SX128X_BLE_CRC_INIT_LEN   3
#define SX128X_CRC_REGS_LEN       4      /* 0x09C6 to 0x09C9 */
#define SX128X_REG_FLRC_SYNC_1    0x09CF /* 4 bytes, MSB first; also the BLE access address */
#define SX128X_REG_FLRC_SYNC_2    0x09D4
#define SX128X_REG_FLRC_SYNC_3    0x09D9
#define SX128X_REG_GFSK_SYNC_1    0x09CE /* 5 byte slots */
#define SX128X_REG_GFSK_SYNC_2    0x09D3
#define SX128X_REG_GFSK_SYNC_3    0x09D8
#define SX128X_GFSK_SYNC_SLOT_LEN 5

/* FLRC, GFSK: SetPacketParams */
#define SX128X_FLRC_SYNC_NONE     0x00
#define SX128X_FLRC_SYNC_32       0x04
#define SX128X_FLRC_WHITENING_OFF 0x08
#define SX128X_GFSK_WHITENING_ON  0x00
#define SX128X_GFSK_WHITENING_OFF 0x08
/* CRC length: 1, 2, 3 bytes are 0x10, 0x20, 0x30 (Tables 13-9, 13-39) */
#define SX128X_CRC_BYTES_SHIFT 4
#define SX128X_BLE_CRC_3B      0x10

/* GetPacketStatus of FLRC, GFSK and BLE: error byte */
#define SX128X_PKT_ERR_SYNC   BIT(6)
#define SX128X_PKT_ERR_LENGTH BIT(5)
#define SX128X_PKT_ERR_CRC    BIT(4)
#define SX128X_PKT_ERR_ABORT  BIT(3)
#define SX128X_PKT_HEADER_RX  BIT(2) /* headerReceived, in the same byte */

/* SetStandby argument */
#define SX128X_STDBY_RC 0x00

/* SetRegulatorMode argument */
#define SX128X_REGULATOR_LDO  0x00
#define SX128X_REGULATOR_DCDC 0x01

/* SetTxParams ramp time */
#define SX128X_TX_RAMP_20_US 0xE0

/* LoRa modulation params: bandwidth (ModulationParam2), the only four valid ones */
#define SX128X_LORA_BW_1625 0x0A
#define SX128X_LORA_BW_812  0x18
#define SX128X_LORA_BW_406  0x26
#define SX128X_LORA_BW_203  0x34

/* LoRa modulation params: coding rate (ModulationParam3) */
#define SX128X_LORA_CR_LI_4_5 0x05
#define SX128X_LORA_CR_LI_4_6 0x06
#define SX128X_LORA_CR_LI_4_8 0x07

/* LoRa packet params: header type (PacketParam2) */
#define SX128X_LORA_HEADER_EXPLICIT 0x00
#define SX128X_LORA_HEADER_IMPLICIT 0x80

/* LoRa packet params: CRC (PacketParam4) */
#define SX128X_LORA_CRC_ON  0x20
#define SX128X_LORA_CRC_OFF 0x00

/* LoRa packet params: IQ (PacketParam5) */
#define SX128X_LORA_IQ_STD      0x40
#define SX128X_LORA_IQ_INVERTED 0x00

/* RF frequency register: Freq_reg = Freq_Hz * 2^18 / Fxtal, Fxtal = 52 MHz */
#define SX128X_XTAL_FREQ_HZ    52000000ULL
#define SX128X_FREQ_STEP_SHIFT 18

#define SX128X_MAX_PAYLOAD_LEN 255

/* Output power range of SetTxParams; the register holds the power plus 18 */
#define SX128X_TX_POWER_MIN_DBM -18
#define SX128X_TX_POWER_MAX_DBM 13

/* The chip tunes across the 2.4 GHz ISM band and a little beyond it */
#define SX128X_FREQ_MIN_HZ 2400000000U
#define SX128X_FREQ_MAX_HZ 2500000000U

#endif /* LORA_SX128X_REGS_H_ */
