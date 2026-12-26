# The web build of multiapp

<!-- nav-start -->
Previous: [Adding an app](adding-an-app.md) · Up: [multiapp reference](index.md) · Next: [multiapp internals](../multiapp-internals.md)
<!-- nav-end -->

The web build turns the ESP32-S31 CoreBoard into a network host that runs one app at a time, started from a page in the browser. This page shows what it runs, how to build and flash it, and how to use it the first time. It is part of the reference of [multiapp](../../../apps/multiapp/README.rst).

## What it is

It is the release image `multiapp-web`, the front runner of the CoreBoard. The board has an HTTP server on port 80 and runs one of two apps at a time:

- `vrt_49_2`, receive only, as an extension. It gives gapless I/Q over UDP port 4992, as the standalone app does. It reaches 40 MS/s, and 80 MS/s with 4+4 bit items (`CONFIG_APP_VRT_RX80`). A loss of up to 0.5 % is accepted at both rates. Transmit needs the standalone `vrt_49_2` image, which `apps/multiapp/vrt_web.conf` leaves out.
- `zsdr_web`, as an extension: the browser SDR of [zsdr-web](../../dev/zsdr-web.md). Loss flags on up to 0.05 % of the packets are accepted, gaps are not. It does not offer 80 MS/s: in the web build 80 MS/s with 4+4 bit items is `vrt_49_2`'s alone. `/info` lists neither the rate nor the format `4+4`. The section on 80 MS/s below has the rest.

The build has the USB device stack with CDC-NCM only: no CDC-ACM shell, no mass storage and no DFU class, so no `west dfu` over USB. The OTG port is the USB network (CDC-NCM), so the build has no USB stick; the page lives in the flash volume. It has no SSH, no MicroPython and no `osmosdr`. The shell is on UART0. Both CPUs run, and the network and the devices stay on CPU 0.

## 80 MS/s in zsdr_web and the lent bank

- The browser stream delivered only 9 to 14 MS/s at 80 MS/s on the CoreBoard. The start itself works.
- So `CONFIG_ZSDR_WEB_RX80` is off: `apps/multiapp/web.conf` leaves it out.
- With it on, zsdr_web starts 80 MS/s by the same steps as `vrt_49_2`: the edge search, the verify thread and the range of the 4 bits.
- Its radio and verify stacks and the verify scratch are PSRAM objects of the host: `zsdr_web_radio_stack`, `zsdr_web_verify_stack` and `zsdr_web_verify_scratch`.
- So are the thread objects of the threads that call the bursts. They are zsdr_web's `radio_thread` and `helper`. They are also `vrt_49_2`'s `radio_thread` and `vfy_thread`. The macro is `ZSDR_RAM_BUF_DEFINE()`.
- Each burst of the start owns all of TCM group 3, the BANK2 heap with the extensions' data in it. The kernel's lock count was read from there while the engine owned the group.
- That left the global lock held and hung both cores at the first 80 MS/s start.
- The library's caller check, `stack_in_burst_group()`, refuses a caller whose thread object is in the group, as one whose stack is.
- Without `CONFIG_ZSDR_WEB_RX80` the radio thread makes no bursts. Its stack and thread object are plain extension data.

The web build has no `ZSDR_S31_GROUP2`. The snapshots of the start go to TCM group 3, which it lends the extensions as the BANK2 heap.

- It keeps the first `CONFIG_ZSDR_S31_BURST_KEEP` bytes out of the heap for them: 13312, set in `web.conf`.
- The library still refuses capture, loop transmit, the ring and transmit in the lent bank. It allows bursts that end inside the region.
- The longest burst of the start, the edge interval, is 3072 words (12288 B).
- A burst owns all of group 3, with interrupts off and the other core parked. So the calling thread's stack must be outside it: vrt's radio stack is in PSRAM.
- The MAC must stand still: `cfg.hold`, vrt's `rxs_hold()`.

## Build and flash

