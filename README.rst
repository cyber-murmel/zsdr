#####
zsdr
#####

Zephyr Software Defined Radios

.. image:: doc/logo/logo.svg
   :alt: The zsdr (Zephyr Software Defined Radios) logo: the MicroPython snake on a chip, the Zephyr kite and the GNU Radio rings
   :width: 240
   :align: center

ZSDR aims to provide a common code base for developing multi-platform
`software-defined radio <https://en.wikipedia.org/wiki/Software-defined_radio>`__ libraries and apps based on the
`Zephyr RTOS <https://www.zephyrproject.org/learn-about/>`__, as well as supporting tools.

.. term-ok

Prior work
**********

`ESPARGOS esp-sdr <https://github.com/ESPARGOS/esp-sdr>`__ and
`h0m3us3r's eSpDR <https://github.com/h0m3us3r/eSpDR>`__ are the foundational prior work: they made
the original discoveries and developments this project builds on.

Goals
*****

While this project is driven by interest and passion, it still strives to achieve certain **goals** while avoiding **anti-goals**.

Interoperability
================

There already are many established tools and protocols in the SDR community, which ZSDR shall slot into or make use of.

Some examples are:

- Protocols

  - `VITA 49.2 Radio Transport <https://www.vita.com/page-1855484>`__

    - basis for `Digital Intermediate Frequency Interoperability <https://www.vita.com/page-1855484>`__

- Libraries

  - `SoapySDR <https://wiki.gnuradio.org/index.php/Soapy>`__
  - `osmosdr <https://osmocom.org/projects/gr-osmosdr/wiki/GrOsmoSDR>`__

- Software

  - `GNU Radio <https://www.gnuradio.org/>`__

    - `GNU Radio World <https://gnuradioworld.com>`__

Reusability
===========

Zephyr already provides reusable libraries and a build system to target a vast array of platforms.
This project shall adhere to that structure, with platform agnostic code in the apps and library interfaces.
The library implementation optimizes for the targeted platform, to achieve the required performance.

The tools developed for this project also aim to be reusable by others. The `web flasher <https://zsdr.computer-in.love/flasher/>`__
for example can also flash the images of other GitHub repositories that adhere to the
`release format <https://zsdr.computer-in.love/apps/flasher.html#release-format>`__.

Accessibility
=============

This project aims to provide a low barrier of entry for getting into the hobby or profession of software-defined radios.
One might already own a board suitable for running some of the ZSDR apps, or obtain one relatively cheaply, with little to no
extra hardware required.

Developing apps is made easier through `MicroPython <https://zsdr.computer-in.love/apps/micropython.html>`__
and `llext <https://docs.zephyrproject.org/latest/services/llext>`__ in the `multiapp <https://zsdr.computer-in.love/apps/multiapp.html>`__,
which allow deploying code to a board without having to reflash it.

The MicroPython implementation also provides a glue layer, that maps Qt to LVGL, which allows `running GNU Radio Companion flow graphs
directly on the board <https://zsdr.computer-in.love/apps/micropython/grc-blocks.html>`__.

Reproducibility
===============

The images and tools are packaged with the `Nix <https://nixos.org/>`__ build system through `west2nix <https://github.com/adisbladis/west2nix>`__.
This pins the sources to their hashes and provides reproducible builds. The Nix build also runs as a GitHub action and provides the images as release artifacts.

Anti-Goals
==========

- reinventing the wheel
- code that is unmaintainable (for humans)
- a closed-off ecosystem
- abandonware
- "works on my machine"
- exotic hardware

Safety
******

.. warning::

   **This project is neither intended nor qualified for productive use!**

   The main purpose of this project is "Spaß am Gerät".

Operating limits
================

This project views safe operating parameters as suggestions:

- Radios may be driven beyond their design specifications.
- Generated signals may not be compliant with your local regulations.

Spectrum etiquette
==================

Be a good neighbor in the spectrum:

