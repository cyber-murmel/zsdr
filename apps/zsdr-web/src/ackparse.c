/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include <zephyr/toolchain.h>

#include "ackparse.h"
#include "tcpframe.h"
#include "ws_isr.h"

WS_ISR_FN(be16) static ALWAYS_INLINE uint16_t be16(const uint8_t *bytes)
{
	return (uint16_t)(((uint16_t)bytes[0] << 8) | bytes[1]);
}

WS_ISR_FN(be32) static ALWAYS_INLINE uint32_t be32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[2] << 8) | bytes[3];
}

/* the options: false if anything but NOP, EOL and a well formed SACK is there */
WS_ISR_FN(parse_options)
static bool parse_options(const uint8_t *option_bytes, unsigned int option_len_bytes, struct rt_ack *out)
{
	unsigned int i = 0;

	out->nsack = 0;
	while (i < option_len_bytes) {
		const uint8_t kind = option_bytes[i];

		if (kind == 0U) {
			break;
		}
		if (kind == 1U) {
			i++;
			continue;
		}
		if (i + 2U > option_len_bytes || option_bytes[i + 1] < 2U ||
		    i + option_bytes[i + 1] > option_len_bytes) {
			return false;
		}
		if (kind == 5U) {
			const unsigned int blocks = (unsigned int)(option_bytes[i + 1] - 2U) / 8U;

			if ((option_bytes[i + 1] - 2U) % 8U != 0U || blocks == 0U || blocks > 4U || out->nsack != 0U) {
				return false;
			}
			for (unsigned int block_index = 0; block_index < blocks; block_index++) {
				out->sack[block_index][0] = be32(option_bytes + i + 2U + 8U * block_index);
				out->sack[block_index][1] = be32(option_bytes + i + 6U + 8U * block_index);
			}
			out->nsack = (uint8_t)blocks;
		} else {
			return false;
		}
		i += option_bytes[i + 1];
	}
	return true;
}

void ap_conn_seal(struct ap_conn *conn)
{
	conn->pseudo = (uint32_t)tf_pseudo_sum(conn->remote_ip, conn->local_ip, conn->v6);
	conn->pseudo_set = true;
}

WS_ISR_FN(ap_parse) enum ap_res ap_parse(const uint8_t *frame, uint16_t frame_bytes, const struct ap_conn *conn,
					 uint32_t rcv_nxt, struct rt_ack *out)
{
	const uint8_t *ip_header, *tcp;
	const size_t address_bytes = conn->v6 ? 16U : 4U;
	uint16_t tcp_len_bytes, ethertype;
	unsigned int tcp_header_bytes;

	if (!conn->pseudo_set) { /* not sealed: nothing is claimed */
		return AP_PASS;
	}
	if (frame_bytes < TF_ETH_LEN + TF_IP4_LEN + TF_TCP_LEN) {
		return AP_PASS;
	}
	ethertype = be16(frame + 12);
	ip_header = frame + TF_ETH_LEN;
	if (conn->v6) {
		if (ethertype != 0x86ddU || frame_bytes < TF_ETH_LEN + TF_IP6_LEN + TF_TCP_LEN ||
		    (ip_header[0] >> 4) != 6 || ip_header[6] != 6) {
			return AP_PASS;
		}
		tcp_len_bytes = be16(ip_header + 4);
		if (tcp_len_bytes < TF_TCP_LEN || (size_t)tcp_len_bytes + TF_ETH_LEN + TF_IP6_LEN > frame_bytes ||
		    memcmp(ip_header + 8, conn->remote_ip, address_bytes) != 0 ||
		    memcmp(ip_header + 24, conn->local_ip, address_bytes) != 0) {
			return AP_PASS;
		}
		tcp = ip_header + TF_IP6_LEN;
	} else {
		uint16_t ip_total_bytes;

		if (ethertype != 0x0800U || ip_header[0] != 0x45 || ip_header[9] != 6 ||
		    (be16(ip_header + 6) & 0x3fffU) != 0U) {
			return AP_PASS;
		}
		ip_total_bytes = be16(ip_header + 2);
		if (ip_total_bytes < TF_IP4_LEN + TF_TCP_LEN || (size_t)ip_total_bytes + TF_ETH_LEN > frame_bytes ||
		    memcmp(ip_header + 12, conn->remote_ip, address_bytes) != 0 ||
		    memcmp(ip_header + 16, conn->local_ip, address_bytes) != 0) {
			return AP_PASS;
		}
		tcp_len_bytes = (uint16_t)(ip_total_bytes - TF_IP4_LEN);
		tcp = ip_header + TF_IP4_LEN;
	}
	if (be16(tcp) != conn->remote_port || be16(tcp + 2) != conn->local_port) {
		return AP_PASS;
	}
	tcp_header_bytes = (unsigned int)(tcp[12] >> 4) * 4U;
	/* flags exactly ACK (no ECN bits, no URG, PSH, ...), no payload, options we know */
	if (tcp_header_bytes < TF_TCP_LEN || tcp_header_bytes != tcp_len_bytes || tcp[13] != TF_ACK) {
		return AP_FLAGS;
	}
	if (be32(tcp + 4) != rcv_nxt) {
		return AP_SEQ;
	}
	if (!parse_options(tcp + TF_TCP_LEN, tcp_header_bytes - TF_TCP_LEN, out)) {
		return AP_FLAGS;
	}
	if (tf_tcp_checksum_pseudo(conn->pseudo, tcp, tcp_len_bytes) != 0U) {
		return AP_BADSUM;
	}
	out->seq = be32(tcp + 4);
	out->ack = be32(tcp + 8);
	out->win = be16(tcp + 14);
	out->len = 0;
	out->flags = tcp[13];
	return AP_ACK;
}
