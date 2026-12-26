Every app for every board it runs on, built with Nix. The loose files are one front runner per
board and chip; the rest is in the board's zip. Flash a front runner from Chrome or Edge with the
[web flasher](https://zsdr.computer-in.love/flasher/), or with esptool:

- `zsdr-<app>-@TAG@-<board>-<chip>.bin`: the board's front runner, one app's whole flash image
  (bootloader or MCUboot, the app, multiapp's FAT volume), written at 0x0:
  `esptool --chip <chip> write-flash 0x0 zsdr-<app>-@TAG@-<board>-<chip>.bin`. A board has one per
  chip (the WHY2025 badge and the ESP32-P4-Function-EV-Board have an ESP32-P4 and an ESP32-C6;
  the MCH2022 badge's RP2040 gets a `-rp2040.uf2` instead). The sections at the end give each board's
  command.
- `zsdr-@TAG@-<board>.zip`: every image built for the board, one directory each: the ELF
  files, the linker's `.map` files, the RAM and ROM reports (`<app>.ram_report.txt`,
  `<app>.rom_report.txt` and their `.json`), the signed images for USB DFU (`west dfu`), the
  FAT volume and llext files of multiapp, and `flash_args`. The MCUboot of an image that has one
  is its `mcuboot.bin`, and its offset is in `flash_args`: write it with
  `esptool --chip <chip> write-flash <offset> mcuboot.bin` to repair a bootloader that no longer
  boots, or to bring a board that was updated over USB DFU (`west dfu` writes the app's slot
  only) to this release's bootloader. It must be the MCUboot of the image on the board: the slot
  layout and the public key are part of it.
- `firmware.json`: the list of front runners, as the web flasher reads it.
- `zsdr-tools-@TAG@-x86_64-linux.tar.gz`: the host tools for a Linux PC without Nix (glibc 2.38
  or newer, as Ubuntu 24.04): the C programs `zsdr_usb`, `vrt_udp`, `vrt_tx`, `udp_tx` and the
  simulators, with libusb linked in, and the Python tools as files in their `apps/<app>/tools` and
  `tests/bench/<app>/tools` layout. Its `README.txt` lists what each needs.
- `zsdr-gateware-@TAG@-mch2022-top.bin` and `-link.bin`: the FPGA bitstreams of the MCH2022
  badge (raw iCE40 bitstreams, not flash images), the DSP chain (micropython) and the
  link (osmosdr-serial). The images of these apps carry them already; the files are for loading
  them by other means.

The boards and their commands are at the end. The rest of these notes is for the Seeed XIAO ESP32S3
(8 MB flash) and an x86_64 Linux PC:

- `zsdr-multiapp-@TAG@-xiao_esp32s3-esp32s3.bin`: multiapp, with MCUboot and every app on its FAT
  volume. It starts `osmosdr` at every boot.
- `@PLUGIN@`: the SoapySDR module for the board's osmosdr app (`driver=zsdr`), built on
  Ubuntu 24.04 for SoapySDR ABI @ABI@ and libusb 1.0. Elsewhere, build it from
  `apps/osmosdr/soapy`.
- `esp32-zsdr-@TAG@.svd`, `esp32s3-zsdr-@TAG@.svd`, `esp32c6-zsdr-@TAG@.svd`: Espressif's SVDs
  with the radio registers this project documents
  ([ESP32 registers](https://zsdr.computer-in.love/dev/registers-esp32.html),
  [ESP32-S3 registers](https://zsdr.computer-in.love/dev/registers-esp32s3.html),
  [ESP32-C6 registers](https://zsdr.computer-in.love/dev/registers-esp32c6.html)),
  for debuggers.
- `esp32c5-zsdr-@TAG@.svd`, `esp32s31-zsdr-@TAG@.svd`: the radio registers alone
  ([ESP32-C5 registers](https://zsdr.computer-in.love/dev/registers-esp32c5.html),
  [ESP32-S31 registers](https://zsdr.computer-in.love/dev/registers-esp32s31.html)), without
  Espressif's.

## Changes in v0.5.0

**ESP32-S31 CoreBoard: the flash layout changed.** Write the whole image at 0x0 once, with the web flasher or esptool. Do not
update a board with an earlier release over USB DFU or MCUmgr: its old bootloader does not know the new layout.
This erases the crystal calibration, so run it again. Details are under the CoreBoard's upgrade notes below.

The CoreBoard's web build is now a network card on USB, so a browser can open it without an Ethernet cable:

- The board's high speed OTG port (the USB-A socket J4) is a USB network (CDC-NCM) next to the Ethernet port. Both work at
  the same time, without a router. The cable must not carry 5 V: see
  [direct link](https://zsdr.computer-in.love/dev/direct-link.html) before you connect it.
- `zsdr-web` receives 20 MS/s over USB with 8 bit I and Q. In a run of one hour 0.011 % of the packets reported lost samples. For
  40 MS/s use the Ethernet port (0.007 % in 30 minutes).
- The page of `zsdr-web` is part of the image. The web build needs no USB stick any more and does not read one.
- `vrt_49_2` in the web build also serves clients over the USB network, up to about 5 MS/s. Use the Ethernet port for higher
  rates.

Fixes:

- `west dfu` no longer crashes the CoreBoard while `osmosdr` runs. The ESP32-P4 boards share the code and get the same fix,
  but it is not tested on them. The crash is in the firmware already on the board: with an older `multiapp`, start
  another app before this one update.
- A board that is still looking for a DHCP server asks at its shortest interval again after its link goes down and
  up. Before, it could wait up to 64 s when the first request after the new link was lost.
- Only for users of v0.5.0-rc1: `vrt_49_2` in its web build for the CoreBoard sent no stream, on Ethernet neither. It
  streams again. The flash layout is the one of v0.5.0-rc1.

Known limits of the CoreBoard's web build:

- `vrt_49_2` loses samples while a browser loads the page from the board: 0.3 to 3 % at 40 MS/s during the load. Load the
  page before you start a stream.
- `vrt_49_2` at 80 MS/s does not always start at once. On one board about one start in five logged an error. Most of these
  streamed after a retry; if no samples arrive, start the stream again.

## Renamed and removed images in this release

Images are named after the app directory they come from. Release images come from `apps/` only;
what is bench apps or a code sample is built from `tests/bench/` or `samples/`.

| Image in the earlier releases | Board | In this release |
| --- | --- | --- |
| `osmosdr_hs`, `-loadlog`, `-selftest` | ESP32-S31 CoreBoard, VIEWE | `osmosdr`, `osmosdr-loadlog`, `osmosdr-selftest` |
| `osmosdr_bridge` | ESP32-P4-Function-EV-Board, WHY2025 badge | `osmosdr` |
| `osmosdr_serial` and `osmosdr_serial-<tail>` | XIAO ESP32C6, ESP32-C5, WHY2025 badge, MCH2022, ESP32-P4-Function-EV-Board | `osmosdr-serial` and `osmosdr-serial-<tail>` |
| `stream` | XIAO ESP32S3, Communicator badge | `vrt_49_2` |
| `coexbench` | XIAO ESP32S3 | removed: its commands are in multiapp's `coex` and `espnow` apps |
| `rfprobe` | XIAO ESP32S3, Communicator badge, XIAO ESP32C6, WHY2025 badge, ESP32-C5, both ESP32-S31 boards | removed: bench app in `tests/bench/` (still a multiapp app); its Python tool stays in the tools tarball under `tests/bench/rfprobe/tools/` |
| `rxbench` | ESP32-S31 CoreBoard | removed: bench app in `tests/bench/`; its sender is `bin/udp_tx` in the tools tarball |
| `ptp_chain` | ESP32-S31 CoreBoard | removed: bench app in `tests/bench/`, no host tool |
| `wpan` | XIAO ESP32C6, WHY2025 badge | removed: bench app in `tests/bench/`; its Python tools stay in the tools tarball under `tests/bench/wpan/tools/` |
| `capture` | XIAO ESP32S3, Communicator badge, XIAO ESP32C6, WHY2025 badge, ESP32-C5, MCH2022, both ESP32-S31 boards | removed: code sample in `samples/` |
| `fpga_demo`, `fpga_demo-radio` | MCH2022 | removed: code sample in `samples/` |

- multiapp's apps are renamed the same way: `osmosdr_hs` is `osmosdr`, `stream` is `vrt_49_2`
  (`multiapp run osmosdr`).
- `west dfu` without `--storage` writes the app slot only, so a board updated that way keeps its old
  FAT volume: it has no `osmosdr.llext` (ESP32-S31) or `vrt_49_2.llext` (ESP32-S3), and the autostart
  of `osmosdr` and `multiapp run osmosdr` fail. Write the new volume with
  `west dfu --storage multiapp_fat.img` (the file is in the board's release zip), or flash the whole
  `multiapp` image. The old `osmosdr_hs.llext` or `stream.llext` stays on the drive until you delete it;
  that is only tidying.
- Release assets: only one front runner per board and chip is a loose file now (the sections at the
  end list them), and the `esp-sdr-mcuboot-*` files are gone: every image's `mcuboot.bin` is in the
  board's zip with its offset in `flash_args`. The zip holds all of the board's images, with their
  `.map` files and RAM and ROM reports. The images that are not front runners (for example
  `osmosdr` on the XIAO ESP32S3, or `vrt_49_2` or plain `multiapp` on the ESP32-S31 CoreBoard) are in the zip only.
- The XIAO ESP32S3's multiapp starts `osmosdr` at every boot now, no longer MicroPython's
  launcher: `multiapp run micropython` starts it.

## Host setup

- On Ubuntu, `apt install gqrx-sdr soapysdr-tools` brings gqrx and SoapySDR.
- Without root, the PC needs udev rules for the board (USB vendor 2fe3):
  [USB IDs and host access](https://zsdr.computer-in.love/apps/build-and-flash.html#usb-ids-and-host-access)
  has them.

## gqrx

1. Flash with the web flasher, or with esptool and the board in download mode (hold BOOT while
   plugging it in, or run `download` on the shell of a running zsdr app,
   `zsdr.shell("download")` in its MicroPython REPL):
   ```
   esptool --chip esp32s3 write-flash 0x0 zsdr-multiapp-@TAG@-xiao_esp32s3-esp32s3.bin
   ```
2. Load the plugin: SoapySDR loads the modules in the directories `SOAPY_SDR_PLUGIN_PATH` names.
   ```
   mkdir -p ~/.local/lib/zsdr && cp @PLUGIN@ ~/.local/lib/zsdr/
   export SOAPY_SDR_PLUGIN_PATH=~/.local/lib/zsdr
   ```
3. multiapp boots into osmosdr (again after every power cycle), and
   `SoapySDRUtil --find=driver=zsdr` lists it. `multiapp run micropython` on its shell starts
   MicroPython's launcher instead.
4. Run `gqrx` from the same shell. In its I/O device configuration: device string
   `driver=zsdr,soapy=1`, input rate 250000 (the most USB full speed carries).

## Other apps

The other apps: `multiapp list` and `multiapp run <name>` on the board's USB shell
([multiapp](https://zsdr.computer-in.love/apps/multiapp.html)).

## ESP32-S31 Function CoreBoard

Flash through the UART bridge's USB-C port (a CP2102N, which esptool and the web flasher reset
into download mode over RTS and DTR; hold BOOT while pressing RST when nothing answers):
`esptool --chip esp32s31 write-flash 0x0 zsdr-multiapp-web-@TAG@-esp32s31_function_coreboard-esp32s31.bin` (the front runner,
the web build of multiapp; the other images are in the zip as `<image>/merged.bin`).
Its apps use the USB-A socket J4 (high speed) or the RJ45 for data.

- `osmosdr` (in the zip only): the board as an osmosdr SDR over USB high speed on the
  USB-A socket J4, receive only, 8 bit I and Q up to 20 MS/s. The SoapySDR module above and
  `zsdr_usb` from the tools tarball work with it unchanged: after flashing it starts as an osmosdr
  device (there is no launcher), `SoapySDRUtil --find=driver=zsdr` lists it, and in gqrx the device
  string is the one above (`driver=zsdr,soapy=1`) with the input rate `20000000` in place of
  250000. J4's VBUS is always driven: use a cable with VBUS cut (a plain A-to-A cable ties the
  board's 5 V to the PC's) and power the board from a USB-C port
  ([osmosdr on the ESP32-S31](https://zsdr.computer-in.love/apps/osmosdr/s31.html)).
- `multiapp-web` (the front runner): multiapp's web build, with `vrt_49_2` (receive only) and `zsdr-web` as apps, started
  from a page in the browser, one at a time. Open `http://zsdr.local/`, which redirects to the board's own name, or
  `http://<address>/` for the list. A board probes for `zsdr.local` and logs the name it claimed; the second board on a
  network becomes `zsdr-2.local`, the third `zsdr-3.local`, and each redirects to its own `zsdr<mac>.local`. The board takes an address by DHCP or IPv6 autoconfiguration, without a router
  it gives itself one ([direct link](https://zsdr.computer-in.love/dev/direct-link.html)),
  and logs it on its UART (the shell is on UART0 in this build). The page of `zsdr-web` is
  in the image, in the flash volume (11.6 MB, gzip files only, `multiapp_fat.img` of the zip, which `merged.bin` includes
  at the volume's offset, 0x460000): nothing to install, and the list links `/zsdr-web/`. The OTG port is the USB network
  of the board (CDC-NCM, it has no USB-A host and no stick). This build has no SSH, no MicroPython and no `osmosdr`, and `vrt_49_2` receives only (8 bit I and Q
  up to 40 MS/s, 4 bit I and Q at 80 MS/s; at 40 and 80 MS/s a loss of up to 0.5 % is accepted): for transmit flash the
  standalone `vrt_49_2` below. It is bench only, like `multiapp` (below).
  The standalone `zsdr-web` image (in the board's zip) comes without the page: put it into the flash volume as
  [zsdr-web](https://zsdr.computer-in.love/dev/zsdr-web.html) says (`install_www.py --standalone`, then MCUmgr).
- `vrt_49_2` (in the zip only, the standalone image): the receive and the transmit side in one image (it replaces `stream_eth` and `txstream_eth` of
  the earlier releases), **one at a time** on one UDP port with one subscriber. Receive: the gapless I/Q, 8 bit I and Q
  up to 40 MS/s, as VITA 49.2 signal data over UDP on the gigabit Ethernet; transmit: 20 or 40 MS/s from the PC to the
  DAC. `vrt_49_2-onecore` (receive only, one core), `vrt_49_2-product` and `vrt_49_2-injector` (plays a tone made
  on the board) are the build variants. The board takes an address by DHCP or IPv6 autoconfiguration and logs it on
  its UART; a host subscribes with a short handshake, there is no authentication, so use it on a LAN
  only ([vrt_49_2](https://github.com/cyber-murmel/zsdr/blob/main/apps/vrt_49_2/README.rst)). Receive with
  `vrt_udp <address> -f <Hz> -r <S/s> -o file.cs8` from the tools tarball, transmit with
  `vrt_tx --to <address> --rate 20 --fmt iq8 --source file:<file>`; the radio stays off unless the run asks for
  `--rf` and `tx arm` on the board's shell allows it. A host that holds the board (receiving or transmitting) makes
  every other one wait: the second gets "busy". With the SoapySDR module above one device has a receive and a
  transmit stream: `SoapySDRUtil --probe="driver=zsdr,vrt=<address>"`, and in gqrx the device
  string `soapy=0,driver=zsdr,vrt=fe80::1234%eth0` (the board's address, link-local with the
  PC's interface). From 20 MS/s on raise `net.core.rmem_max`, or the kernel drops datagrams.
- `rxbench` (UDP to port 4993) and `ptp_chain` (the IEEE 1588 clock offset of two boards on one
  cable) are bench apps, no longer images of the release: build them from `tests/bench/`.
  `udp_tx` for `rxbench` stays in the tools tarball.
- `multiapp` and `multiapp-web` are **bench only**: their MCUboot is built with MCUboot's public development key, not
  the project's own signing key, which stays with the maintainer. Anybody can sign an image that
  this bootloader boots. Plain `multiapp` is in the board's zip only; `multiapp-web` is the CoreBoard's front runner, and the web flasher
  marks it as bench only and shows a warning; the apps it carries are also images of their own. For a board that others can reach, build
  `apps/multiapp` with your own key (`ZSDR_SIGNING_KEY`, see
  [multiapp](https://zsdr.computer-in.love/apps/multiapp.html)).
- Every other image of this board, and of the VIEWE board, boots through MCUboot too and is signed with the
  same public development key, as decided for this release: the web flasher does not mark them. Anybody can
  sign an image that their bootloader boots. A build with another key names it with
  `-DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=<key>` (`ZSDR_SIGNING_KEY` is multiapp's only).
- Upgrading from v0.4.0-rc1: `osmosdr` (then `osmosdr_hs`), on both boards, now uses multiapp's flash layout
  (`lib/app_common/dts/partitions_s31.dtsi`, on the S31 the 16 MB table below), the one MCUboot needs. On the S31, `multiapp`, `osmosdr` and `rfprobe`
  now keep the crystal calibration in the `calibration` partition (0x450000), not in a settings file on the
  `storage_partition`. A calibration made before is not found: run the crystal calibration again after flashing
  (see [crystal calibration](https://github.com/cyber-murmel/zsdr/blob/main/doc/radio/crystal-calibration.md)).
  There is no migration: until 1.0 calibration data is not kept across upgrades.
- v0.4.0-rc1's `esp-sdr-multiapp-v0.4.0-rc1-esp32s31_function_coreboard.bin` wrote multiapp's FAT volume (the llext
  apps) at 0x400000, inside the update slot, and not where the partition was: multiapp did not find its apps.
  This is fixed in this release: the volume is at 0x460000 (below). If you flashed that file, flash this release's `multiapp` image.
  Written at 0x0, this release's `multiapp` image erases the crystal calibration (the `calibration` partition at 0x450000):
  run the crystal calibration again after flashing it.
- The CoreBoard's S31 flash layout moved: two 2 MiB update slots, `storage` at 0x420000, `calibration` at 0x450000 and the FAT
  volume at 0x460000 (to the end of the 16 MB). Flash `merged.bin` at 0x0 once; a crystal calibration made before is lost,
  run it again. The USB network (CDC-NCM) is new on the OTG port of the web build.
  The standalone S31 images (`osmosdr`, `vrt_49_2`, `zsdr-web`, `rfprobe`) use the same table: flash their `merged.bin` at 0x0 once.
  A board with an S31 image of an earlier release must not be updated over DFU or MCUmgr: the new layout does not match
  its old MCUboot. Write `merged.bin` once, then updates work again.
