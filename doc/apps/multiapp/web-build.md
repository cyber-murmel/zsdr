# The web build of multiapp

<!-- nav-start -->
Previous: [Adding an app](adding-an-app.md) · Up: [multiapp reference](index.md) · Next: [multiapp internals](../multiapp-internals.md)
<!-- nav-end -->

The web build turns the ESP32-S31 CoreBoard into a network host that runs one app at a time, started from a page in the browser. This page shows what it runs, how to build and flash it, and how to use it the first time. It is part of the reference of [multiapp](../../../apps/multiapp/README.rst).

## What it is

It is the release image `multiapp-web`, the front runner of the CoreBoard. The board has an HTTP server on port 80 and runs one of two apps at a time:

- `vrt_49_2`, receive only, as an extension. It gives gapless I/Q up to 40 MS/s over UDP port 4992, as the standalone app does. A loss of up to 0.5 % at 40 MS/s is accepted. Transmit and 80 MS/s need the standalone `vrt_49_2` image (`apps/multiapp/vrt_web.conf` leaves them out).
- `zsdr_web`, as an extension: the browser SDR of [zsdr-web](../../dev/zsdr-web.md).

The build leaves out the USB device stack, so there is no shell on CDC-ACM and no `west dfu` over USB: J4 is a USB host for a stick. It has no SSH, no MicroPython and no `osmosdr`. The shell is on UART0. Both CPUs run, and the network and the devices stay on CPU 0.

## Build and flash

```console
west build -d build/multiapp-web --sysbuild -b esp32s31_function_coreboard/esp32s31/hpcore zsdr/apps/multiapp -- -DSB_CONFIG_MULTIAPP_WEB=y
west flash -d build/multiapp-web --esp-device /dev/serial/by-id/usb-Silicon_Labs_CP2102N_*
```

The build scenario is `sample.zsdr.multiapp.web` (build only), and its release image is `multiapp-web`. It is signed as the plain S31 image is: with `ZSDR_SIGNING_KEY`, or with MCUboot's development key, which makes it bench only.

## First use

1. Format a USB stick with FAT and unpack the release's `zsdr-usb-stick-<tag>.zip` in its root. To make the same files from the sources, build `web/zsdr-qt` and run `python3 apps/zsdr-web/tools/install_www.py <stick>/www` ([zsdr-web](../../dev/zsdr-web.md)).
2. Plug the stick into J4 and the board into the network. The board logs its address on the UART.
3. Open `http://<address>/`. It lists the apps with their state, an Open button and, while an app runs, a Stop button.

While a browser holds the stream of `zsdr_web`, `/apps` reports the app as `in_use`. Stopping it, or starting the other app, is answered with 409 unless `force` is set. The client lets go by closing the page or by a new connection, which replaces it. A frozen client that stopped reading is dropped after 10 s with data waiting ([details](../../dev/zsdr-web.md#control)).

The page belongs in `www/zsdr-web/` on the stick. Without a stick the server looks in `/FLASH:/www`.

## URLs

| Path | What |
|---|---|
| `/` | the list of apps, built into the image |
| `/apps`, `/apps/run`, `/apps/stop` | the apps and their state as JSON; start and stop by POST with the header `X-Zsdr-Request: 1` |
| `/vrt_49_2/` | the page of the receive extension: its state and the command for the host's receiver |
| `/zsdr-web/` | the browser SDR from the stick; a board without the page answers that it is not there |

## Further reading

- **Use it:** [zsdr-web](../../dev/zsdr-web.md): the page on the stick, standalone and in this build.
- **Use it:** [multiapp README](../../../apps/multiapp/README.rst): the shell commands and the other boards.
- **Go deeper:** [vrt_49_2](../../../apps/vrt_49_2/README.rst): the receive stream and the standalone image.

<!-- nav-start -->
Previous: [Adding an app](adding-an-app.md) · Up: [multiapp reference](index.md) · Next: [multiapp internals](../multiapp-internals.md)
<!-- nav-end -->