- Don't perform radiative tests.
- For development you can connect two boards through coaxial cable with a 30 to 60 dB
  attenuator.

Tainted boards
==============

The image may **permanently** alter the radios' analog characteristics:

- Boards that ran any image from this project should be regarded as tainted.
- This **disqualifies the board from any future use in certified products**.
- It is recommended to mark any used boards in a visible way.

Getting started
***************

::

   west init -m https://github.com/cyber-murmel/zsdr zsdr-ws
   cd zsdr-ws
   west update
   west blobs fetch hal_espressif
   west blobs fetch zsdr
   west build --pristine --sysbuild --board xiao_esp32s3/esp32s3/procpu zsdr/apps/multiapp
   west flash
   west dfu --storage

This puts multiapp on a XIAO ESP32S3. On its USB shell ``multiapp list`` shows the apps and
``multiapp run <name>`` starts one, for example ``multiapp run osmosdr``
(`multiapp <apps/multiapp/README.rst>`__).

Each app also builds on its own (`Apps <doc/apps/index.md>`__). To skip the build, the
`web flasher <https://zsdr.computer-in.love/flasher/>`__ writes a release image from the browser
(`Web flasher <doc/apps/flasher.md>`__). For gqrx and GNU Radio use the ``osmosdr`` app (`osmosdr <apps/osmosdr/README.rst>`__) and the
SoapySDR module of the same release.

The library
***********

``lib/zsdr`` gives raw I/Q access to the radio. This section sums it up; the guides
(`Documentation`_) teach it part by part.

Chips and rates
===============

Best rate per board, on the chip itself and to or from a host. All values, how they were found
and their sources are in `Sample rates per board <doc/samples/rates.md>`__; the words are in the
`Glossary <doc/glossary.md>`__. Each chip's boards and radio are in `The radio <doc/radio/index.md>`__.
The ESP32-S3-DevKitC has the S3's rates.

======================  =====================================================  ===========================================
Board (chip)            Receive: on chip / to the host                         Transmit: on chip / from the host
======================  =====================================================  ===========================================
XIAO ESP32S3 (S3)       16 MS/s / 500 kS/s (8 bit, USB)                        80 MS/s loop / 400 kS/s (USB)
XIAO ESP32C6 (C6)       80 MS/s burst gating / 250 kS/s (USB)                  250 kS/s paced / 125 kS/s (USB)
ESP32-C5-Zero (C5)      40 MS/s / 250 kS/s (USB)                               80 MS/s loop / 125 kS/s (USB)
S31 CoreBoard (S31)     80 MS/s / 80 MS/s (Ethernet)                           80 MS/s loop / 40 MS/s, marginal (Ethernet)
VIEWE ES31S (S31)       as the CoreBoard where the pads allow / 20 MS/s (USB)  as the CoreBoard, not measured
MCH2022 badge (ESP32)   snapshots only / 449.6 kS/s                            none
WHY2025 badge (P4, C6)  80 MS/s burst gating / 2 MS/s (USB)                    250 kS/s paced / 250 kS/s
======================  =====================================================  ===========================================

Every value is measured (M) except five. The datasheet or vendor states (S) these:
the C6's 250 kS/s to the host and 250 kS/s paced transmit. The same holds for the WHY2025 badge's
250 kS/s paced and from the host. Its 80 MS/s on the chip is the C6's, taken over. The grades are in the `Glossary <doc/glossary.md>`__.

Which frequencies each chip tunes on air:

.. figure:: doc/radio/tuning-range.svg
   :alt: Bar chart of the LO range on air per chip: ESP32-S3 1817 to 2793 MHz, ESP32-C6 1774 to at least 2856 MHz, ESP32-C5 lock range 2140 to 2716 and 4734 to 5900 MHz, ESP32-S31 2200 to about 2900 MHz, ESP32 not measured
   :width: 100%

   Every chip with a known range covers 2.4 GHz; only the ESP32-C5 reaches 5.8 GHz (4734 to 5900 MHz).
   Ranges and sources: `Tuning <doc/radio/tuning.md>`__.

