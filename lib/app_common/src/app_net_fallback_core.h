/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The decisions of app_net_fallback.c without any networking: the two addresses a board takes when no router
 * answers, derived from the chip's device ID, and the state machine that says when to take and drop them
 * (events in, one action out). Compiled alone by tests/unit/app_net_fallback.
 */

#ifndef APP_NET_FALLBACK_CORE_H_
#define APP_NET_FALLBACK_CORE_H_

#include <stddef.h>
#include <stdint.h>

#define APP_NF_WAIT_MS        5000U
#define APP_NF_JITTER_MAX_MS  2000U
/* The renewal period of the prefix, one third of its lifetime of 1800 s. */
#define APP_NF_RENEW_MS       600000U
/* The check of a satisfied board for what no event reports (a lifetime that ran out). */
#define APP_NF_RECHECK_MS     30000U
/* More conflicts than this and the board keeps only IPv6 (RFC 3927 rate limits after 10). */
#define APP_NF_V4_ATTEMPTS_MAX 10U

#define APP_NF_IPV6_LEN       16U
#define APP_NF_IPV6_PREFIX_LEN 8U
#define APP_NF_IPV4_LEN       4U
#define APP_NF_MAC_LEN        6U

/*
 * The ID a board's second interface derives its addresses from: the chip's ID with the scope number appended, so that
 * two interfaces never take the same ULA prefix or IPv4 candidate. Scope 0 is the ID itself (what a board with one
 * interface has always used). Returns the length written to out.
 */
size_t app_nf_scoped_id(const uint8_t *id, size_t id_len, unsigned int scope, uint8_t *out, size_t out_size);

/* A unicast, locally administered MAC address from the ID: the same one at every boot of a chip. */
void app_nf_mac_address(const uint8_t *id, size_t id_len, uint8_t mac[APP_NF_MAC_LEN]);

/* fd + 40 bits of the ID's hash + subnet 0 as the prefix (/64), the host part ::1. */
void app_nf_ula_address(const uint8_t *id, size_t id_len, uint8_t address[APP_NF_IPV6_LEN]);

/* 169.254.1.0 to 169.254.254.255 (the first and last 256 are reserved by RFC 3927). Every attempt is another one. */
void app_nf_ipv4_candidate(const uint8_t *id, size_t id_len, unsigned int attempt, uint8_t address[APP_NF_IPV4_LEN]);

enum app_nf_state {
	APP_NF_DOWN,      /* link down */
	APP_NF_WAITING,   /* link up, listening for a router */
	APP_NF_SATISFIED, /* a router answered: DHCP and SLAAC do the work; silence sends it back to waiting */
	APP_NF_ACTIVE,    /* the board holds both addresses and announces the prefix */
};

enum app_nf_event {
	APP_NF_LINK_UP,
	APP_NF_LINK_DOWN,
	/* A prefix of someone else (maybe another board's): enough while waiting, never to stop an active board */
	APP_NF_HEARD_PREFIX,
	/* A DHCPv4 lease or an IPv6 default router */
	APP_NF_HEARD_ROUTER,
	APP_NF_TIMER,
	/* Conflict detection refused our IPv4 address */
	APP_NF_V4_REFUSED,
	/* Nothing is heard any more: no lease, router or foreign prefix */
	APP_NF_SILENCE,
};

enum app_nf_action {
	APP_NF_NOTHING,
	APP_NF_ARM_TIMER,    /* run APP_NF_TIMER after delay_ms (replaces a timer that runs) */
	APP_NF_CANCEL_TIMER,
	APP_NF_TAKE,         /* add both addresses, announce, run APP_NF_TIMER after delay_ms to renew */
	APP_NF_RENEW,        /* announce again, run APP_NF_TIMER after delay_ms */
	APP_NF_WITHDRAW,     /* announce a 1 s lifetime if the link is up, stop, remove both addresses, then run APP_NF_TIMER after delay_ms if it is not 0 */
	APP_NF_NEXT_V4,      /* replace the IPv4 address by the next candidate  */
};

struct app_nf_step {
	enum app_nf_action action;
	uint32_t delay_ms;
};

struct app_nf {
	enum app_nf_state state;
	unsigned int v4_attempt;
	uint32_t wait_ms;
};

void app_nf_init(struct app_nf *machine, const uint8_t *id, size_t id_len);
struct app_nf_step app_nf_handle(struct app_nf *machine, enum app_nf_event event);

/* The state slots of the interfaces, held as the interface pointers (NULL: free). */
#define APP_NF_NO_SLOT ((size_t)-1)

/* The slot that holds @p key, APP_NF_NO_SLOT when none does. A NULL key (an interface a board does not have) holds no slot. */
size_t app_nf_slot_find(const void *const *held, size_t slots, const void *key);
/* The first free slot, APP_NF_NO_SLOT when all are held. */
size_t app_nf_slot_free(const void *const *held, size_t slots);

#endif /* APP_NET_FALLBACK_CORE_H_ */
