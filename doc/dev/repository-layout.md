# Repository layout

<!-- nav-start -->
Previous: [Direct link without a router](direct-link.md) · Up: [Reference](index.md) · Next: [Chip notes](chips.md)
<!-- nav-end -->

This page lists what each top-level directory of the repository holds: the libraries, their API headers, the apps, the test tiers and the boards.

## Directories

| Path | What |
|---|---|
| `lib/` | The libraries ([Libraries](#libraries)) |
| `include/` | Their API headers ([API headers](#api-headers)) |
| `apps/` | The apps ([Apps](#apps)) |
| `tests/` | The test tiers ([Tests](#tests)) |
| `boards/` | Boards defined in this repository ([Boards](#boards)) |
| `doc/` | Guides, register pages, the Doxygen and Sphinx build ([Writing the docs](writing.md)) |
| `scripts/` | `west dfu` (`west_commands/`), test runners |
| `zephyr/` | `module.yml` and the `librftest.a` blobs |
| `west.yml` | The workspace pins ([Dependencies](../overview-dependencies.md)) |

## Libraries

- `zsdr` (`CONFIG_ZSDR`): raw I/Q receive and transmit. [The radio](../radio/index.md),
  [Samples in and out](../samples/index.md).
- `ieee802154` (`CONFIG_ZSDR_IEEE802154`): software O-QPSK PHY and Zephyr radio driver.
  [IEEE 802.15.4](../modem/ieee802154.md).
- `zigbee` (`CONFIG_ZIGBEE_ZNP`): Zigbee coordinator stack with MAC, NWK, APS and security behind the
  Z-Stack ZNP protocol, in portable C. [zstack](../../apps/zstack/README.rst).
- `flrc` (`CONFIG_ZSDR_FLRC`): soft FLRC and SX1280 GFSK framers. [FLRC](../apps/flrc.rst).
- `gfsk` (`CONFIG_ZSDR_GFSK`): software GFSK modem. [GFSK](../modem/gfsk.md).
- `lora` (`CONFIG_ZSDR_LORA`): soft LoRa receiver, the PHY core. [LoRa](../apps/lora.rst).
- `dsp` (`CONFIG_ZDSP`): generic int16 DSP of the soft radios. [Burst gating](../modem/burst-gating.md).
- `bluetooth_le`: Bluetooth LE packet code vendored from Ubertooth. [ubertooth](../apps/ubertooth.rst).
- `boot_select` (`CONFIG_ZSDR_BOOT_SELECT`): MCUboot starts the image a flash sector asks for. [Multiapp](../apps/multiapp.rst).
- `app_common`: what the apps share (DFU, watchdog, calibration store). [Apps](../apps/index.md).

## API headers

- `include/zsdr/`: the API. The
  [API reference](https://zsdr.computer-in.love/doxygen/index.html) lists its
  headers by group.
- `include/zigbee/`: the Zigbee stack's headers.

## Apps

Each app is a Zephyr application in `apps/<name>`; `lib/app_common` holds what they share.
[Apps](../apps/index.md) lists them by group with the chips each runs on.

## Tests

`tests/` holds these tiers:

- `unit`: runs on the host.
- `host`: the Python tools, run with pytest.
- `integration`: needs one board.
- `regression`: needs two boards.

The smoke tier is each app's `sample.yaml`.
[Testing](testing.md) has what each tier covers, [CI](testing-ci.md) what runs on a push.

## Boards

Three boards live in `boards/`; the others are Zephyr boards from the fork in `modules/zephyr`
([Dependencies](../overview-dependencies.md)). Each chip's radio is described in [The radio](../radio/index.md).

| Board | Chip | Defined in |
|---|---|---|
| `waveshare/esp32c5_zero` (Waveshare ESP32-C5-Zero) | ESP32-C5 | `boards/` |
| `lilygo/t3_s3_sx1280pa` (LILYGO T3-S3 SX1280 PA) | ESP32-S3 | `boards/` |
| `badgeteam/mch2022_rp2040` (the MCH2022 badge's RP2040, [MCH2022 badge (RP2040 coprocessor)](../../boards/badgeteam/mch2022_rp2040/doc/index.rst)) | RP2040 | `boards/` |
| `hackaday/communicator_badge` (Hackaday Communicator) | ESP32-S3 | Zephyr fork |
| `why2025/why2025_badge` (WHY2025) | ESP32-P4 with an ESP32-C6 | Zephyr fork |
| `badgeteam/mch2022` (the MCH2022 badge's ESP32) | ESP32 | Zephyr fork |
| `espressif/esp32s31_function_coreboard` | ESP32-S31 | Zephyr fork |
| `viewe/ues31s043h800v480c_u` | ESP32-S31 | Zephyr fork |

<!-- nav-start -->
Previous: [Direct link without a router](direct-link.md) · Up: [Reference](index.md) · Next: [Chip notes](chips.md)
<!-- nav-end -->
