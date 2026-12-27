# Receive at 80 MS/s, 4+4 bit items

<!-- nav-start -->
Previous: [The receive path of apps/vrt_49_2: host tool and tests](../../../apps/vrt_49_2/doc/receive-tools.rst) · Up: [vrt_49_2 reference](index.md) · Next: [Shell on the UART](shell.md)
<!-- nav-end -->

This page describes the 80 MS/s receive mode of vrt_49_2: the 4+4 bit items, how the window of the 4 bits is chosen, the <!-- term-ok -->
start checks and the one-core limit. Read it when you capture at 80 MS/s or debug a refused start. The commands are on
[Shell on the UART](shell.md).

## The mode

`CONFIG_APP_VRT_RX80` (default on) adds 80 MS/s to the receive rates. At that rate (and only that) a sample is one
byte, I in the high nibble and Q in the low one, each four of the receiver's ten bits, `[lsb+3:lsb]`, signed, cut
out of the value with no saturation. The data packets are VITA 49.2 4 bit items (payload format word 0xa00000c3, item and
item packing field size 3, in the context packets and the query-state acknowledge), the packets of a time: 1420 or 1440
samples; the ring, the cells and the packet rate are those of 40 MS/s at 8+8, the byte rate is the same. Every other
rate keeps 0xa00001c7. The window (`lsb`, 2 to 6, chosen at each start by the policy under Choice of the 4 bits) and the synchronizer <!-- term-ok -->
edge are in `vrt status` and in no VITA 49.2 field.

## Choice of the 4 bits