Transmit from the host over Ethernet at 40 MS/s is marginal; 20 MS/s stays within the test margin
(`Sample rates per board <doc/samples/rates.md>`__).

Capabilities
============

- **Tuning:** 100 to 6000 MHz in the API. The PLL locks over a smaller range per chip, and the call
  returns ``-ERANGE`` about 12 MHz inside it on the S3 and at the C6's low end. The ESP32-C5 uses a
  table 10 MHz inside at its low end, the S31 edges are not measured, the ESP32 never returns it. `Tuning <doc/radio/tuning.md>`__
- **Gain:** AGC or a fixed index. `Gain <doc/radio/gain.md>`__
- **Capture:** snapshots of 256 to 16380 samples through the analog low-pass filter, with optional
  CIC decimation. `Snapshots <doc/samples/snapshots.md>`__
- **Gapless receive:** rings that lose no samples; on the S3 also a grid of channels with one capture
  per packet. `Gapless receive <doc/samples/rings.md>`__, `Channelizer <doc/modem/channelizer.md>`__
- **Transmit:** snapshot play, loop transmit and gapless streaming at 40 MS/s / n, with 18 power
  steps. It needs ``CONFIG_ZSDR_TX``, PSRAM and the ``librftest.a`` blob.
  `Transmit <doc/samples/transmit.md>`__
- **Paced transmit:** CPU-paced transmit on the C6, C5 and S31.
  `Paced streams <doc/samples/paced.md>`__

Enabling it
===========

::

   CONFIG_NETWORKING=y
   CONFIG_WIFI=y
   CONFIG_ESP32_WIFI_STA_POWER_SAVE_NONE=y
   CONFIG_ZSDR=y

``zsdr_init()`` takes over the radio the Wi-Fi driver brought up; do not scan, connect or start
an access point while using it.

Some sample paths run without the Wi-Fi driver.
`The sample chain <doc/samples/chain.md#radio-without-the-wi-fi-driver>`__ lists them per chip.
Chip details are in
`The radio <doc/radio/index.md>`__.

Documentation
*************

Published at https://zsdr.computer-in.love.

Start here
==========

- SDR user: `The radio <doc/radio/index.md>`__: Chips, tuning range, gain, filters.
- SDR user: `Sample rates <doc/samples/rates.md>`__: Best rate per board, on chip and to a host.
- SDR user: `Apps <doc/apps/index.md>`__: What each app does and which board runs it.
- SDR user: `Web flasher <doc/apps/flasher.md>`__: Flash an image without building.
- Developer: `Reference <doc/dev/index.md>`__: Chip notes, tests, bench logs, registers.
- Developer: `Writing the docs <doc/dev/writing.md>`__: How the pages are built, and how to build the site.

The guides come in five parts, each building on the one before: `The radio <doc/radio/index.md>`__,
`Samples in and out <doc/samples/index.md>`__, `Modulation and coding <doc/modem/index.md>`__,
`Apps <doc/apps/index.md>`__ and `Reference <doc/dev/index.md>`__.

The `API reference <https://zsdr.computer-in.love/doxygen/index.html>`__ documents
the headers.

Repository layout
*****************

`Repository layout <doc/dev/repository-layout.md>`__ lists what each directory holds: the libraries,
their API headers, the apps, the test tiers and the boards.

Versioning
**********

- ``VERSION`` (Zephyr's format) versions the library and the apps; each app prints it at boot.
- Major for breaking API changes, minor for compatible extensions, patch for fixes.
- A tag ``v<VERSION>`` makes a GitHub release with every image, the host tools and the gateware;
  the web flasher serves the images (`Web flasher <doc/apps/flasher.md>`__).

License
*******

GPL-3.0-or-later, like upstream esp-sdr; images that enable the library are subject to the GPL.

The logo combines the logos of the Zephyr Project, MicroPython and GNU Radio, which belong to
their owners.
