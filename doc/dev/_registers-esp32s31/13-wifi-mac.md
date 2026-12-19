<!-- svd:registers:Wi-Fi MAC -->

### Wi-Fi MAC

The MAC block at 0x20104000 and its neighbors, nearly all undocumented.

**Hazards (JTAG sysbus, bench 2026-12-19).** A read of 0x20102000 (in the FE range of the HAL map, below WIFI_MAC at 0x20104000) stalls
the bus and hangs the chip: do not dump the 0x2010xxxx block blindly. Do not poke the TSF latch at
0x2010d814 and 0x2010d824 (a rule of the stream's session, no measurement recorded). JTAG reads
while a stream runs hang the chip intermittently at any address (0x201055xx, 0x20105600 and
0x20107500 seen; a full mid-stream dump succeeds about once in three): dump while stopped.

**The 136 TU freeze.** While streaming, the receiver's output freezes for about 1.75 us
(then a -16-16j sample for 0.1 to 0.15 us and a transient near full scale decaying in 0.4 us)
every 139.2657 ms, which is 136 x 1.024 ms (Wi-Fi TU) within 12 ppm, crystal-locked to the ADC,
at 2, 4, 10 and 20 MS/s, at 2210 and 2850 MHz, at a fixed gain and with the AGC. The first one
comes about 137 ms after the stream starts, and a stream restart re-arms it; the period is 136 TU
plus about 1.7 us, so a one-shot would be re-armed after each event (an inference). It is not a gap (0 lost
words) and not the AGC (fixed gain 70 froze in 53 of 53 periods). No register for it was found:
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
| Init | 0x1540002 |

Reads 0x01540002 in the dumps of 2026-12-19, stopped (after a stream) and streaming: an observed
value that the stream init sets, not a reset or PHY-init value. A note of the session says it
reads 0 after boot, which no dump file shows. Bits 31:2 = 0x550000 = 5570560 = 136 TU (139264 us)
in 40 MHz ticks, which suggested the freeze period. Four writes (through the UART `devmem`
tool `con448.sh`) each left the 139.266 ms grid unchanged: half the value mid-stream; bit 1
cleared mid-stream; 0x00aa0002 written while stopped (it survived the next stream start and was
read back during it); bit 1 cleared while stopped (kept through the next start). Untested: a
write before the first stream after boot. The register's function is unknown; the name is
this page's.

Evidence:

- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository); write tests, tool tmp/web-rx80/con448.sh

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

- *working* `lib/zsdr/src/zsdr_s31.c`:61-67, `lib/zsdr/src/zsdr_s31.c`:376-383, `lib/zsdr/src/zsdr_s31.c`:566
- *measured* bench 2026-12-19, tmp/web-rx80/d_stop1.txt and d_run1.txt (not in the repository)

<!-- svd:end -->
