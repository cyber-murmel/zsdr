/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Capture bank of the ESP32-C3 dump engine: the upper 64 KiB half of the
 * 128 KiB SRAM block 1 at 0x3fca0000 (capture buffer 0x3fcb0000..0x3fcbffff),
 * handed to the engine through the SRAM owner register 0x600c1020 (block 1,
 * bit 1; upper half, bit 3).
 *
 * The FULL 128 KiB block is reserved, not just the 64 KiB capture buffer:
 * while the engine owns the block the CPU loses access to all of it. The
 * PHY-only image, its stacks and its heap stay in block 0. Block 2 is not a
 * capture bank: it contains ROM Wi-Fi state, including g_osi_funcs_p.
 * Not zeroed at boot.
 */

__zsdr_bank_org = 0x3fca0000;
__zsdr_bank_len = 0x20000;

/* The capture buffer is the upper 64 KiB half of the reserved block. */
__zsdr_bank_start = 0x3fcb0000;
__zsdr_bank_end = 0x3fcc0000;

.zsdr_bank __zsdr_bank_org (NOLOAD) :
{
	. += __zsdr_bank_len;
}

_heap_sentry = __zsdr_bank_org;
_libc_heap_size = _heap_sentry - _end;

ASSERT(_end <= __zsdr_bank_org, "zsdr: DRAM image overlaps the C3 capture block")
