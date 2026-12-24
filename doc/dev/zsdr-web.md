# Browser SDR (zsdr-web)

<!-- nav-start -->
Previous: [Code placement](code-placement.md) · Up: [Reference](index.md) · Next: [Direct link without a router](direct-link.md)
<!-- nav-end -->

Status: in development, measured on the CoreBoards cb1 and cb2 between 2026-12-10 and 2026-12-11. It is in the release set, but no tag has it yet.

`apps/zsdr-web` turns the ESP32-S31 CoreBoard into a browser SDR. Read this page to build and install it, run the tests without a board, and follow the wire protocol and the throughput limits.

## Overview

The board runs an HTTP server on port 80. It serves the web page (spectrum, waterfall, tune, rate and gain controls) from the flash volume `/FLASH:` (a USB stick too, in a build with `CONFIG_ZSDR_WEB_USB_STICK`). The browser takes samples over the WebSocket `/iq`. Control goes the other way as JSON text frames on the same socket. `GET /info` lists what the radio can do.

| Part | Where | Job |
|---|---|---|
| `radio.c` | `apps/zsdr-web/src` | settings, the thread that runs the `diag16` ring |
| `stream.c`, `pack.c` | `apps/zsdr-web/src` | ring nodes to VRT packets and messages, sender thread, one client at a time |
| `ctl.c` | `apps/zsdr-web/src` | parse control JSON, build ack, error and `/info` |
| `usb_disk.c` | `apps/zsdr-web/src` | USB host MSC volume `/USB:`, the `zsdr_web` shell commands |
| `netsvc.c` | `apps/zsdr-web/src` | the MCUmgr arm gate for file upload |
| `web/zsdr-core/` | `web/zsdr-core` | the C core compiled to wasm (`core/`), the rx and DSP workers, `gpu_check.js`, `lag.js` and `loop_load.js` (`js/`), built into `dist/` with `make` |
| `web/zsdr-qt/` | `web/zsdr-qt` | the GUI, a Qt Quick app compiled to WebAssembly (see [Qt GUI](#qt-gui)); its `dist/` is the page |
| `tools/` | `apps/zsdr-web` | `install_www.py`, `mock_server.py`, `vrt_build.py`, `board_proxy.py` |

`pack.c` and `ctl.c` are pure C without Zephyr, so the unit tests cover them. The packet code comes from `apps/vrt_49_2` (`vrt_pkt.c`, `vrt_cmd.c`).

The page is served from `/FLASH:/www`. A stick is opt-in, for development: with `CONFIG_ZSDR_WEB_USB_STICK=y` (`-DZSDR_WEB_USB_STICK=y` on the `west build` line of `apps/zsdr-web` adds `stick.conf`, which also sets the host's stack sizes) the OTG port is a USB host, the page comes from `/USB:/www` while a stick holding it is mounted, and the shell has `zsdr_web cp`, `rm` and `mkfs yes`. Off, the default, there is no USB host, and the multiapp web build has no stick either (see below). The USB host MSC class lives in the Zephyr fork (`subsys/usb/host/class/usbh_msc.c`). A stick may be formatted FAT32 with the shell command `zsdr_web mkfs yes`, which erases it.

## Build, flash and install the page

Run in the dev shell (`nix-shell shell.nix`) from the repository root. Use `.claude/coord/wt.sh` in a worktree.

```
west build -b esp32s31_function_coreboard/esp32s31/hpcore apps/zsdr-web -d build-clanker/esp32s31_function_coreboard/zsdr-web-app --sysbuild
west flash -d build-clanker/esp32s31_function_coreboard/zsdr-web-app
```

`sample.yaml` has the build-only case `zsdr.zsdr-web`. Image setup lives in `prj.conf`, `socs/esp32s31_hpcore.conf` and `net_override.conf`, applied after the shared network and MCUmgr settings.

`make -C web/zsdr-core` bundles the modules of `js/` into `dist/dsp_worker.js` and `dist/rx_worker.js` (`web/zsdr-core/bundle.py`), and `web/zsdr-qt` copies them into its own `dist/`: a board has about eight free TCP connections, and a browser loading sixteen module files at once, or two tabs, was refused (ERR_CONNECTION_REFUSED). The sources stay plain modules.

To install the page on a stick of a build with the stick option, or in the flash volume, copy `web/zsdr-qt/dist/` (build it first: `nix-shell web/zsdr-qt/shell.nix --run 'make -C web/zsdr-qt'`) with the text files as `.gz` alone (about 7.5 MB instead of more than 28 MB; the flash volume is 11.6 MB). The Zephyr HTTP server serves `index.html.gz` as `index.html` by `Accept-Encoding`; `--with-originals` keeps the plain files too, for a stick read by a client without gzip. `install_www.py` takes `web/zsdr-qt/dist` by default and refuses a dist that lacks `index.html` or `zsdr_core.wasm`.

```
python3 apps/zsdr-web/tools/install_www.py --standalone /run/media/USB/www    # stick on the PC
python3 apps/zsdr-web/tools/install_www.py --standalone /tmp/stage            # stage for MCUmgr
```

Stage the files, arm MCUmgr on the board shell and upload them (with the stick option, `zsdr_web cp` then copies them to a stick):

```
mcumgr arm 30                      # board shell: answer MCUmgr for 30 minutes
west mcumgr -t 'fe80::...%enp2s0' fs put /tmp/stage/index.html.gz /FLASH:/www/index.html.gz   # per file, IPv6 only
zsdr_web cp                          # board shell, stick option only: /FLASH:/www to /USB:/www
```

Open `http://zsdr.local/`; on a direct cable see [Direct link without a router](direct-link.md). `zsdr_web www` prints the directory in use, `zsdr_web ls [path]` lists a directory.

## Standalone and in multiapp's web build

The page also runs in multiapp's web build ([The web build](../apps/multiapp/web-build.md)), where `zsdr_web` is one of two apps that the board runs one at a time.

| | Standalone `apps/zsdr-web` | multiapp web build |
|---|---|---|
| Page URL | `/` | `/zsdr-web/` (`/` lists the apps) |
| Page files | `<drive>/www/` | `<drive>/www/zsdr-web/` |
| Start | at boot | `POST /apps/run` or the button on `/` |

`install_www.py <target>` writes the multiapp layout (the files go into `<target>/zsdr-web/`, so give it the `www` folder of the drive); `--standalone` writes them into the target itself. Both layouts are gzip only: the compressible files are written as `.gz` alone, `--with-originals` keeps both. A board without the page in multiapp answers `/zsdr-web/` with a note that it is not there. In the multiapp web build on the S31 the page lives in the flash volume as `www/zsdr-web/`, gzip only. The OTG port of that build is the USB network (CDC-NCM), so it has no USB stick: only the standalone `apps/zsdr-web` image can have one, as an opt-in (`CONFIG_ZSDR_WEB_USB_STICK`). The volume is the 11.6 MB FAT at 0x460000 behind two 2 MiB slots ([Flash layout](flash-layout.md)). How the page gets into the volume: [The web build](../apps/multiapp/web-build.md#build-and-flash).
The `/apps` interface and the other URLs are in [The web build](../apps/multiapp/web-build.md). The running app serves `/NAME/info` and `/NAME/iq` (503 while it does not run). The release's web image has the page in its FAT volume (`multiapp_fat.img`, inside `merged.bin`); `nix-build -A webPage` builds the page from `web/zsdr-qt` with the pinned toolchain of `web/zsdr-qt/nix/`, to the same page as `make`.

## Run and test without a board

The mock server stands in for the board: static files, `/info`, and `/iq` with a synthetic tone in noise, paced in real time. It needs `websockets` and `numpy`. Run the tests in `nix-shell web/zsdr-qt/shell.nix`: the tests that serve the page build its dist there and skip with a reason when `qt-cmake` is missing; `test_install_www_refuses_unbuilt_dist` needs no dist.

```
python3 apps/zsdr-web/tools/mock_server.py --port 8080 [--rate 1250000] [--tone 125000]
pytest -q tests/host/test_zsdr_web_mock.py        # contract: files, /info, epoch, packets, install_www
scripts/run-unit-tests.sh -s tests/unit/zsdr_web_pack   # pack.c and ctl.c on native_sim
```

`board_proxy.py` serves `web/zsdr-qt/dist` from the host and forwards `/info` and the `/iq` WebSocket to a real board, so the page runs against hardware without a stick. It needs `aiohttp`: `nix-shell -p python3Packages.aiohttp --run 'python3 apps/zsdr-web/tools/board_proxy.py <board-ip> [--port 8080]'`.

The browser test (`tests/host/test_zsdr_web_browser.py`) runs the Qt page in headless Chromium against the mock server. It needs Playwright and the Qt shell (`nix-shell web/zsdr-qt/shell.nix`, which has `qt-cmake` to build `web/zsdr-qt/dist`), and is skipped without them. Its header holds the working NixOS command. It checks the tone bin, that a burst shorter than a row shows in the max row, the stream counters (no gaps, no dropped frames, books balanced), tune and rate with the epoch (also inside one measurement period), `hashchange`, load shedding with an artificially slow worker, the DSP load in the status bar, the per-thread load figures (sane at mock rate, and a 300 ms DSP stall and a busy main thread show up in them).

`tests/host/test_zsdr_web_stability.py` runs the page against mock faults, each with its own server: `--restart-ms N` (no samples for N ms after every ack, like the radio restart), `--loss-percent P` (shed messages with the loss bit and the counter and time stamp advancing), `--freeze-after-s S` (the first connection goes silent, TCP stays open), `--clock-ppm P` (time stamps run P ppm slow against wall time, like crystal drift) and `--refuse-tune` (every tune gets an err). It checks that a change does not freeze the waterfall, that upstream loss is not client lag, that ops while disconnected do not stall the next connection, that a silent board is dropped after 3 s and reconnected, that a broken core and a failing `/info` show up, that a lost WebGL context restarts the page, that clock drift is not lag, that a stalled worker sheds its backlog and catches up, that a refused tune does not keep the stream from starting, that `--bad-every N` (a message with a stray tail) costs only that message when several messages share a batch, that an ack does not overtake older data in a batch, that a stalled DSP worker makes the rx worker discard instead of queue (and every message is then discarded or handled), and that reconnects leave no gap or parse error.

The page runs two workers: `rx_worker.js` owns the WebSocket (connect, retry, 3 s silence check, close code 4001, ops to the board) and only receives and batches, `dsp_worker.js` owns the wasm core. The main thread joins them with a `MessageChannel`, so data does not pass through it. The rx worker appends sample messages to a batch and transfers it to the DSP worker at 64 KiB (about 0.8 ms at 80 MB/s, half the core's 128 KiB input buffer) or 2 ms after its first message, whichever comes first; a text message or a connection event flushes the batch first and follows it, so data, ack and context keep the board's order. The batch carries the length of every message and the DSP worker feeds the core one message at a time, so a message that does not parse (truncated, mis-sized) costs only itself; the mock's `--bad-every N` makes every Nth message such a one. This keeps socket reads going while the DSP worker runs an FFT (one thread did both before and lost data at 40 MS/s). The status bar shows the rx worker's load as `net`; `window.zsdr.rx_messages` and `rx_batches` count its messages and batches, `messages_handled` the messages the core was given, and `batches_dropped` (analysis skipped because the worker was more than 150 ms behind) and `batches_oversize` (a batch above the core's input buffer, refused whole) count batches; `messages_refused` counts the messages in the refused ones. The DSP worker answers every batch with the bytes it handled; the rx worker keeps at most 16 MiB (0.2 s at 80 MB/s, more than the 150 ms after which the DSP worker sheds data anyway) of sent and unanswered bytes and discards whole messages beyond that, so a stalled DSP worker cannot grow the queue until the tab dies. `rx_discarded_messages` and `rx_discarded_bytes` count them (their samples are unknown; they usually show as a gap, but the packet counter has only 4 bits), `rx_outstanding_bytes` and `rx_peak_outstanding_bytes` are the queue now and its peak since the connection opened (`set_rx_limit_bytes` restarts the peak), and the status bar shows `discarded`. `window.zsdr.set_rx_limit_bytes(n)` lowers the limit for tests. Every message received is either discarded or handled: `rx_messages == rx_discarded_messages + messages_handled + messages_refused` once the stream has stopped.

GPU check (`web/zsdr-core/js/gpu_check.js`): software WebGL (SwiftShader, the default of a Chromium without a usable GPU path) costs about 2.2 CPU cores at 1280x720 and takes them from the receive thread (loss per message at 40 MS/s, JS page, before 2026-12-14, Chromium 158 without Playwright: 0.75 to 0.79 % with SwiftShader, 0.07 to 0.09 % with Vulkan on a GPU). After the page is up (not awaited, startup is not delayed) the page reads the WebGL2 renderer through `WEBGL_debug_renderer_info` (software if it matches `SwiftShader|llvmpipe|softpipe|software`; a lost context or missing debug info gives `null`, which is unknown, never hardware) and `isSecureContext`, publishes `window.zsdr.gpu = {webgl_renderer, webgl_software, secure_context, webgpu}` at once, and fills `webgpu` later: `true` for a non-fallback adapter from `navigator.gpu.requestAdapter()`, `false` for none, a fallback adapter, or no answer within 2 s (`null` until then). A banner appears above the Qt canvas only for software WebGL, with one command line from `location.origin`: `chromium --enable-features=Vulkan '--unsafely-treat-insecure-origin-as-secure=<origin>'`. The origin flag (quoted, a bracketed IPv6 origin would glob in zsh) is added only when the page is not a secure context (a board page is plain `http://<ip>`, where `navigator.gpu` does not exist; `localhost` and `127.0.0.1` count as secure), since the same relaunch gets WebGPU working too. The banner says to quit Chromium completely first (a running instance ignores the flags) and points at `chrome://gpu`. WebGPU is unused so far, so its absence is only in `window.zsdr.gpu`, never a banner. Dismiss is remembered in `localStorage` per hint content. A browser that is not Chromium-based (`userAgentData` brands, or the UA string on an insecure page, where `userAgentData` is missing) gets the note that zsdr-web supports Chromium instead of the command. Without WebGL2 the page cannot start: the status message says so and gives the same command. `tests/host/test_zsdr_web_browser.py` covers these with their own mock server (the newest client evicts the others): the software case, the quoted origin flag (the mock reached as `zsdr.test` through `--host-resolver-rules`), dismissal across a reload, a hanging `requestAdapter`, missing WebGL2, and a GPU launch with no banner at all (skipped when its renderer is still software).

Per-thread load: the `busy` figures only add up the time inside our handlers, which misses what the browser spends per message to dispatch it. A Chromium thread handles about 26k messages/s at best (a bare worker; the page receives about 19k/s at 40 MS/s), so on the board `net` showed 7 % (JS page, before 2026-12-14) while that thread was near 75 % saturated. Each thread (rx worker, DSP worker, main) therefore also runs a chained 10 ms `setTimeout` (100 tiny tasks/s, `web/zsdr-core/js/loop_load.js`) and measures how long after its due time it fires: it runs only after the loop has worked off what was queued before it. (A `setInterval` would not do: Chrome keeps it on a drift-free grid, so a steadily late loop would read about 0.) This is a responsiveness figure, not a CPU share: with many tiny tasks a thread can be 75 % busy and still run the timer promptly. The board measurement showed the rx worker thread at 76 % CPU (per-thread `/proc`) while `rx_busy` said 7.6 %; compare the lateness with that when judging saturation. `window.zsdr.load` holds, per 500 ms period of the DSP worker's report, `net`, `dsp` and `main`, each with `late_mean_ms` and `late_max_ms` (about 0 when idle, in the tens of ms when saturated; a hidden tab throttles the main thread's timer, so read `main` on a visible page). `main` also has `frame_mean_ms` and `frame_max_ms` (interval between animation frames) and `draw_mean_ms` and `draw_max_ms` (the time the scene graph spends on a frame, from the render signals of the scene graph). The status bar shows them as `net 7 % late 0.3/2 ms`, `DSP ...` and `main late m/M ms, frame f/F ms, draw d/D ms`; `rx_busy` and `busy` stay. The `net` figures merge the rx worker's reports since the last DSP report (mean weighted, max of max), so they are up to 500 ms old.

The worker measures its lag from the time stamps of the data packets (the board stamps sample time from its own crystal): the offset of wall time minus stream time of a message, less the smallest such offset within the last 5 s of stream time (`web/zsdr-core/js/lag.js`). The minimum follows clock drift, a real backlog stays visible however long it lasts and is shed until the worker has caught up, and a new epoch or a stream that goes back in time starts the measure again. A radio restart pause or samples the board shed move both clocks, so neither counts. Batches are shed only when that lag exceeds 150 ms; `batches_dropped` counts them per connection (and is reset by a new configuration) and counts only batches that carried samples. The core counts no gap or loss bit on the first data packet after an epoch change, where the board drops its old buffers.

## Wire protocol

`/info` returns JSON: `board`, `fw`, `proto`, `rates` (samples per second), `formats` (`"8+8"`, and `"4+4"` with `CONFIG_ZSDR_WEB_RX80`, which adds the rate 80000000 and an `lsb` field, the range of the 4 bits), `freq_min_hz`, `freq_max_hz` and `gains`. The tuning range is 2200 to 2900 MHz.

### Data

One WebSocket message holds whole VRT 49.2 packets back to back. The board packs one ring node of three data packets (4152 bytes) into each message and sends it fragmented as RFC 6455 allows: the first frame is binary without FIN (byte 0x02), the second a continuation without FIN (0x00), the third a continuation with FIN (0x80), each with its own 0x7e and 16 bit length of one packet. No other frame (a text reply, a context packet, the close) goes between the fragments. A browser delivers the three as one message, which cuts the message rate Chrome has to handle. The mock packs three per message too. A client reads packet sizes from the header and not from a constant. <!-- term-ok -->

| Field | Value |
|---|---|
| Data packet | type 1 (data with stream ID), 20 byte header, payload, 4 byte trailer |
| Payload | 4080 bytes of 8+8 bit items (signed I, then Q); at 80 MS/s (`CONFIG_ZSDR_WEB_RX80`) 4+4 bit items, one byte a sample, I in the high nibble, Q in the low one, payload format word 0xa00000c3 |
| Header | packet count (4 bit), stream ID 1, integer and fractional time stamp |
| Trailer | bit 24 and bit 12: sample loss |

The time stamp counts samples since boot at the current rate. The 4 bit packet count and the time stamp make a gap visible even when the loss bit is lost.

### Context packets and the epoch

A context packet (type 4) carries bandwidth, center frequency (Q44.20 Hz), gain (Q9.7), sample rate, the state and event word and the payload format. Its first fields hold the change indicator.

The low 8 bits of the state and event word are the settings epoch. Every change of tune, rate, gain or start and stop starts a new generation of the settings, and the epoch is its low 8 bits. A context goes out first on connect, right after each change, and once a second. The page applies a context to the data that follow it, and ignores data of an older epoch.

The board drops messages of an older generation instead of sending them, so no packet after a context carries the old settings.

### Sample loss

Two cases set the loss bit in the trailer of the next packet:

- No buffer is free: the sink drops the ring node unpacked.
- The sender skipped messages: it sees a gap in the message sequence number and marks the first packet after it (`ws_pack_mark_loss`).

A gap in the sample index does the same inside `ws_pack_add`.

### Control

Control frames are JSON text on the same socket. Each valid frame is acknowledged with the epoch that holds the change. A bad frame gets an error.

| Request | Answer |
|---|---|
| `{"op":"tune","hz":2437000000}` | `{"op":"ack","epoch":N}` |
| `{"op":"rate","sps":1250000}` (a rate of `/info`) | ack |
| `{"op":"gain","db":30}` or `{"op":"gain","db":"auto"}` | ack |
| `{"op":"start"}`, `{"op":"stop"}` | ack |
| anything out of range or unknown | `{"op":"err","msg":"..."}` |

The ack is sent before the context of the new settings. Only one client holds the stream at a time: a new connection replaces the one that holds it. The old client gets the close code 4001 (`replaced`) only if it still reads: the close frame is sent without blocking and dropped after 200 ms (`CLOSE_SEND_MS`, `src/stream.c`), so a frozen client never sees it. A client that is alive but no longer reads (a stopped process, a frozen background tab) keeps its TCP window shut: when data waits and the window stays shut for 10 s (`RT_ZERO_WINDOW_MS`, `src/ring_tcp.c`), the ring sender aborts the connection (`net_tcp_ext_abort`, `src/ring.c`): the peer gets a reset, no close frame. A reader paused for a few seconds is kept. <!-- term-ok -->

## Throughput

Numbers are measured (M) on the CoreBoards against a Linux host over Ethernet. The first table and its tuning are the first run (cb1, 2026-12-10, before the ring sender); the section after them has the current numbers. The unit is delivered MS/s of complex samples.

| Setting | Result |
|---|---|
| Default rate | 1.25 MS/s (M): 1.244 to 1.250 delivered, 0 to 5 loss flags per 60 s |
| 1 MS/s | clean (M) |
| 1.6 MS/s | nearly clean (M), 0 to 6 loss flags per 60 s |
| 2.0 MS/s requested | 1.86 to 1.94 delivered with the tuning below (M) |
| 2.5 MS/s requested | 1.58 delivered after the thread pinning (M) |

In that first run the ceiling was the TCP send path, not the radio (the ring sender below removed it). The CPU is not saturated (cpu0 83 % idle, cpu1 36 % busy at 2.5 MS/s requested). The Zephyr TCP connection lock serializes about 400 us per segment (M): the sender takes about 307 us (copy into the send queue 51, copy for the segment 30, software checksum 43, Ethernet send 92, other about 74) and each ACK about 95 us. The receive thread waits about 416 us per ACK on that lock, so the MAC misses ACKs.

### Rates up to 40 MS/s, and 80 MS/s

`/info` offers 640 kS/s to 5 MS/s (ten steps), then 8, 10, 16, 20 and 40 MS/s, and 80 MS/s (4+4 bit items) only with `CONFIG_ZSDR_WEB_RX80` (needs `CONFIG_ZSDR_DIAG16_WIDE4`; off by default, and off in the web build of apps/multiapp: the browser stream delivered 9 to 14 MS/s at 80 MS/s on the CoreBoard, so 80 MS/s there is vrt_49_2's). What made 40 MS/s possible, in the order it was built:

1. The ring sender (`ZSDR_WEB_RING`, with `ZSDR_WEB_RING_ISR_ACK`, described under "Ring sender" below): the stream bypasses the TCP connection lock. Staging and spill depend on it.
2. The packer copies and sums with PIE (`ZSDR_WEB_PIE`) and `ws_radio` is pinned to CPU 1, the core with the vector unit.
3. `-falign-functions=16` for the app (`apps/zsdr-web/CMakeLists.txt`): an 8 byte shift of code after the PIE function cut the overload rate from about 45 to 25 MB/s on a raw TCP sink, a code-layout effect (M).
4. The diag16 ring shrunk to 64 KB to free SRAM, with the ring metadata in internal RAM.
5. Staging (`ZSDR_WEB_STAGING`, `ZSDR_WEB_STAGING_CELLS`): the data cells live in uncached internal RAM, so the packer pays no PSRAM write-back.
6. Spill (`ZSDR_WEB_SPILL`, `ZSDR_WEB_SPILL_SLOTS`): sent but unacknowledged cells move to PSRAM slots, which keeps many bytes in flight.

Measured (M) on the board cb2:

| Check | Result |
|---|---|
| Raw TCP sink, 40 MS/s requested, with spill and 36 cells | 79.9 to 81.4 MB/s, where 81.3 MB/s is gapless (2 bytes per sample), on IPv4 and IPv6 (M) |
| `ws_probe`, 20 MS/s, 30 s runs | 0 gaps, 0 to 3 loss flags (M) |
| Browser page (JS page, before 2026-12-14), 40 MS/s, Vulkan GPU drawing | 40.0 MS/s delivered, 0.07 to 0.09 % loss per message (M) |
| Browser page (JS page, before 2026-12-14), 40 MS/s, software WebGL (SwiftShader) | 38.3 to 38.6 MS/s, 0.75 to 0.79 % loss (M) |

The browser rows are Chromium on bare CDP, 1280x720, 3 rounds of 14 s each; the software WebGL cost is described under the GPU check above. Playwright attached inflates the page loss about 2 to 6 times (1.6 and 4.6 % against 0.72 and 0.8 % with SwiftShader, two Chromium versions) (M), so the loss figures come from bare CDP. The older run on the board cb1, 60 s each, before the steps above (M): 8 and 10 MS/s clean, 16 MS/s clean with 0 to 1 loss flags per 60 s, 20 MS/s 99 % delivered with 54 to 72 loss flags per minute.

Still open: staging is required at 40 MS/s. With `ZSDR_WEB_STAGING` off the image corrupts TCP checksums at that rate and the stream stalls (M). The remaining limit is the CPU: `ws_ring` on CPU 0 was about 96 % busy at 40 MS/s in the profiling build, before spill existed (M). The page's FFT sees the same frames per second at any rate, so its cost does not grow with the rate.

### Acceptance margins

The stream checks (`tests/host/test_zsdr_web_browser.py`, `tests/host/test_zsdr_web_stream.py`, constants in `tests/host/zsdr_web_margins.py`) pass a run when the delivered rate is within `max(rel * requested, abs)` and loss flags and counter gaps (counted separately) each stay within `abs + rel * packets`.

| Check | Mock | Board | Reason |
|---|---|---|---|
| Rate, relative | 5 % | 1 % | Mock and browser measure over 5 s with timer jitter; the board test runs 60 s. |
| Rate, absolute floor | 0 | 10000 S/s | At low rates 1 % is only a few kS/s. |
| Loss flags and gaps, absolute | 0 | 2 | One event per run is a stream startup effect; the second is headroom. |
| Loss flags and gaps, per packet | 0 | 1e-5 | About 2 events per 184k packets, a 60 s run at 2 MS/s. |

The mock is deterministic, so any loss or gap there is a bug. The browser page counts no packets, so only the absolute allowance applies to it. The board test runs with `ZSDR_WEB_URL=http://<board>/ [ZSDR_WEB_SECS=60] pytest -q tests/host/test_zsdr_web_stream.py` at 1.25, 2.0 and 2.5 MS/s; `apps/zsdr-web/tools/ws_probe.py ws://<board>/iq SECS RATE` prints the same numbers and the packet index and time of the first 10 loss flags and gaps.

### Network tuning

`apps/zsdr-web/net_override.conf` and `CMakeLists.txt` hold the settings, each measured by A/B on 2026-12-10:

- `ETH_DWMAC_RX_FAST`, `ETH_DWMAC_TX_FAST` and `ETH_DWMAC_TX_RAMFUNC` put the driver fast paths in internal RAM, and `NET_TCP_WORKER_PRIO=8` raises the TCP worker. With `-O2` they lift 2.0 MS/s requested from about 1.6 to 1.86 to 1.94 delivered. `-O2` alone gave 1.63.
- `-O2` applies to the `subsys__net__ip` and `drivers__ethernet` libraries only. The image stays `-Os`, because a `-O2` image does not fit below the sample ring.
- TX network buffers and the message buffers sit in PSRAM. A larger RX ring (8 or 16 descriptors) and 65535 bytes in flight made it worse, because each extra ACK takes the lock the sender needs.
- `NET_TCP_MAX_SEND_WINDOW_SIZE=24576` and `NET_TCP_INIT_RETRANSMISSION_TIMEOUT=100` set the send limit and the first timeout. Fast retransmit is active, and a shorter timeout did not help.
- The Zephyr fork carries a fix in `subsys/net/ip/tcp.c`: the MSS option check reset the found MSS on every segment with options, so a Linux peer that sent timestamps dropped the MSS to 536 and capped the rate near 1 MS/s.
- The radio thread runs on cpu1 and the network threads on cpu0 (pinning still being committed). It lifted the overload case at 2.5 MS/s requested from about 1.2 to 1.58 delivered.

Open: the host counts many out-of-order segments (7 to 17 %), but the board resent only 69 segments in one run. The reordering is not retransmission and its cause is open (2026-12-10).

### Ring sender

`ZSDR_WEB_RING` (default y, `apps/zsdr-web/src/ring.c`) sends the stream as one WebSocket frame per TCP segment from a ring of slots, through the fast path of the MAC. It decouples sending from the processing of ACKs, so the TCP connection lock no longer serializes the two (the ceiling of the first run above). The ring keeps every segment for retransmission until the peer acknowledges it. With `ZSDR_WEB_RING_ISR_ACK` (default y) the receive hook of the MAC claims the pure, in-sequence ACKs of the ring's connection in the interrupt, feeds them to the sender and keeps them from the stack; `ring israck on|off` switches that at run time. Staging and spill (above) are options of the ring. When the peer's MSS is below 1388, the ring cannot attach (for example, the peer's MAC is unknown) or the ring is off, the stream goes through `websocket_send_msg()` (`src/stream.c`). The ring replaced the earlier plans to patch the copy and checksum in `tcp.c` and to open two parallel WebSockets (2026-12-10 decision); 40 MS/s was reached without them.

## Qt GUI

`web/zsdr-qt` is the GUI of the board: the spectrum, waterfall, axes, bands and controls are a Qt Quick app compiled to WebAssembly. It is the GUI of the board. It reads `/info` and `/iq`, runs the workers and the C core (`zsdr_core.wasm`) of `web/zsdr-core`, and draws and controls on top of them. The hand-written JavaScript page that came first is retired (deleted 2026-12-14); measurements in this page that were taken before that date were taken with it.

Build the page inside its own shell, from the repository root:

```
nix-shell web/zsdr-qt/shell.nix --run 'make -C web/zsdr-qt'
```

The result is `web/zsdr-qt/dist/`. The shell needs Qt 6 for WebAssembly, which nixpkgs does not ship. `web/zsdr-qt/nix/qt-wasm.nix` builds it once from the sources of the nixpkgs Qt (about an hour). nixpkgs is pinned in `web/zsdr-qt/nix/nixpkgs.nix`: with a newer Qt the page may no longer fit the 11.6 MB flash volume, so check its size when you change the pin. The shell imports that file, so the first `nix-shell` runs the build. To keep the result from being garbage collected, pin it with a gcroot:

```
nix-build web/zsdr-qt/nix/qt-wasm.nix -o build-clanker/zsdr-qt/qt-wasm
```

Never nest `nix-shell` calls: start the shell once and run everything in it.

### Layout: plots, panels and the status bar

The plots fill the page, as in gqrx. The controls sit in two panels, **Radio** (board name, frequency with step buttons, step, preset, rate, gain, Start/Stop, Reconnect) and **View** (FFT, window function, row shows, rows/s, dB range and Auto, colors, pause, band marks), in dock areas on the left and right of the plots; the status line is a full-width bar at the bottom. Both panels start in the right area, stacked.

Docking works like in VS Code, without floating panels. Drag a panel by its header onto the other area (or to a position within an area) to move it; the "..." button of the header offers the same without a drag (move to the other side, show the area as tabs or stacked, hide the side). An area shows its panels stacked (each header has a collapse button) or as tabs. An area without a panel takes no width and shows a drop strip while a panel is dragged. The hide button of an area collapses it to a narrow strip with a show button, so the plots can take the full width on a narrow page. The layout is a personal preference: `DockLayout` (`web/zsdr-qt/src/dock_layout.cpp`, unit tests in `tst_dock_layout.cpp`) keeps it, and the page stores its text in `localStorage["zsdr-qt.dock"]` (through `zsdr_dock_save` and `zsdr_dock_load` of `loader.js`, so a browser that refuses the storage only forgets the layout). Text that is not a complete layout restores the default. The layout is not part of the URL hash.

The channel marks over the spectrum sit in fixed lanes, so that overlapping channels never cover each other: the Wi-Fi channels are staggered over lanes 0 to 4, BLE is in lane 5 and 802.15.4 in lane 6. The number of a channel is in the middle of the visible part of its mark.

The test hook `window.zsdr.qt_layout()` lists the boxes of the named items (`plots`, `spectrum`, `waterfall`, `xAxis`, `status`, `dockPanel_radio`, `dockHeader_radio`, `dockMenu_radio`, `dockHide_right`, `dockShow_right`, the controls by their names, ...); the page tests take positions from it.

### The bridge between the page and Qt

`loader.js` is the page script. It starts the rx worker, the DSP worker and the `MessageChannel` between them, loads the Qt module, and hands every worker message to C++ through the embind functions `zsdr_on_ready`, `zsdr_on_rows`, `zsdr_on_stats`, `zsdr_on_info`, `zsdr_on_configured`, `zsdr_on_ctl`, `zsdr_on_open`, `zsdr_on_closed`, `zsdr_on_error`, `zsdr_on_hash_changed`, `zsdr_on_display_hz` and `zsdr_on_visibility` (`src/bridge.cpp`). Messages that arrive before the Qt module is up wait in a queue, in order. C++ answers through `zsdr_command()`, which `loader.js` turns into a message to the workers or a control frame on the socket.

The tests read and drive the page through `window.zsdr`, the object that holds the counters and hooks of the page, with the Qt state added:

- Counters and results: `stats`, `info`, `rows`, `last_mean`, `last_max`, `row_listeners`, `load` (lateness, frame and draw times per thread), `gpu`, `rx_discarded_messages`.
- Qt state, set from C++: `qt_status`, `qt_status_fields`, `qt_freq_mhz`, `qt_rate`, `qt_fft_size`, `qt_rows_per_s`, `qt_rates`, `qt_gains`, `qt_perf_warning`, `qt_rows`, `qt_drawn_rows` and more.
- Actions that stand in for clicks, since the Qt page has no DOM controls: `configure({ freq_mhz, rate, gain, fft_size, window, rows_per_s })`, `set_freq_mhz`, `set_db`, `auto_db`, `set_view`, `set_paused`, `set_colormap`, `set_reduction`, `set_band`, `reconnect`.
- Fault injection: `set_analysis_delay_ms`, `stall_worker_ms`, `set_rx_limit_bytes`, and
  `qt_worker_message(message)`, which handles a message as if a worker had posted it, for example `{type: 'open'}`
  or `{type: 'stats', stats}`. It is the loader's own handler: `{type: 'ready'}` also starts a connect, and
  `{type: 'closed'}` also fires the pending reload of a lost WebGL context.

### Lost WebGL context

If the browser takes the WebGL context away (a GPU reset, a long time in the background), Qt's scene graph does not rebuild its resources. The loader cancels the lost event and, when the context is restored, closes the board connection and reloads the page. The settings in the hash survive; the zoom and pan, the pause, the max-hold and the waterfall history do not.

### One thread only

The Qt page runs single-threaded, and so does its Qt build. The board serves its page over plain `http://<ip>`, which is not a secure context. Browsers expose `SharedArrayBuffer` only to secure, cross-origin isolated contexts, so there are no wasm threads. Qt's own work (QML, scene graph) shares the main thread of the page. The rx and DSP workers are ordinary Web Workers and need no `SharedArrayBuffer`.

### Download size

The board serves `.gz` copies. The dist is about 7.4 MB gzipped (`zsdr_qt.wasm` is most of it), against a budget of 10 MB. `test_dist_gzip_size` in `tests/host/test_zsdr_qt_page.py` compresses each file with `gzip -9` and fails above 10 MB.

### Loading screen

The wasm is 20.8 MB, so the page shows a loading screen (`#loading`, `www/loading_screen.js`) from the first paint: the step, a progress bar and a log of about eight lines with the seconds since the page start. The steps are `Loading the page`, `Starting the board app` (only next to an app list, see below), `Downloading the app` (the bar fills, with its percentage), `Compiling` and `Starting`; the bar is animated in every step but the download. The log tells the renderer, the download (size and seconds), the compile, the start of the app, the board (name, image version, protocol), the DSP worker, and the `/info` retries and worker errors in red. The screen goes away once Qt is up, has received the queued messages and has drawn a frame; it does not wait for the board, the Qt status bar reports the connection. When the start fails the screen stays, the bar goes, and the error is in the log next to `#status-message`. A failure is final: the download is aborted and no step or download line follows it. A script of the page that does not load (the `onerror` of its tag in `index.html`, also for a module that `loader.js` imports) ends the same way with `Cannot start: <file> did not load`. A download that ends before `QT_WASM_BYTES` logs `download incomplete` with both sizes in red; the total is only a display value, so the start goes on and the compile decides.

`loader.js` downloads `zsdr_qt.wasm` itself and counts the bytes in a stream that goes to `WebAssembly.compileStreaming`, so compiling runs during the download. The total comes from `qt_size.js`, which the Makefile writes next to the other files (`QT_WASM_BYTES`). `Content-Length` would be wrong: the board sends the `.gz` copy, so it is the packed size, while the page counts unpacked bytes. The bar stops at 99 % until the download ends, so a wrong total never shows more than 100 %. `window.zsdr.loading` (`step`, `percent`, `visible`) is the hook of the tests. On a board with an app list (the multiapp web build) the order is: probe `/apps`, start the app and wait until it runs (`app_list.js`), read `/info`, and only then download the wasm; the workers connect when the download is through. The board's HTTP server answers one request at a time, and the 7.4 MB `zsdr_qt.wasm.gz` takes 6.3 to 7.2 s (S31 CoreBoard): a `GET /apps` made next to the download waited that long, ran into the old 3 s limit and ended the start with `Cannot start: signal timed out`. A refused start therefore costs no download. The limits of the page's requests are 15 s, and a timed-out `GET /apps` or start request in the start is asked again (a start that timed out may have been accepted: the state decides). A second client that downloads the wasm meanwhile only delays the answers; the mock's `--slow-file zsdr_qt.wasm --slow-s 5` plays that. The list page and the vrt_49_2 page keep 3 s and 8 s: while a client downloads they show `Cannot reach the board. It may be busy or restarting. This page keeps trying.` and recover with the next poll.

### Performance warning

The page does not choose the FFT size or Rows/s: the user does, and the page keeps both. It warns only when this browser cannot keep up with them: when the rows that arrive, the rows drawn or the frames drawn fall below 85 % of what the settings ask for. The warning names what falls short and clears itself at 95 %. `src/perf_warning.h` has the rules; `window.zsdr.qt_perf_warning` holds the text.

### Install and test

Install the dist (`install_www.py` and `board_proxy.py` take it by default; `--www` is shown for clarity), and serve it from the host against a real board:

```
python3 apps/zsdr-web/tools/install_www.py --standalone --www web/zsdr-qt/dist /tmp/stage
python3 apps/zsdr-web/tools/board_proxy.py 192.168.178.151 --port 8082 --www web/zsdr-qt/dist
```

Run the Qt tests inside the zsdr-qt shell:

```
nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host -k "zsdr_qt or zsdr_web_browser"'
```

## See also

- [Rate measurements](rate-measurements.md): the bench log behind the sample rates and transports.
- [Code placement](code-placement.md): why the buffers sit in PSRAM and the hot paths in internal RAM.
- [Testing](testing.md): the five test tiers.

<!-- nav-start -->
Previous: [Code placement](code-placement.md) · Up: [Reference](index.md) · Next: [Direct link without a router](direct-link.md)
<!-- nav-end -->
