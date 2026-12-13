.. SPDX-License-Identifier: GPL-3.0-or-later

.. _zsdr_flrc:

####
flrc
####

.. nav-start

Previous: `lora internals <../../doc/apps/lora-internals.md>`__ · Up: `Apps <../../doc/apps/index.md>`__ · Next: `flrc internals <../../doc/apps/flrc-internals.md>`__

.. nav-end

FLRC and GFSK packets of the SX1280, from a shell. An ESP32-S3 decodes and sends them in software.
The measured framing is in `flrc internals <../../doc/apps/flrc-internals.md>`__.

Overview
********

- The T3-S3 has the SX1280 and can also record. The SX1280 sends and receives FLRC, GFSK and BLE.
- A XIAO ESP32S3 or an ESP32-S3-DevKitC has no SX1280. It is a receiver of the bench.
- The DevKitC is also a soft transmitter and receiver, with the shell commands ``tx`` and ``rx``.
  Both take FLRC at coding rates 1, 3/4 and 1/2 and the SX1280 GFSK packet mode.
- Nothing transmits unless a shell command says so. The S3 sends at its weakest gain step.
- The SX1280 power is ``CONFIG_APP_SX_POWER_DBM``, default -18 dBm. No shell argument sets it.
- The T3-S3 overlay clamps the power to -18 dBm. The board's own limit is 3 dBm.
- Crystal calibration, USB shell and DFU come from ``lib/app_common``, as in the lora app.
- The driver is ``drivers/lora/sx128x`` with the API in ``include/zsdr/sx128x_modes.h``.
- The soft framers are ``lib/flrc`` on the modem of ``lib/gfsk``, see
  `GFSK and Bluetooth LE <../../doc/modem/gfsk.md>`__.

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
     - soft receiver and transmitter

The SX1280 code is built only where the board has the ``lora0`` alias.

Build and flash
***************

.. code-block:: console

   west build --sysbuild -b t3_s3_sx1280pa/esp32s3/procpu zsdr/apps/flrc
   west flash                    # first install; later: west dfu -s <usb serial>

The shell is a CDC-ACM port on the USB OTG port, named ``zsdr FLRC``. The app is sysbuild only
(MCUboot): flash the signed image ``zephyr.signed.bin``, the unsigned ``zephyr.bin`` leaves the old
image running. A new image is a test image until the shell has run ``mcuboot confirm``; without it
the next reset boots the old image. A DevKitC receiver build adds ``-DEXTRA_CONF_FILE=rx.conf``.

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
   * - ``sflrc sx rxn <n> <idle_ms> <len> [first_ms]``
     - receive up to ``n`` frames, print ``SXRXN``: counting frames and false syncs (``noise``)
   * - ``sflrc rx start flrc <kb/s> <bt|auto> [opt]``
     - start the live receiver on the S3 (``CONFIG_APP_RX``) for FLRC; ``cr=1|3/4|1/2`` selects
       the coding rate
   * - ``sflrc rx start gfsk <kb/s> <h> <bt|auto> [white] [opt]``
     - the same for the SX1280 GFSK packet signal
   * - ``sflrc rx stop|stats|frames|last|trace``
     - stop it; counters; the queued frames, one line each; the newest payload; the event trace
   * - ``sflrc rx fec``
     - Viterbi self test: vector kernel against its C twin, cycles of one 117 byte frame decode
   * - ``sflrc rx gate on|off|show|class|servo``
     - the signal level gate before the decoder, see Receiver options
   * - ``sflrc rx prof``
     - cycles per receiver stage (``prof.conf`` build)
   * - ``sflrc tx cfg flrc <kb/s> <bt> [opt]``
     - S3 transmitter signal (``CONFIG_APP_FLRC_TX``, DevKitC); takes ``cr=``; refuses
       GFSK 2 Mb/s and long frames
   * - ``sflrc tx cfg gfsk <kb/s> <h> <bt> [white] [opt]``
     - as ``tx cfg flrc``, for the SX1280 GFSK packet signal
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
     - one raw snapshot, 256 to 16380 samples, at 16, 40 or 80 MS/s
   * - ``sflrc cal show|run|set|clear``
     - crystal correction in ppb; ``cal run <n> <timeout_s>`` measures ``n`` (3 to 64) frames

The SX1280 commands print ``not configured`` until ``sx cfg`` has run. ``cap`` uses
``zsdr_rx_capture_iq``. With ``dump`` it prints the samples as hex words, Q then I, 16 bit each.
``cal run`` needs the live receiver (``rx start``) and stops it when done: restart it.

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
- The keys ``sync``, ``len`` and ``tol`` work as in FLRC. ``pre`` is 4 to 32 bits, any number.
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
   cap: samples=16380 rate=16000000 centre_khz=2475000 gain=8 first_ns=... peak=311 of 511 ...

Configuration
*************

The Kconfig options are ``APP_SX_POWER_DBM`` and ``APP_SX_FREQ_MHZ``. Also ``APP_RX_FREQ_MHZ``,
``APP_RX_GAIN`` and ``APP_CAP_KB``. Per board settings are in ``boards/``. ``rx.conf``
(``-DEXTRA_CONF_FILE=rx.conf``) builds the DevKitC as a receiver only: no transmitter, no DAC ring,
about 12 KB more DRAM for the receiver. ``prof.conf`` adds the per-stage cycle profile.

