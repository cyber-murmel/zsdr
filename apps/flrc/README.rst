.. SPDX-License-Identifier: GPL-3.0-or-later

.. _zsdr_flrc:

####
flrc
####

.. nav-start

Previous: `lora internals <../../doc/apps/lora-internals.md>`__ · Up: `Apps <../../doc/apps/index.md>`__ · Next: `flrc internals <../../doc/apps/flrc-internals.md>`__

.. nav-end

FLRC and GFSK packets of the SX1280, from a shell, with an ESP32-S3 as a soft receiver and transmitter.
The S3 decodes and sends the SX1280's FLRC and GFSK frames in software. Read Overview first. The
measured framing is in `flrc internals <../../doc/apps/flrc-internals.md>`__.

Overview
********

- The T3-S3 has the SX1280 and can also record. The SX1280 sends and receives FLRC, GFSK and BLE.
- A XIAO ESP32S3 or an ESP32-S3-DevKitC has no SX1280. It is a receiver of the bench.
- The DevKitC is also a soft transmitter and a soft receiver, with the shell commands ``tx`` and ``rx``.
  Both take FLRC at coding rate 1 and the SX1280 GFSK packet mode.
- Nothing transmits unless a shell command says so. The S3 sends at its weakest gain step.
- The SX1280 power is fixed by ``CONFIG_APP_SX_POWER_DBM``, default -18 dBm. No shell argument sets it.
- The T3-S3 overlay clamps the power to -18 dBm. The board's own limit is 3 dBm.
- Crystal calibration, USB shell and DFU come from ``lib/app_common``, as in the lora app.
- The driver is ``drivers/lora/sx128x`` with the API in ``include/zsdr/sx128x_modes.h``.
- The soft framers are ``lib/flrc`` on the modem of ``lib/gfsk``, see `GFSK and Bluetooth LE <../../doc/modem/gfsk.md>`__.

Hardware
********

.. list-table::
   :header-rows: 1

   * - Board
     - Target
     - Role
   * - LILYGO T3-S3 SX1280 PA
     - ``t3_s3_sx1280pa/esp32s3/procpu``
     - SX1280 sender and receiver; also records
   * - Seeed XIAO ESP32S3
     - ``xiao_esp32s3/esp32s3/procpu``
     - receiver of the bench
   * - ESP32-S3-DevKitC N16R8
     - ``esp32s3_devkitc/esp32s3/procpu``
     - receiver

The SX1280 code is built only where the board has the ``lora0`` alias.

Build and flash
***************

.. code-block:: console

   west build --sysbuild -b t3_s3_sx1280pa/esp32s3/procpu zsdr/apps/flrc
   west flash                    # first install; later: west dfu -s <usb serial>

The shell is a CDC-ACM port on the USB OTG port, named ``zsdr FLRC``.

Shell
*****