The window of the 4 bits (`lsb`, bits `[lsb+3:lsb]` of the receiver's 10) is chosen at every 80 MS/s start by a policy <!-- term-ok -->
(`vrt_lsb_policy()` in `vrt_pkt.h`, user decision 2026-12-01): with the automatic gain (AGC, the default) it is the
fixed `CONFIG_APP_VRT_RX80_LSB_AGC` (5: 16 steps of 32 counts, -256 to 224), no estimate; with a fixed gain the library's
estimate from a snapshot at the start (the lowest window that holds 99.9 % of the magnitudes) plus one step, capped at 6 <!-- term-ok -->
(`zsdr_diag16_cfg.lsb_margin`); `vrt lsb auto|2..6` pins a value (a ring at 80 MS/s starts again at once, the pin stays until
`vrt lsb auto`) and wins over both. Why: a value beyond the window wraps to a small one of the other sign, it does not <!-- term-ok -->
saturate, so a window that is too small spoils the samples that matter and one that is too large only costs resolution; <!-- term-ok -->
the 2.4 GHz band is bursty, the AGC holds the level where it is (measured spread of I/Q 35 to 40 counts with the AGC,
10 to 170 over runs) and the estimate from a snapshot of 10 us was too small in 4 of 26 and 18 of 25 automatic starts of two
boots. The window and where it came from (AGC, estimate plus one, pinned) are in `vrt status` and in the log line of <!-- term-ok -->
every start; it is in no VITA 49.2 field. Measured on cb1: AGC lsb 5; fixed gain 40 lsb 3 (estimate 2), fixed gain 71 lsb 6
(estimate 5); `vrt lsb 3` pinned, `vrt lsb auto` back to 5.

## Over-range indicator

The over-range indicator of the trailer is never set at 80 MS/s: a value beyond the window wraps and shows as a <!-- term-ok -->
small one of the other sign, so nothing in the nibbles says that a value was beyond it (a nibble of 0x7 or 0x8 is the
top of the window, which noise reaches in many packets). `vrt_over_range()` in `vrt_pkt.c` says it again. <!-- term-ok -->

## Asking whether the board takes 80 MS/s

A host that is not the subscriber may ask whether the board takes 80 MS/s: a dry run (action mode dry run, validation
acknowledge, sample rate 80e6 and the 4 bit format) is answered with a validation acknowledge that names the fields it
would refuse, and applies nothing (its own rate budget, 2 a second per address). An image without the mode names the
rate, so does an old image by saying nothing. The host must set the errors bit of the command's CAM word (bit 16): the
acknowledge lists errors only when it was asked for them, as VITA 49.2 has it, so a probe without that bit gets an
acknowledge that looks clean from an image that has no 80 MS/s, and must not be read as "accepted". The SoapySDR
module's probe (`CAM_PROBE`, 0x00910000: dry run, validation acknowledge, errors) sets it.

## Start and the synchronizer edge

The trials run at the lsb of the run, so a marginal edge shows itself: on 22 boots of one board the edge that was
not clean had 1 to 17 wrong samples of 2048 in 1 to 8 of 8 trials at lsb 5 (mostly one line of pad set B), and looked
clean at lsb 2. Both edges are tested in turn, the one that was chosen last first, 8 trials each at the most. The search ends early
when one edge has 3 clean trials and none with a wrong sample and the other has one, or when both have 2 trials with a wrong sample (or one with 64 or more: marginal edges had 1 to 17 of 2048, a bad phase of the clock hundreds).
Of the edges with 3 clean and fewer than 2 trials with a wrong sample the one with fewer of them is taken, then with fewer wrong samples, then the one tried first. After a refusal by the check of the run the library itself names the other edge, as `zsdr_diag16_edge_first()` does for an app with a check of its own: the next search gives that edge its trials until it has 3 clean ones and fewer than 2 with a wrong sample, and takes it then, whatever the other shows. The old search took the worse edge in 12 of 52 starts (3 of 13 boots with a real reset).

PARLIO's clock runs from the first trial to the end of the run, and the run's own start leaves its divider alone (it does reset the module): restarted for every
trial, its divider came up in one of two phases against the pad clock each time, and in about 1 boot in 25 one of them is
bad (both edges grossly wrong), which made the edge, and the check of the run, a matter of chance. When no edge is clean
and an edge had a wrong sample, the start draws another phase (the divider one 160 MHz cycle late), starts the trials
of both edges anew, and tries again, 8 phases at most; `vrt status` shows them as `phases`. Trials that only lose their
bursts draw no other phase, nor does a phase in which an edge counted at any point and lost it to a later trial. A bad phase costs 2 trials or a few more. On CB2 all 280 starts of 70 boots streamed at the first try, the 6 on a bad phase after one shift (230 to 620 ms); see
[the cause](../../dev/s31-rx80.md).

A ring start finds the clean edge of the GPIO synchronizer first and may be refused (-EIO) on some boots: the radio
thread tries again `CONFIG_APP_VRT_RX80_TRIES` times and then reports it and, `CONFIG_APP_VRT_RX80_RESTART_S` seconds later, begins another round, see `vrt status` on [Shell on the UART](shell.md) and
`vrt_cmd_context_failed()`. Time of a start, from the request of the ring to its first node, measured on cb1 (SMP,
24 boots, `vrt status`, and the `zsdr_diag16_api` test, with the old search that took the first edge with 3 clean trials): 27 ms when the first edge it tried
was the clean one, 135 ms when it was the other; the check of the run against the engine <!-- term-ok -->
adds 27 to 37 ms with the AGC. The search now tests both edges at the run's lsb. A clean trial takes about 10 ms and one with a wrong sample about 60 ms (it is compared at every offset); 4 to 5 trials took 85 to 135 ms, and
16 clean ones about 160 ms, 17 trials 190 ms: measured 85 to 190 ms. A trial that does not find the burst costs about as much as a dirty one and ends nothing early, but the search takes 40 trials at the most (all phases), so a start where none is clean fails after about 2.4 s at the most (60 ms each; computed, not measured). `zsdr_diag16_stop()` ends it between two trials.
So the first node comes some 110 to 230 ms after the request, measured. Every start tests both edges, a restart that keeps the edge (a setting changed) as well: 85 to 190 ms, plus the 27 to 37 ms check.
Nothing waits for the start with a timeout shorter than that: the radio thread runs it, and the library's check has its own 1.11 s.

zsdr-web has the same mode behind `CONFIG_ZSDR_WEB_RX80`, off by default and off in the web build of apps/multiapp, because its browser stream delivered only 9 to 14 MS/s at 80 MS/s: there 80 MS/s is vrt_49_2's alone (`apps/zsdr-web/src/verify.c` is its own small equivalent of `rx_verify.c`, with `ZSDR_WEB_RX80_*` options of the same defaults, and the sender's `ring_hold()` in place of `rxs_hold()`); see [zsdr-web](../../dev/zsdr-web.md).

