/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "ackparse.h"
#include "tcpframe.h"
#include "ws_isr.h"

WS_ISR_FN static uint16_t be16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

WS_ISR_FN static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* the options: false if anything but NOP, EOL and a well formed SACK is there */
WS_ISR_FN static bool options(const uint8_t *o, unsigned int n, struct rt_ack *out)
{
	unsigned int i = 0;

	out->nsack = 0;
	while (i < n) {
		const uint8_t kind = o[i];

		if (kind == 0U) {
			break;
		}
		if (kind == 1U) {
			i++;
			continue;
		}
		if (i + 2U > n || o[i + 1] < 2U || i + o[i + 1] > n) {
			return false;
		}
		if (kind == 5U) {
			const unsigned int blocks = (unsigned int)(o[i + 1] - 2U) / 8U;

			if ((o[i + 1] - 2U) % 8U != 0U || blocks == 0U || blocks > 4U || out->nsack != 0U) {
				return false;
			}
			for (unsigned int b = 0; b < blocks; b++) {
				out->sack[b][0] = be32(o + i + 2U + 8U * b);
				out->sack[b][1] = be32(o + i + 6U + 8U * b);
			}
			out->nsack = (uint8_t)blocks;
		} else {
			return false;
		}
		i += o[i + 1];
	}
	return true;
}

WS_ISR_FN enum ap_res ap_parse(const uint8_t *frame, uint16_t len, const struct ap_conn *c, struct rt_ack *out)
{
	const uint8_t *ip, *tcp;
	const size_t an = c->v6 ? 16U : 4U;
	uint16_t tcplen, ethertype;
	unsigned int doff;

	if (len < TF_ETH_LEN + TF_IP4_LEN + TF_TCP_LEN) {
		return AP_PASS;
	}
	ethertype = be16(frame + 12);
	ip = frame + TF_ETH_LEN;
	if (c->v6) {
		if (ethertype != 0x86ddU || len < TF_ETH_LEN + TF_IP6_LEN + TF_TCP_LEN || (ip[0] >> 4) != 6 ||
		    ip[6] != 6) {
			return AP_PASS;
		}
		tcplen = be16(ip + 4);
		if (tcplen < TF_TCP_LEN || (size_t)tcplen + TF_ETH_LEN + TF_IP6_LEN > len ||
		    memcmp(ip + 8, c->remote_ip, an) != 0 || memcmp(ip + 24, c->local_ip, an) != 0) {
			return AP_PASS;
		}
		tcp = ip + TF_IP6_LEN;
	} else {
		uint16_t total;

		if (ethertype != 0x0800U || ip[0] != 0x45 || ip[9] != 6 || (be16(ip + 6) & 0x3fffU) != 0U) {
			return AP_PASS;
		}
		total = be16(ip + 2);
		if (total < TF_IP4_LEN + TF_TCP_LEN || (size_t)total + TF_ETH_LEN > len ||
		    memcmp(ip + 12, c->remote_ip, an) != 0 || memcmp(ip + 16, c->local_ip, an) != 0) {
			return AP_PASS;
		}
		tcplen = (uint16_t)(total - TF_IP4_LEN);
		tcp = ip + TF_IP4_LEN;
	}
	if (be16(tcp) != c->remote_port || be16(tcp + 2) != c->local_port) {
		return AP_PASS;
	}
	doff = (unsigned int)(tcp[12] >> 4) * 4U;
	/* flags exactly ACK (no ECN bits, no URG, PSH, ...), no payload, options we know */
	if (doff < TF_TCP_LEN || doff != tcplen || tcp[13] != TF_ACK) {
		return AP_FLAGS;
	}
	if (be32(tcp + 4) != c->rcv_nxt) {
		return AP_SEQ;
	}
	if (!options(tcp + TF_TCP_LEN, doff - TF_TCP_LEN, out)) {
		return AP_FLAGS;
	}
	if (tf_tcp_checksum(c->remote_ip, c->local_ip, c->v6, tcp, tcplen) != 0U) {
		return AP_BADSUM;
	}
	out->seq = be32(tcp + 4);
	out->ack = be32(tcp + 8);
	out->win = be16(tcp + 14);
	out->len = 0;
	out->flags = tcp[13];
	return AP_ACK;
}
