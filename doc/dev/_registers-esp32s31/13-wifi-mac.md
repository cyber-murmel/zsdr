<!-- svd:registers:Wi-Fi MAC -->

### Wi-Fi MAC

The MAC block at 0x20104000 and its neighbors, nearly all undocumented.

**Hazards (JTAG sysbus, bench 2026-12-19).** A read of 0x20102000 (in the FE range of the HAL map, below WIFI_MAC at 0x20104000) stalls
the bus and hangs the chip: do not dump the 0x2010xxxx block blindly. Do not poke the TSF latch at
0x2010d814 and 0x2010d824 (a rule of the stream's session, no measurement recorded). JTAG reads
while a stream runs hang the chip intermittently at any address (0x201055xx, 0x20105600 and
0x20107500 seen; a full mid-stream dump succeeds about once in three): dump while stopped.

**The 136 TU freeze (cause found 2026-12-19: the baseband watchdog, see [Baseband watchdog](#baseband-watchdog)).** While streaming, the receiver's output freezes for about 1.75 us
(then a -16-16j sample for 0.1 to 0.15 us and a transient near full scale decaying in 0.4 us)
every 139.2657 ms, which is 136 x 1.024 ms (Wi-Fi TU) within 12 ppm, crystal-locked to the ADC,
at 2, 4, 10 and 20 MS/s, at 2210 and 2850 MHz, at a fixed gain and with the AGC. The first one
comes about 137 ms after the stream starts, and a stream restart re-arms it; the period is 136 TU
plus about 1.7 us, so a one-shot would be re-armed after each event (an inference). It is not a gap (0 lost
words) and not the AGC (fixed gain 70 froze in 53 of 53 periods). The search that preceded the
finding ruled out the following (the BB watchdog's idle check, 0xaa x 2^15 / 40 MHz = 139.264 ms, is the cause;
R448C's bits 31:2 = 0x550000 = 0xaa shifted left by 15, in ticks of the 40 MHz clock, is the same product as the watchdog's limit (the raw word 0x01540002 = (0xaa shifted left by 17) | 2); a MAC-side copy of it is inferred, not shown):
the TBTT block (0x2010d858, 85c, 8b4, 8c0, 87c to 894, 830) reads 0, the MAC power register
0x20104de0 and the wdev timers 0x20104df0 to 0x20104dfc read 0 (`mac_init()` never ran, reads there
are safe), 0x20104ddc bit 4 clears without effect, the dump engine is not
shown to be it: both tests that touched the engine (the COUNT write and the MODEM_SYSCON
RST_DATA_DUMP pulse) stopped it, and the freezes continued with RUN 0 (16384 words x 8.5 us is
also 136 TU, which proves nothing); a COUNT change with RUN kept set is untested (setting RUN
mid-stream over `devmem` later broke the websocket stream). None of the identity rewrites or strobes of
the diag start's registers mid-stream moved the phase of the 139.2657 ms grid. Calling
`zsdr_s31_diag_start()` mid-stream hangs the chip (in the non-HDX build: group_take plus the DUMP_USAGE hand-over), `zsdr_s31_rx_on()` mid-stream does not re-arm.
Evidence: *measured* bench 2026-12-19, tmp/web-rx80 scripts and dumps (not in the repository)

#### Register MAC_R448C_REG (0x2010448c)

Unknown, bits 31:2 equal 0x550000 (136 TU at 40 MHz)

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Reads 0x01540002 in the dumps of 2026-12-19, stopped (after a stream) and streaming: an observed
value that the stream init sets, not a reset or PHY-init value: it reads 0 after boot (a session note; no
dump file shows it) until the first stream init. Bits 31:2 = 0x550000 = 5570560 = 136 TU (139264 us)
in 40 MHz ticks = 0xaa shifted left by 15, which suggested the freeze period; the raw word is
(0xaa shifted left by 17) | 2, the BB watchdog's search limit again (a MAC-side copy is inferred). Four writes (through the UART `devmem`
tool `con448.sh`) each left the 139.266 ms grid unchanged: half the value mid-stream; bit 1
cleared mid-stream; 0x00aa0002 written while stopped (it survived the next stream start and was
read back during it); bit 1 cleared while stopped (kept through the next start). Untested: a
write before the first stream after boot. The register's function is unknown; the name is
this page's.

Evidence:

- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository); write tests, tool tmp/web-rx80/con448.sh

#### Register MAC_R4C8C_REG (0x20104c8c)

Extended coexistence word (inferred)

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Reads 0xa3c81d2c in both states (2026-12-19). The C5's libcoexist uses the Wi-Fi MAC's +0xc8c for the
external coexistence word, hence the guess; the S31 has no coex blob to confirm it. Unknown function.

Evidence:

- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)
- *derived* C5 libcoexist.a disassembly