.. list-table::
   :header-rows: 1

   * - Command
     - Effect
   * - ``sflrc sx cfg <mode> [key=val ...]``
     - mode ``flrc``, ``gfsk`` or ``ble``; defaults, then the keys, then program the chip
   * - ``sflrc sx show``
     - mode, packet type, settings, CRC and header error counters
   * - ``sflrc sx send <hex>``
     - one frame, up to 120 bytes
   * - ``sflrc sx send len=<n>``
     - one frame of ``n`` bytes, a counting fill
   * - ``sflrc sx sendn <n> <len> <interval_ms>``
     - up to 1000 frames: a big endian count, then 2, 3, 4, ...
   * - ``sflrc sx rx <timeout_ms>``
     - receive one frame, print rssi, sync slot and error flags
   * - ``sflrc sx rxn <n> <idle_ms> <len>``
     - receive up to ``n`` frames, print ``SXRXN`` with the frames that hold the counting payload
   * - ``sflrc rx start flrc <kb/s> <bt|auto> [opt]``
     - start the live receiver on the S3 (``CONFIG_APP_RX``) for FLRC at coding rate 1
   * - ``sflrc rx start gfsk <kb/s> <h> <bt|auto> [white] [opt]``
     - the same for the SX1280 GFSK packet signal
   * - ``sflrc rx stop|stats|frames|trace``
     - stop it; counters; the queued frames, one line each; the event trace
   * - ``sflrc rx prof``
     - cycles per receiver stage (``prof.conf`` build)
   * - ``sflrc tx cfg gfsk <kb/s> <h> <bt> [white] [opt]``
     - as ``tx cfg flrc``, for the SX1280 GFSK packet signal
   * - ``sflrc tx cfg flrc <kb/s> <bt> [opt]``
     - S3 transmitter signal (``CONFIG_APP_FLRC_TX``, DevKitC); refuses GFSK 2 Mb/s and long frames
   * - ``sflrc tx show|bench|dac``
     - settings, renderer cycle count, DAC statistics
   * - ``sflrc tx opt <gain> <cfo_hz> <amp>``
     - S3 TX gain (capped), frequency offset and amplitude 1 to 511, after ``tx cfg``
   * - ``sflrc tx send <hex|len=n>``
     - one frame
   * - ``sflrc tx sendn <n> <gap_ms> [len]``
     - ``n`` counting frames (big endian count, then byte k = k), prints ``TXN``
   * - ``sflrc tune <MHz> [gain|auto]``
     - S3 receiver center, 2400 to 2500 MHz, and gain; the LO sits 4 MHz below
   * - ``sflrc level``
     - mean and peak power in dBFS, maximum ``|I|`` and ``|Q|``, clipping
   * - ``sflrc cap <n_samples> <16|40|80> [dump]``
     - one raw burst, 256 to 16380 samples, at 16, 40 or 80 MS/s
   * - ``sflrc cal show|set|clear``
     - crystal correction in ppb, from ``lib/app_common``

The SX1280 commands print ``not configured`` until ``sx cfg`` has run. ``cap`` uses
``zsdr_rx_capture_iq``. With ``dump`` it prints the samples as hex words, Q then I, 16 bit each.
``cal run`` needs a live receiver and is not built.

Mode keys
*********

Keys of every mode:

- ``freq`` is the SX1280 channel in MHz, 2400 to 2500, default ``CONFIG_APP_SX_FREQ_MHZ``.
- ``bt`` is off, 0.5 or 1.0.
- ``hdr`` is fixed or var, except for BLE.

Keys of ``flrc``:

- ``rate`` is 1300, 1040, 650, 520, 325 or 260 kb/s. The bandwidth follows.
- ``cr`` is 1/2, 3/4 or 1/1.
- ``pre`` is the AGC preamble in bits, 8 to 32, a multiple of 4.
- ``sync`` is a 32 bit hex word, of which 31 bits are configurable. ``nosync`` turns it off.
- ``tol`` is the sync tolerance, 0 to 15.
- ``crc`` is the raw code of the CRC field, 0 to 3. The datasheet reads it two ways, so the
  byte counts are measured.
- ``len`` is the payload length.

Keys of ``gfsk``:

- ``rate`` is ``<kb/s>_<bandwidth kHz>``, as in ``1000_1200``.
- ``mi`` is the modulation index: 0.35, then 0.5 to 4.0 in steps of 0.25.
- The keys ``pre``, ``sync`` and ``len`` work as in FLRC. So does ``tol``.
- The GFSK sync word is 1 to 5 hex bytes.
- ``crc`` is 0 to 2 bytes. ``wh`` is whitening, 0 or 1.

Keys of ``ble``:

- ``rate`` and ``mi`` as for ``gfsk``.
- ``state`` is 31, 37, 255 or test: the longest payload.
- ``crc`` and ``wh`` are 0 or 1.
- ``aa`` is the access address and ``init`` the CRC start value, both hex.

Examples:

.. code-block:: console

   sflrc sx cfg flrc rate=1300 cr=1/2 bt=0.5 freq=2440 len=32
   sflrc sx send len=32
   sflrc sx cfg gfsk rate=1000_1200 mi=0.5 sync=2dd4 crc=2 hdr=var
   sflrc sx cfg ble state=255 freq=2402
   sflrc sx sendn 100 40 10