## Check of every run

Every 80 MS/s run is checked against the engine before a sample goes to the host (`CONFIG_APP_VRT_RX80_VERIFY`, on in
this image). The library's start takes the synchronizer edge by its windows (see above), and where there is a bank checks the <!-- term-ok -->
run itself once more; this layout has no bank, so the app does it: the radio thread's first node asks the thread
`vrt_vfy` (`rx_verify.c`: stack and 36 KB of scratch in PSRAM, CPU 0), which calls `zsdr_diag16_ring_verify()`: a
snapshot of the dump engine beside the ring, taken with the MAC held still (`rxs_hold()`: the engine owns TCM group 1 for
some 20 us, where the frames' headers and the cells are, and no DMA may read it then), looked for in the ring's stream bit
for bit, as the library's own check does (up to 3 tries compare, up to 10 with the ones the timing spoils). The first nodes
of the run are dropped meanwhile, so nothing of a wrong run is sent. A run that is not the engine's (on marginal boots
an edge that the windows took had 402 of 768 samples wrong) ends there: it counts as a refused start, the other edge is <!-- term-ok -->
tried first (`zsdr_diag16_edge_first()`), and the retries and the give-up are those of any refusal (see Start and the synchronizer edge); the
context that reports a give-up is the only mark a host sees, nothing is added to VITA 49.2. A run that cannot be checked
(every try spoilt, the snapshot one byte throughout, no answer in 1.11 s) goes on, with a warning in the log and
`SKIPPED` in `vrt status`: 1.11 s is the worst case of the library's tries (3 that compare, at up to 300 ms, and 7
that the timing or the MAC spoils, at up to 30 ms), so a wrong edge, which compares 3 times, is answered inside it. An
answer that comes after that, or after its run was stopped by a setting, is discarded and counted as late: it never
refuses a run that streams.

Measured on cb1 (SMP): the check passed at the first try in all the starts at boot (16 boots). It takes 27 to 37 ms at
the first try with the AGC (the copy of the nodes into PSRAM and the search for the snapshot in them; the thread starts
40 to 50 us after the request), more with a quiet input at a fixed gain or a pinned low window (45 to 240 ms in a <!-- term-ok -->
dozen starts; not isolated: the search of a signal of few distinct values has many near matches to rule out), and
140 to 213 ms a try, 3 tries, with a wrong edge. It costs 264 B of group 0, 464 B of group 3 and 41 KB of PSRAM, none of
group 1.

## One core

One core cannot keep up with 80 MB/s (nor with 40 MS/s at 8+8): an image with the mode on one core (`onecore.conf` with
`CONFIG_APP_VRT_RX80=y`; `onecore.conf` itself leaves the mode out for this reason) drops whole nodes when the staging is
full and flags the loss in the next packet's trailer. Measured 10 min, `vrt_udp` on a wired host: 80 MS/s lost 21 %
of the samples (10.1 of 48.0 G, board: 2.16 M of 11.8 M nodes dropped), 40 MS/s at 8+8 31 % (7.5 of 24.0 G), none on
the network; the SMP image lost none of 48.0 G and 24.0 G.

## See also

- [App README](../../../apps/vrt_49_2/README.rst): the build, the images and the measured rates.
- [Shell on the UART](shell.md): `vrt lsb`, `vrt edge`, `vrt level`, `vrt refuse` and `vrt status`.
- [Receive path](../../../apps/vrt_49_2/doc/receive.rst): packets, context packet and the send path.

<!-- nav-start -->
Previous: [The receive path of apps/vrt_49_2: host tool and tests](../../../apps/vrt_49_2/doc/receive-tools.rst) · Up: [vrt_49_2 reference](index.md) · Next: [Shell on the UART](shell.md)
<!-- nav-end -->
