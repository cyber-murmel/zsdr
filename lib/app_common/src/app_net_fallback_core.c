/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "app_net_fallback_core.h"

#include <string.h>

#define FNV_OFFSET 0xcbf29ce484222325ULL
#define FNV_PRIME  0x100000001b3ULL
/* 254 usable third octets of 256 addresses each */
#define IPV4_SLOTS (254U * 256U)
/* a prime, so coprime with IPV4_SLOTS: the attempts of one board never repeat a candidate */
#define IPV4_ATTEMPT_STRIDE 7919U

enum hash_domain {
	DOMAIN_ULA = 1,
	DOMAIN_IPV4 = 2,
	DOMAIN_JITTER = 3,
	DOMAIN_MAC = 4,
};

static uint64_t hash_id(const uint8_t *id, size_t id_len, enum hash_domain domain)
{
	uint64_t hash = FNV_OFFSET;

	hash = (hash ^ (uint64_t)domain) * FNV_PRIME;
	for (size_t i = 0; i < id_len; i++) {
		hash = (hash ^ id[i]) * FNV_PRIME;
	}
	/* the last byte of FNV-1a mixes poorly into the high bits */
	hash ^= hash >> 32;
	hash *= FNV_PRIME;
	return hash ^ (hash >> 29);
}

size_t app_nf_scoped_id(const uint8_t *id, size_t id_len, unsigned int scope, uint8_t *out, size_t out_size)
{
	size_t length = id_len < out_size ? id_len : out_size;

	memcpy(out, id, length);
	if (scope != 0U && length < out_size) {
		out[length++] = (uint8_t)scope;
	}
	return length;
}

void app_nf_mac_address(const uint8_t *id, size_t id_len, uint8_t mac[APP_NF_MAC_LEN])
{
	uint64_t hash = hash_id(id, id_len, DOMAIN_MAC);

	for (size_t i = 0; i < APP_NF_MAC_LEN; i++) {
		mac[i] = (uint8_t)(hash >> (8U * i));
	}
	/* unicast, locally administered */
	mac[0] = (uint8_t)((mac[0] & 0xfcU) | 0x02U);
}

void app_nf_ula_address(const uint8_t *id, size_t id_len, uint8_t address[APP_NF_IPV6_LEN])
{
	uint64_t hash = hash_id(id, id_len, DOMAIN_ULA);

	for (size_t i = 0; i < APP_NF_IPV6_LEN; i++) {
		address[i] = 0;
	}
	address[0] = 0xfd;
	for (size_t i = 0; i < 5; i++) {
		address[1 + i] = (uint8_t)(hash >> (8U * i));
	}
	address[APP_NF_IPV6_LEN - 1] = 1;
}

void app_nf_ipv4_candidate(const uint8_t *id, size_t id_len, unsigned int attempt, uint8_t address[APP_NF_IPV4_LEN])
{
	uint64_t slot = (hash_id(id, id_len, DOMAIN_IPV4) + (uint64_t)attempt * IPV4_ATTEMPT_STRIDE) % IPV4_SLOTS;

	address[0] = 169;
	address[1] = 254;
	address[2] = (uint8_t)(1U + slot / 256U);
	address[3] = (uint8_t)(slot % 256U);
}

void app_nf_init(struct app_nf *machine, const uint8_t *id, size_t id_len)
{
	machine->state = APP_NF_DOWN;
	machine->v4_attempt = 0;
	machine->wait_ms = APP_NF_WAIT_MS + (uint32_t)(hash_id(id, id_len, DOMAIN_JITTER) % (APP_NF_JITTER_MAX_MS + 1U));
}

static struct app_nf_step step_of(enum app_nf_action action, uint32_t delay_ms)
{
	struct app_nf_step step = {.action = action, .delay_ms = delay_ms};

	return step;
}

static struct app_nf_step handle_link_down(struct app_nf *machine)
{
	enum app_nf_state before = machine->state;

	machine->state = APP_NF_DOWN;
	machine->v4_attempt = 0;
	if (before == APP_NF_ACTIVE) {
		return step_of(APP_NF_WITHDRAW, 0);
	}
	return step_of(before == APP_NF_DOWN ? APP_NF_NOTHING : APP_NF_CANCEL_TIMER, 0);
}

static struct app_nf_step handle_waiting(struct app_nf *machine, enum app_nf_event event)
{
	switch (event) {
	case APP_NF_HEARD_PREFIX:
	case APP_NF_HEARD_ROUTER:
		machine->state = APP_NF_SATISFIED;
		return step_of(APP_NF_ARM_TIMER, APP_NF_RECHECK_MS);
	case APP_NF_TIMER:
		machine->state = APP_NF_ACTIVE;
		return step_of(APP_NF_TAKE, APP_NF_RENEW_MS);
	default:
		return step_of(APP_NF_NOTHING, 0);
	}
}

static struct app_nf_step handle_satisfied(struct app_nf *machine, enum app_nf_event event)
{
	switch (event) {
	case APP_NF_SILENCE:
		machine->state = APP_NF_WAITING;
		return step_of(APP_NF_ARM_TIMER, machine->wait_ms);
	case APP_NF_TIMER:
		return step_of(APP_NF_ARM_TIMER, APP_NF_RECHECK_MS);
	default:
		return step_of(APP_NF_NOTHING, 0);
	}
}

static struct app_nf_step handle_active(struct app_nf *machine, enum app_nf_event event)
{
	switch (event) {
	case APP_NF_HEARD_ROUTER:
		machine->state = APP_NF_SATISFIED;
		machine->v4_attempt = 0;
		return step_of(APP_NF_WITHDRAW, APP_NF_RECHECK_MS);
	case APP_NF_TIMER:
		return step_of(APP_NF_RENEW, APP_NF_RENEW_MS);
	case APP_NF_V4_REFUSED:
		machine->v4_attempt++;
		return step_of(machine->v4_attempt < APP_NF_V4_ATTEMPTS_MAX ? APP_NF_NEXT_V4 : APP_NF_NOTHING, 0);
	default:
		return step_of(APP_NF_NOTHING, 0);
	}
}

struct app_nf_step app_nf_handle(struct app_nf *machine, enum app_nf_event event)
{
	if (event == APP_NF_LINK_DOWN) {
		return handle_link_down(machine);
	}
	if (event == APP_NF_LINK_UP && machine->state == APP_NF_DOWN) {
		machine->state = APP_NF_WAITING;
		return step_of(APP_NF_ARM_TIMER, machine->wait_ms);
	}
	if (machine->state == APP_NF_WAITING) {
		return handle_waiting(machine, event);
	}
	if (machine->state == APP_NF_SATISFIED) {
		return handle_satisfied(machine, event);
	}
	if (machine->state == APP_NF_ACTIVE) {
		return handle_active(machine, event);
	}
	return step_of(APP_NF_NOTHING, 0);
}

size_t app_nf_slot_find(const void *const *held, size_t slots, const void *key)
{
	for (size_t i = 0; key != NULL && i < slots; i++) {
		if (held[i] == key) {
			return i;
		}
	}
	return APP_NF_NO_SLOT;
}

size_t app_nf_slot_free(const void *const *held, size_t slots)
{
	for (size_t i = 0; i < slots; i++) {
		if (held[i] == NULL) {
			return i;
		}
	}
	return APP_NF_NO_SLOT;
}