A BLE frame carries its own 2 byte header. ``sendn`` and ``send len=`` put ``len - 2`` in byte 1.
A hex payload must do so itself, or the driver returns ``-EINVAL``. The chip's data buffer holds 256
bytes, so a frame is at most 256 bytes.

Output
******

.. code-block:: text

   SXRX len=32 rssi=-52 slot=1 sync_err=0 crc_err=0 len_err=0 trunc=0 abort=0 hdr=1 data=<hex>
   SXRX timeout
   SXRX header_error
   cap: samples=16380 rate=16000000 centre_khz=2475000 gain=8 first_ns=... peak=311 of 511 mean_dbfs=-24.3 crc=0x...

A frame with a bad CRC is printed like any other, with ``crc_err=1``.

Configuration
*************

The Kconfig options are ``APP_SX_POWER_DBM`` and ``APP_SX_FREQ_MHZ``. Also ``APP_RX_FREQ_MHZ``,
``APP_RX_GAIN`` and ``APP_CAP_KB``. Per board settings are in ``boards/``. ``rx.conf`` (``-DEXTRA_CONF_FILE=rx.conf``)
builds the DevKitC as a receiver only: no transmitter, no DAC ring, about 12 KB more DRAM for the receiver's
hot code and state. ``prof.conf`` adds the per-stage cycle profile (``sflrc rx prof``).

Host tools
**********

``tools/flrc_cap.py`` drives the shells of both boards over their CDC-ACM ports. It needs ``pyserial``
and ``numpy``, which the nix shell has.

.. list-table::
   :header-rows: 1

   * - Subcommand
     - Does
   * - ``cap``
     - the SX1280 sends, the S3 records 16 MS/s, optional decode
   * - ``decode``, ``bits``
     - decode a recording, or print the slicer bits before the MSK decoding
   * - ``toa``, ``pack``
     - burst duration matrix; trim a capture to the compact form the host tests store
   * - ``per``
     - packet error rate of the live receiver: SX1280 sends, the S3 receives
   * - ``txper``
     - the reverse: the S3 sends, the SX1280 receives; ``--matrix`` runs rates, BT and lengths

``tools/flrc_ref.py`` is the host reference of the framing, and the unit tests are made from it.

Results
*******

The transmitter results are measured on air, with the DevKitC sending to the T3-S3's SX1280 at
-18 dBm and about -43 dBm received, 50 frames a row. Details are in
`flrc internals <../../doc/apps/flrc-internals.md>`__.

- First run, 650 kb/s, BT 0.5, 64 bytes: 50 of 50 frames, no CRC error (M).
- A matrix of 86 rows over rate, BT, header and length: 4249 of 4300 frames arrived (M).
- Every GFSK row is clean (M). Four GFSK rows at 2 Mb/s are refused, the stream is 5 MS/s.
- The FLRC rows lose one to three frames. They are false syncs of the SX1280 on noise, not S3 frames:
  the real frames are bit-exact (148 of 148 at 1.3 Mb/s, BT 0.5, M).

In progress: the live receiver's CPU load and its packet error rate are being measured, and this page
has no numbers for them yet.

Limitations
***********

- FLRC coding rates 1/2 and 3/4 are not built: the coded layout is not measured.
- GFSK at 2 Mb/s cannot be sent, the transmit stream is 5 MS/s. The receiver does not take 2 Mb/s at h 1.0 from 4 MS/s.
- ``cal run`` is not built.
- The BLE mode is the SX1280's only.

See also
********

- `flrc internals <../../doc/apps/flrc-internals.md>`__: the measured framing, the transmitter and the host reference.
- `lora <../lora/README.rst>`__: the LoRa app this one is built like.
- `Gapless receive <../../doc/samples/rings.md>`__: the ring behind the lora captures.

.. nav-start

Previous: `lora internals <../../doc/apps/lora-internals.md>`__ · Up: `Apps <../../doc/apps/index.md>`__ · Next: `flrc internals <../../doc/apps/flrc-internals.md>`__

.. nav-end
