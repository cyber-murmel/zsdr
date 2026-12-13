# Code placement

<!-- nav-start -->
Previous: [DSP library (lib/dsp)](dsp-library.md) · Up: [Reference](index.md) · Next: [Browser SDR (zsdr-web)](zsdr-web.md)
<!-- nav-end -->

Status: in use. The rules and tools below describe the current build.

Where a function runs from and where a buffer lives decides whether a paced loop keeps up on these chips. Read this page to place code or data, or to check a placement.

## Overview

The image says how its code and data are used, and rules per chip, board and
app say where that goes. Code moves by a change of the rules, one at a time, each measured.

This page follows [Chip notes](chips.md), which lists the CPU costs that placement works around.
It explains the memory regions first, then the categories and rules that pick them, then the tools
that check and measure a placement.

```{include} _code-placement/01-why-stacks-regions.md
```

```{include} _code-placement/02-categories-and-rules.md
```

```{include} _code-placement/03-tools-measuring-hot-block.md
```

## Calls from IRAM into the flash

Code in IRAM that calls a function placed in the flash costs an instruction cache miss, in an interrupt too. `scripts/place/isr_calls.py` finds such calls in the linked image across files and through the kernel; the allowlist `tests/host/data/isr_calls_allow.tsv` has the columns root, caller, callee and reason: an entry covers that edge as reached from that root only, and fails when no path from the root reaches it any more. The objdump is the toolchain one (`CMAKE_OBJDUMP`); one that cannot read the image stops the check with exit status 2, and an image without an `.iram0` section is skipped. On Xtensa a call through `l32r` and `callx` is resolved through the literal word in the ELF (tested on a synthetic listing only). The apps listed in `lib/zsdr/place/isr_calls_converted.txt` fail their build on a new one. [Code style](code-style.md) says what it covers and its blind spots (indirect calls).

<!-- nav-start -->
Previous: [DSP library (lib/dsp)](dsp-library.md) · Up: [Reference](index.md) · Next: [Browser SDR (zsdr-web)](zsdr-web.md)
<!-- nav-end -->