```console
west build -d build/multiapp-web --sysbuild -b esp32s31_function_coreboard/esp32s31/hpcore zsdr/apps/multiapp -- -DSB_CONFIG_MULTIAPP_WEB=y
west flash -d build/multiapp-web --esp-device /dev/serial/by-id/usb-Silicon_Labs_CP2102N_*
```

To put the page into the flash volume, build it first (`make -C web/zsdr-qt` in `web/zsdr-qt/shell.nix`). Then add this to the `west build` line:

```console
'-Dmultiapp_CONFIG_MULTIAPP_WWW_DIST="/path/to/web/zsdr-qt/dist"'
```

- `multiapp_fat.img` holds the page as `www/zsdr-web/`, gzip only: 7.5 MB of the 11.6 MB volume. `west flash` writes MCUboot and the signed image only, and this build has no DFU class, so `west dfu --storage` has nothing to talk to. Write the volume with esptool at the volume's offset, in `build/multiapp-web/multiapp/`:

  ```console
  esptool --chip esp32s31 --port /dev/serial/by-id/usb-Silicon_Labs_CP2102N_* write-flash 0x460000 build/multiapp-web/multiapp/multiapp_fat.img
  ```

  The release's `merged.bin` holds the volume too (below). Over the network only the page's files go (`install_www.py` and MCUmgr, [First use](#first-use)); the volume itself does not.
- The build fails when the dist lacks `index.html` or `zsdr_core.wasm`, or when the volume is too small.
- Without the setting the volume has no page, and `/zsdr-web/` says so.
- The release gives the page to the web image. Its `merged.bin` holds `multiapp_fat.img` at the volume's offset, which the build reads from the devicetree, so the release file is written at 0 and needs nothing else.
- `nix-build -A webPage` builds the page; `nix-build -A firmware.esp32s31_function_coreboard.multiapp-web` builds the image with it.
- The step is `mkfat.py --www-dist <dist>`, tested in `tests/host/test_mkfat_www.py`.

The build scenario is `sample.zsdr.multiapp.web` (build only), and its release image is `multiapp-web`. It is signed as the plain S31 image is: with `ZSDR_SIGNING_KEY`, or with MCUboot's development key, which makes it bench only.

## First use

1. The release image has the page. For your own build put it into the flash volume: [Build and flash](#build-and-flash). Or upload the files of `install_www.py <stage>` to `/FLASH:/www/zsdr-web/` over MCUmgr.
2. Plug the board into the network, or to the host with a cable on the OTG port (the USB network). The board logs its address on the UART.
3. Open `http://zsdr.local/`, or `http://<address>/` (on a direct cable: [Direct link](../../dev/direct-link.md)). It lists the apps with their state, an Open button and, while an app runs, a Stop button.

While a browser holds the stream of `zsdr_web`, `/apps` reports the app as `in_use`. Stopping it, or starting the other app, is answered with 409 unless `force` is set. The client lets go by closing the page or by a new connection, which replaces it. A frozen client that stopped reading is dropped after 10 s with data waiting ([details](../../dev/zsdr-web.md#control)).

The page belongs in `www/zsdr-web/` of the flash volume (`/FLASH:/www/zsdr-web/`). There is no stick in this build.

## URLs

| Path | What |
|---|---|
| `/` | the list of apps, built into the image |
| `/apps`, `/apps/run`, `/apps/stop` | the apps and their state as JSON; start and stop by POST with the header `X-Zsdr-Request: 1` |
| `/vrt_49_2/` | the page of the receive extension: its state and the command for the host's receiver |
| `/zsdr-web/` | the browser SDR from the flash volume; a board without the page answers that it is not there |

## Watchdog

The web build resets itself when it stops being served or when a switch hangs. The option is `CONFIG_MULTIAPP_WEB_WATCHDOG`. It is on in this image only: the standalone apps and the other multiapp images do not have it. It uses Zephyr's task watchdog with the chip's hardware watchdog behind it. Each of three channels resets the board when it is not fed in time:

| Channel | Fed by | Timeout | Hang it catches |
|---|---|---|---|
| `cpu0` | a thread one step above the lowest priority, pinned to CPU 0, every second | 10 s | a thread that spins on CPU 0 and starves the network threads there |
| `http` | progress of the HTTP server, else a probe on CPU 0 that asks for `/` every 5 s (15 s to answer) | 180 s | the HTTP server's thread stuck, or CPU 0 starved |
| `worker` | the thread that starts and stops apps, every second when idle and when a job begins | 90 s | a start, stop or switch that hangs, or a reboot that never comes |

The timeouts are `MULTIAPP_WDT_CPU0_MS`, `MULTIAPP_WDT_HTTP_MS` and `MULTIAPP_WDT_WORKER_MS`. They outlast what the board legitimately does. That is a copy of the page, 50 switches, a format of the flash and the streams at 20 and 40 MS/s. A disk command runs in the shell's thread, which has a lower priority than the cpu0 feeder.

The server's progress is every response it sends and every block of a file it streams. The page's wasm is 7.4 MB. A client that reads it at 40 kB/s takes about 185 s, and still feeds the channel with each block. Eight clients that poll `/apps` feed it too. A probe that finds the connection closed at once (all slots are taken) counts as an answer: the server's thread accepted it.

A client that stops reading in the middle of a download blocks the server's thread for a moment. The inactivity timeout of the server, `CONFIG_HTTP_SERVER_CLIENT_INACTIVITY_TIMEOUT=4`, then closes its connection, and the board answers again after about 7 s. If the thread stays stuck for the whole `http` timeout, the board resets. This is on purpose: the server would serve nobody else.

A stop that fails ends in a reboot after `MULTIAPP_STOP_TIMEOUT_MS`. The worker's timeout covers the apps' stop hooks at 35 s, a failed stop twice and the load and start at 30 s. A worker that scheduled a reboot stops feeding. A reboot stuck behind the system work queue then ends in a reset after 90 s. CPU 1 is not watched: it is the radio's and runs flat out.

The hardware watchdog is fed by a timer in the tick interrupt. If the tick is gone, its first stage interrupts after 15 s and the handler reboots the same way, as channel `tick`. A CPU 0 that has interrupts locked gets the hardware reset 15 s later, as a hardware watchdog reset. That reset does not stop the receive ring's DMA first, so the software path is the normal one.

A board with no address (no cable, no lease) is not probed. After the reset no app runs: the board starts as after any reset. A stage load waits at most half of the worker's timeout for the app's sync point, whatever its last argument says.

To see it, read the UART after the reset:

```text
multiapp: reset cause 0x2 software
multiapp: the previous boot ended in a watchdog reset: channel cpu0 not fed for 10000 ms, at uptime 39333 ms
```

`multiapp crash` also reports it as `watchdog reset: thread  cpu 0 uptime 39333 ms`. A test image has a hook that hangs a part on purpose. Build it with `SB_CONFIG_MULTIAPP_WEB_TEST=y`. The hook is the shell command `multiapp wdt_test cpu0|worker|tick` and the request `GET /wdt_test/http`. The tests `test_a_thread_that_spins_on_cpu0_resets_the_board` and the three tests after it in `apps/multiapp/pytest/test_multiapp_web.py` use it.

## Further reading

- **Use it:** [zsdr-web](../../dev/zsdr-web.md): the page in the flash volume, standalone and in this build.
- **Use it:** [multiapp README](../../../apps/multiapp/README.rst): the shell commands and the other boards.
- **Go deeper:** [vrt_49_2](../../../apps/vrt_49_2/README.rst): the receive stream and the standalone image.

<!-- nav-start -->
Previous: [Adding an app](adding-an-app.md) · Up: [multiapp reference](index.md) · Next: [multiapp internals](../multiapp-internals.md)
<!-- nav-end -->