Receiver options
****************

``rx start`` takes options after the signal:

- ``sync=<hex>``, ``nosync`` and ``tol=<bit errors>``.
- The keys crc, hdr and len are those of ``sx cfg``.
- ``fs=2|4`` is the capture rate in MS/s, ``inv=0|1`` swaps the I/Q order.
- ``trig=<dB>`` is the burst trigger, ``pre=<bits>`` the AGC preamble.

The gate keeps the decoder off noise. It opens at 6 dB over a slow noise floor and closes at 3 dB,
with a hang of 200 us and a pre-roll of the preamble. The burst goes through a 256 KiB PSRAM FIFO.
The stage (8 ms at 2 MS/s, 4 ms at 4 MS/s) is not lapped. ``rx gate class`` drops bursts of the
wrong length or a non-constant envelope, and by default only logs. ``rx gate servo`` moves the open
threshold with the reject rate, and is off by default.

Host tools
**********

``tools/flrc_cap.py`` drives the shells of both boards over their CDC-ACM ports. It needs
``pyserial`` and ``numpy`` (nix shell). Ports: ``--tx-port``, ``--rx-port``, ``--switch-port``.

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
     - the reverse: the S3 sends, the SX1280 receives

``per`` and ``txper`` take ``--mode flrc|gfsk --rate --bt --h --white --cr 1/1|3/4|1/2 --hdr --len
--n --gap --csv``. ``--matrix`` runs FLRC six rates by BT, header and 6, 64 and 117 bytes. For GFSK
it runs 250 kb/s, 1 and 2 Mb/s by h and whitening. ``per`` also takes ``--fs --inv --rx-bt
--rx-opts``.
``tools/flrc_ref.py`` is the host reference of the framing, and the unit tests are made from it.

Results
*******

Measured on air (M), 100 frames per cell, frames received, CRC errors 0 in every cell. Where the
SX1280 sends, it sends at -18 dBm into a load board. Where the S3 sends, it uses gain step 0. A
range spans the header, BT and length rows of the matrix. Misses never synchronized. Details and the CPU
figures are in `flrc internals <../../doc/apps/flrc-internals.md>`__.

Uncoded, S3 receives from the SX1280, frames ok of 100:

.. csv-table::
   :header: "FLRC kb/s", "260", "325", "520", "650", "1040", "1300"

   "ok", "96-100", "95-100", "92-99", "93-99", "94-99", "94-100"

.. csv-table::
   :header: "GFSK kb/s", "h 1.0", "h 0.5"

   "250", "99-100", "86-92"
   "1000", "98-99", "88-91"
   "2000", "not supported", "not supported"

GFSK at 2 Mb/s needs 8 MS/s, the ring has 2, 4 and 16.

Coded FLRC, S3 receives from the SX1280, payload 6 / 64 / 117 bytes:

.. csv-table::
   :header: "kb/s", "260", "325", "520", "650", "1040", "1300"

   "CR 1/2", "100/100/99", "96/96/97", "95/96/87", "95/94/92", "95/96/92", "95/90/97"
   "CR 3/4", "98/99/99", "97/99/98", "94/91/93", "99/96/94", "97/92/95", "98/91/95"

Coded FLRC, S3 to SX1280: all 36 cells (CR 1/2 and 3/4, six rates, 6, 64, 117 bytes) 100 of 100.

The S3 transmitter ran 86 uncoded rows of 50 frames (4 GFSK 2 Mb/s rows refused), 4249 of 4300
arrived, about -43 dBm received. Some FLRC rows lost one to three frames. They were SX1280 false
syncs on noise, which ``rxn`` now counts as a separate ``noise`` class. The S3 frames were
bit-exact (148 of 148 at 1.3 Mb/s, M).

CPU (M): ``sflrc rx fec`` decodes one 117 byte frame in 267k cycles at CR 1/2 and 239k at CR 3/4.
Plain C needed 1.17M. Demodulation costs about 400 cycles per sample in a burst and 80 to 140 in
idle. A burst does not keep up with the stream. Gate and FIFO carry the difference.

Limitations
***********

- The matrices were run at one power and one distance (-18 dBm, a load board). No sensitivity curve.
- GFSK at 2 Mb/s is not supported, neither received nor sent.
- GFSK h 0.5 receives 86 to 92 percent: the one-symbol detector loses the ISI of BT 0.5.
- The coded CRC bit at the first CRC pair that reads 0 for a CRC MSB of 1 is unexplained, see
  internals. The Viterbi decoder absorbs it.
- BLE is the SX1280's only; ubertooth does not decode its adverts yet.

See also
********

- `flrc internals <../../doc/apps/flrc-internals.md>`__: framing, coding, the transmitter.
- `lora <../lora/README.rst>`__: the LoRa app this one is built like.

.. nav-start

Previous: `lora internals <../../doc/apps/lora-internals.md>`__ · Up: `Apps <../../doc/apps/index.md>`__ · Next: `flrc internals <../../doc/apps/flrc-internals.md>`__

.. nav-end