#### Register MAC_RX_REG (0x20104ddc)

Receiver enable

| Bits | 31:5 | 4 | 3:0 |
|---|---|---|---|
| Field | (unknown) | MAC_EN | (unknown) |

**MAC_EN** Turns the receiver on. (R/W)

Without bit 4 the receiver gives only the ADC's own noise whatever the gain: the gain has no
effect. librftest's `mac_init()` sets it, among much the receive path does not need; the Wi-Fi
driver's start must too, as upstream's image never writes it. Clearing it with the receiver
running (`zsdr_s31_rx_mute()`) freezes the bus on its last value (`zsdr_diag16.c`:531).
Toggling bit 4 over JTAG mid-stream on 2026-12-19 left the phase of the 136 TU freeze
unchanged. The library sets it at each tune and clears it to mute. Reads 0x00000051 in both
states (2026-12-19), and 0x00000041 after a clear.

Evidence:

- *working* `lib/zsdr/src/zsdr_s31.c`:61-67, `lib/zsdr/src/zsdr_s31.c`:399-406, `lib/zsdr/src/zsdr_s31.c`:589
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

#### Register MAC_POWER_REG (0x20104de0)

MAC power register (unknown fields)

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Reads 0 on the bench: `mac_init()` never ran. Reads there are safe (the wdev timers at 0x20104df0 to
0x20104dfc read 0 too).

Evidence:

- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Modem timer block (undocumented) -->

### Modem timer block (undocumented)

Four slots 0xa0 apart from 0x20108400, no HAL documentation on any chip. Each slot reads +0x38 = 3 and
+0x3c = 0x1f with its counters 0, the same running and stopped. A version word at +0x3fc
(0x201087fc) reads 0x02509010. Clearing all eight words mid-stream and before a stream start (they stay 0)
left the 136 TU freeze unchanged (2026-12-19): ruled out, no effect on RX is known.
Evidence: *measured* bench 2026-12-19, tmp/web-rx80 `regm.sh` (not in the repository)

#### Register MODEM_TIMER_SLOT0_A_REG (0x20108438)

Slot 0 word (the three other slots follow at +0xa0)

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Reads 3 at +0x38, and the next word (+0x3c) reads 0x1f. Function unknown.

Evidence:

- *measured* bench 2026-12-19, tmp/web-rx80 `regm.sh` (not in the repository)

#### Register MODEM_TIMER_VERSION_REG (0x201087fc)

Version word (inferred from its value and place)

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Reads 0x02509010.

Evidence:

- *measured* bench 2026-12-19, tmp/web-rx80 `regm.sh` (not in the repository)

<!-- svd:end -->

<!-- svd:registers:Modem low power control -->

### Modem low power control

Decodes only 0x80 bytes, mirrored up to 0x3ff, from 0x2010f000. On the C5 the coexistence hardware
timers sit at +0x400 (16 bytes per timer, enable at +0x408 bit 0, disable at +0x40c, ticked from
COEX_LP_CLK_CONF) per the C5's libcoexist; on the S31 there is no coex blob or header, 0x2010f400 to
0x2010f5fc read 0 running and stopped, and COEX_LP_CLK_CONF reads 0 (no clock): the timers are idle
and ruled out as the 136 TU freeze (2026-12-19).
Evidence: *measured* bench 2026-12-19, tmp/web-rx80 dumps (not in the repository)
Evidence: *derived* C5 libcoexist.a disassembly

#### Register MODEM_LPCON_COEX_LP_CLK_CONF_REG (0x2010f008)

Clock of the coexistence timers (inferred from the C5)

| Bits | 31:0 |
|---|---|
| Field | (unknown) |

Reads 0 on the S31 (no clock).

Evidence:

- *measured* bench 2026-12-19, tmp/web-rx80 dumps (not in the repository)

<!-- svd:end -->
