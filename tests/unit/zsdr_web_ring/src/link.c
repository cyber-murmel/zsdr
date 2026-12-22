/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The ring sender's link (ring_link.h, ring_ncm.c): which device the sender uses, and the frames through the USB
 * network's fast send with the stub of the class's function. */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/ethernet/eth_dwmac_fast.h>
#include <zephyr/ztest.h>
#include <zephyr/usb/class/usbd_cdc_ncm_fast.h>

#include "ring_link.h"

#define DEV_A ((const struct device *)0x1000)
#define DEV_B ((const struct device *)0x2000)
#define DEV_C ((const struct device *)0x3000)

ZTEST_SUITE(zsdr_web_link, NULL, NULL, NULL, NULL, NULL);

ZTEST(zsdr_web_link, test_pick_by_device)
{
	zassert_equal(ring_link_pick(DEV_A, DEV_A, DEV_B), RING_LINK_DWMAC);
	zassert_equal(ring_link_pick(DEV_B, DEV_A, DEV_B), RING_LINK_NCM);
	zassert_equal(ring_link_pick(DEV_C, DEV_A, DEV_B), RING_LINK_NONE);
}

ZTEST(zsdr_web_link, test_pick_missing_links)
{
	/* a link that did not come up (NULL) matches no interface */
	zassert_equal(ring_link_pick(DEV_A, NULL, DEV_B), RING_LINK_NONE);
	zassert_equal(ring_link_pick(DEV_B, DEV_A, NULL), RING_LINK_NONE);
	zassert_equal(ring_link_pick(NULL, NULL, NULL), RING_LINK_NONE);
	zassert_equal(ring_link_pick(NULL, DEV_A, DEV_B), RING_LINK_NONE);
}

/* ---- ring_ncm_send() against a stub of the class's send ---- */

static int stub_take;     /* what the stub returns: the frames taken, or an error */
static unsigned int stub_n;
static struct usbd_cdc_ncm_frame stub_frames[8];
static unsigned int done_n;
static void *done_args[8];

int usbd_cdc_ncm_send_frames(const struct device *dev, const struct usbd_cdc_ncm_frame *frames, unsigned int n)
{
	ARG_UNUSED(dev);
	stub_n = n;
	memcpy(stub_frames, frames, n * sizeof(frames[0]));
	return stub_take < 0 ? stub_take : MIN(stub_take, (int)n);
}

static void done(void *arg)
{
	done_args[done_n++] = arg;
}

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	stub_n = 0U;
	done_n = 0U;
}

ZTEST_SUITE(zsdr_web_link_ncm, NULL, NULL, before, NULL, NULL);

static struct dwmac_tx_frame make_frame(uintptr_t tag)
{
	static uint8_t hdr[16][66], seg[16][1388];
	const unsigned int i = (unsigned int)tag;
	struct dwmac_tx_frame f = {
		.b1 = hdr[i], .l1 = sizeof(hdr[i]), .b2 = seg[i], .l2 = sizeof(seg[i]), .done = done, .arg = (void *)tag,
	};

	return f;
}

ZTEST(zsdr_web_link_ncm, test_all_taken_done_in_order)
{
	struct dwmac_tx_frame frames[3] = {make_frame(0), make_frame(1), make_frame(2)};

	stub_take = 3;
	zassert_equal(ring_ncm_send(DEV_A, frames, 3), 3);
	zassert_equal(stub_n, 3);
	for (unsigned int i = 0; i < 3; i++) {
		zassert_equal(stub_frames[i].b1, frames[i].b1);
		zassert_equal(stub_frames[i].l1, frames[i].l1);
		zassert_equal(stub_frames[i].b2, frames[i].b2);
		zassert_equal(stub_frames[i].l2, frames[i].l2);
	}
	zassert_equal(done_n, 3);
	zassert_equal(done_args[0], (void *)0);
	zassert_equal(done_args[2], (void *)2);
}

ZTEST(zsdr_web_link_ncm, test_partial_leaves_the_rest)
{
	struct dwmac_tx_frame frames[3] = {make_frame(0), make_frame(1), make_frame(2)};

	stub_take = 2;
	zassert_equal(ring_ncm_send(DEV_A, frames, 3), 2);
	/* the third is not released: the caller keeps it for the next round */
	zassert_equal(done_n, 2);
}

ZTEST(zsdr_web_link_ncm, test_none_taken)
{
	struct dwmac_tx_frame frames[1] = {make_frame(0)};

	stub_take = 0;
	zassert_equal(ring_ncm_send(DEV_A, frames, 1), 0);
	zassert_equal(done_n, 0);
}

ZTEST(zsdr_web_link_ncm, test_error_drops_the_batch)
{
	struct dwmac_tx_frame frames[2] = {make_frame(0), make_frame(1)};

	/* the host has the data interface off: lost segments, released as sent ones (the sender retransmits) */
	stub_take = -EACCES;
	zassert_equal(ring_ncm_send(DEV_A, frames, 2), 2);
	zassert_equal(done_n, 2);
}

ZTEST(zsdr_web_link_ncm, test_empty_batch_and_header_only_frame)
{
	struct dwmac_tx_frame frames[1] = {make_frame(0)};

	stub_take = 1;
	zassert_equal(ring_ncm_send(DEV_A, frames, 0), 0);
	zassert_equal(stub_n, 0);
	/* a control frame without a second piece */
	frames[0].b2 = NULL;
	frames[0].l2 = 0U;
	zassert_equal(ring_ncm_send(DEV_A, frames, 1), 1);
	zassert_equal(stub_frames[0].l2, 0);
}

ZTEST(zsdr_web_link_ncm, test_batch_is_capped_at_eight)
{
	struct dwmac_tx_frame frames[10];

	for (unsigned int i = 0; i < ARRAY_SIZE(frames); i++) {
		frames[i] = make_frame(i);
	}
	/* the stub would take them all: the copy holds 8, the rest stays with the caller */
	stub_take = 16;
	zassert_equal(ring_ncm_send(DEV_A, frames, 10), 8);
	zassert_equal(stub_n, 8);
	zassert_equal(done_n, 8);
	zassert_equal(done_args[7], (void *)7);
}

ZTEST(zsdr_web_link_ncm, test_error_on_a_capped_batch_releases_only_the_copied)
{
	struct dwmac_tx_frame frames[10];

	for (unsigned int i = 0; i < ARRAY_SIZE(frames); i++) {
		frames[i] = make_frame(i);
	}
	stub_take = -EACCES;
	zassert_equal(ring_ncm_send(DEV_A, frames, 10), 8);
	zassert_equal(done_n, 8);
}
