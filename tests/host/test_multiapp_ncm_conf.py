# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/multiapp/ncm.conf: the send NTB of the web build's USB network. It may not exceed what the Linux host takes
(16384 B, cdc_ncm.h CDC_NCM_NTB_DEF_SIZE_RX), and the datagram count must be what the ring sender's frames fill:
more datagrams than fit leave the NDP's entries unused (and the tx_free of the driver promising frames that do not
fit), fewer waste the block. The arithmetic is that of usbd_cdc_ncm.c: NTH16 (12 B), NDP16 (8 B and 4 B per entry,
one more than datagrams), each datagram at a multiple of 4."""

import re

from conftest import REPO

NTH16, NDP16_HEAD, NDP16_ENTRY, ALIGN = 12, 8, 4, 4
HOST_RECV_MAX = 16384  # cdc_ncm.h CDC_NCM_NTB_DEF_SIZE_RX (Linux v6.18)
SEGMENT = 1388  # apps/zsdr-web/src/ring.c SEG_BYTES: the TCP payload of one frame
ETH, IP4, IP6, TCP = 14, 20, 40, 20


def conf(name):
    values = {}
    for line in (REPO / "apps/multiapp" / name).read_text().splitlines():
        m = re.fullmatch(r"CONFIG_(\w+)=(\d+)", line.strip())
        if m:
            values[m.group(1)] = int(m.group(2))
    return values


def block_bytes(datagrams, frame):
    """Size of an NTB with the given number of frames of frame bytes each."""
    start = NTH16 + NDP16_HEAD + (datagrams + 1) * NDP16_ENTRY
    pitch = (frame + ALIGN - 1) // ALIGN * ALIGN
    return start + (datagrams - 1) * pitch + frame


NCM = conf("ncm.conf")
SIZE = NCM["USBD_CDC_NCM_SEND_NTB_MAX_SIZE"]
DATAGRAMS = NCM["USBD_CDC_NCM_SEND_MAX_DGRAM_PER_NTB"]
FRAME4, FRAME6 = ETH + IP4 + TCP + SEGMENT, ETH + IP6 + TCP + SEGMENT


def test_the_segment_is_the_rings():
    ring = (REPO / "apps/zsdr-web/src/ring.c").read_text()
    assert re.search(r"#define SEG_BYTES\s+\(4U \+ PKT_BYTES\) /\* %d \*/" % SEGMENT, ring), "SEG_BYTES changed"


def test_the_block_is_no_bigger_than_the_host_takes():
    assert SIZE <= HOST_RECV_MAX, f"{SIZE} B: the Linux host caps its receive block at {HOST_RECV_MAX}"


def test_the_block_is_a_multiple_of_the_alignment():
    assert SIZE % ALIGN == 0


def test_every_datagram_of_the_count_fits_the_block():
    assert block_bytes(DATAGRAMS, FRAME6) <= SIZE, "too many datagrams for the block with IPv6 frames"
    assert block_bytes(DATAGRAMS, FRAME4) <= SIZE, "too many datagrams for the block"


def test_one_more_datagram_would_not_fit():
    assert block_bytes(DATAGRAMS + 1, FRAME4) > SIZE, "the block has room for more datagrams (IPv4 frames)"


def test_a_maximal_frame_fits_an_empty_block():
    """The driver's BUILD_ASSERT: NET_ETH_MAX_FRAME_SIZE (1514 B, no VLAN) next to the NDP of every entry."""
    assert NTH16 + NDP16_HEAD + (DATAGRAMS + 1) * NDP16_ENTRY + 1514 <= SIZE


def test_the_receive_block_stays_small():
    """The board receives ACKs and requests only (ncm.conf): 2 KB. It holds two datagrams, not one: with one the board
    took at most 8.6 k ACKs/s, too few for a stream whose peer sends one ACK per two frames (ceiling of ACKs per second)."""
    assert NCM["USBD_CDC_NCM_RECV_NTB_MAX_SIZE"] <= 2048 and NCM["USBD_CDC_NCM_MAX_DGRAM_PER_NTB"] == 2


def test_the_web_build_pays_for_the_blocks():
    """The two send blocks of 16 KB come from the HTTP server's context (PSRAM), the USB stack and two TX buffers."""
    web = conf("web.conf")
    assert web["USBD_THREAD_STACK_SIZE"] <= 2048
    assert web["NET_BUF_TX_COUNT"] <= 18
    ld = (REPO / "apps/multiapp/net_psram_s31.ld").read_text()
    assert "http_server_core.c.obj(.bss.server_ctx)" in ld
