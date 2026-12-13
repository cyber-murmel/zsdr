# DSP library (lib/dsp)

<!-- nav-start -->
Previous: [Code style for C sources](code-style.md) · Up: [Reference](index.md) · Next: [Code placement](code-placement.md)
<!-- nav-end -->

Status: built; tested on `native_sim` and on the S3, P4 and S31 boards. This page says how the DSP library is built and how to add a module, a backend or a caller. Read it before you touch `lib/dsp` or `include/zdsp`. The chip hazards are on the [chip notes](chips.md); this page says where they bite.

## Purpose

`lib/dsp` (prefix `zdsp_`, headers in `include/zdsp/`) holds the int16 signal kernels that several soft modems share: resampler, front end, copy, power sum, FFT, pack, mixer and the like. Each kernel has a C model, and a chip may add a faster backend that gives the same bits.

The library has no run-time dispatch and no function pointer. CMake picks the backend while it builds, from what the chip offers, and the public name then is that backend's symbol. A build without a backend runs the C model, and so do `native_sim` and the host tools.

## Module layout

A module is the folder `lib/dsp/<mod>/` with these files:

| File | Contents |
|---|---|
| `<mod>.c` | (not `cic`, which is header only.) The C model `zdsp_<fn>_c`, always built, the bit exact reference. It also defines the public name as an alias when no backend is picked. |
| `<mod>_<backend>.S` or `.c` | One backend per capability: `s3pie`, `p4pie`, `s31pie`, `cordic`, `gdma`. The `.c` of a backend holds the placed wrappers and helpers. |
| `<mod>.cmake` | One `zdsp_module()` call: the C sources, the backends in order of preference, `DEPENDS`. |
| `include/zdsp/<mod>.h` | The declarations: the public `zdsp_<fn>` and the model `zdsp_<fn>_c`, with the contract of the arguments (alignment, size multiples, ranges). |

Kconfig has `ZDSP_<MOD>` (a symbol that users select; hidden except `ZDSP_GATE`, and the core is `ZDSP`) and, for a module with a backend, `ZDSP_<MOD>_FORCE_C`. Modules that are plain C (`gate`, `atan2`, `cic`, `design`) have no `FORCE_C`.

## Capabilities and the choice of a backend

`lib/dsp/Kconfig.caps` is the only file of the library that names a chip. It turns the chip into capability symbols: `ZDSP_CAP_PIE_S3`, `ZDSP_CAP_PIE_V2P1` (P4), `ZDSP_CAP_PIE_V2P2` (S31), `ZDSP_CAP_VEC_PARTIAL_CORES` with `ZDSP_CAP_VEC_CORE`, `ZDSP_CAP_CORDIC`, `ZDSP_CAP_GDMA_M2M` with its break-even and alignment, `ZDSP_CAP_RECIP_DIV` and `ZDSP_CAP_CLZ_FLOAT`. Sources, headers and `.cmake` files test these, never `CONFIG_SOC_*`. A new chip that has an existing capability is a few lines there. A new RISC-V PIE capability also needs `lib/dsp/zdsp.cmake` (`zdsp_backend_buildable`, the `-march` in `zdsp_assemble_riscv`, the capability regex in `zdsp_attach`) and the bench's `REQUIRE` chain. This is rule C7 of [Code style](code-style.md#c7-chip-differences).

`zdsp_module()` in `<mod>.cmake` lists backends as `BACKEND <NAME> CAP <symbol> SOURCES ...`. The functions of `lib/dsp/zdsp.cmake` do the rest.

- `zdsp_pick()` takes the first declared backend whose capability is set and whose `ZDSP_<MOD>_FORCE_C` is not, else `C`.
- `zdsp_add(<target> MODULES <mod..> [REQUIRE <mod>:<BACKEND>..])` adds the module and its `DEPENDS` to a target. `REQUIRE` turns a different outcome into a build error. `FORCE_C` beats `REQUIRE` (a warning).
- A RISC-V PIE backend needs Espressif's assembler (`riscv32-esp-elf-as`); the Zephyr SDK's does not know PIE. Without it the build warns and falls back to the C model, and with `REQUIRE` it stops.
- `zdsp_extension_sources()` is for `apps/multiapp` extensions, which compile the sources by hand. By default it returns the C models. With `BACKENDS` it returns the S3 backends the build picks; the backend of another chip is a fatal error there.

Who builds a module: lib/dsp builds the modules that Kconfig selects into the library `zdsp`. An app or a test that calls `zdsp_add(app ...)` claims the module first, which puts it in the app's placement scope (the tables of `pcap` do this). A module goes to one target only; two targets that ask for it by name are an error.

## Names

- `zdsp_<fn>` is the public symbol: the backend's kernel, or an alias of the model (`ZDSP_ALIAS_OF(zdsp_<fn>_c)`) when the build picked `C`.
- `zdsp_<fn>_c` is the model. Callers and tests may call it to compare. The layout test requires one for every function a backend defines.
- `ZDSP_<MOD>_BACKEND_<NAME>` is defined for the module's C sources, so `<mod>.c` can guard its alias with `#if defined(ZDSP_<MOD>_BACKEND_C)`.
- `ZDSP_KERN(fn)` (`include/zdsp/zdsp_asm.h`) is the symbol of the kernel in assembly: `fn`, or `fn_kern` under the policy `ZDSP_VEC_OFF_CORE_FALLBACK_C`, where `fn` is a C wrapper.

## The vector unit

The vector unit (PIE) has registers that no thread context saves. A run of kernel calls is therefore bracketed:

```c
unsigned int key = zdsp_vec_begin();
zdsp_pow_sum(spectrum, bins);
zdsp_vec_end(key);
```

`zdsp_vec_begin()` takes the interrupt lock of its core and enables the unit; `zdsp_vec_end()` gives the key back. Between them nothing else runs on that core, so the run must not block and must be short (bound it: `pfbq` converts int8 to int16 in pieces of at most 2048 pairs, and none of its steps keeps interrupts off for more than 9 us on the P4 at 360 MHz, measured by `test_irq_windows`). The C backend of `core` does nothing.

- The kernels clobber `q0` to `q7`, `QACC`, `XACC`, `SAR` and hardware loop 0, and each sets every piece of state it reads.
- Another user of the unit on the same core must lock the same way. `lib/zsdr/src/zsdr_pfbq.c` does: each of its steps is between begin and end, and its `core` module is `REQUIRE`d (`core:P4PIE`).
- A thread that migrates between two runs is fine; begin enables the unit on the core it runs on.
- `ZDSP_CORE_FORCE_C` takes the unit out of the build. It needs the `FORCE_C` of every module with a kernel, else a kernel runs with the unit off.

### The S31 CPU policy

The S31's unit is on CPU 1 only; CPU 0 raises an illegal instruction. Kconfig `ZDSP_VEC_OFF_CORE` chooses what a call on CPU 0 does, at build time:

- `ASSERT` (default): callers pin their threads to the core (`k_thread_cpu_pin()`), kernels are plain and cost nothing extra, and begin asserts the core. A call from CPU 0 is a bug of the caller.
- `FALLBACK_C`: every vector kernel is a thin C wrapper (`ZDSP_VEC_WRAP` in `<mod>_s31pie.c`) that runs the kernel on CPU 1 and the C model on CPU 0. Both cores may call; it costs a compare per call. `zdsp_vec_usable()` tells which core does what.

In both, begin never runs a vector instruction on CPU 0. The wrapper is a placed out-of-line function; only `zdsp_vec_usable()` is `ALWAYS_INLINE`.

## Placement

Hot kernels and their C wrappers carry `ZSDR_CODE(PACED_SAMPLE, <name>)` (`include/zsdr/zsdr_place.h`), so they stay in IRAM like the kernel. The C models of the six modules are placed the same way (`pack`, `fs4`, `pow`, `rs`, `fe`, `copy`; the run functions, not the init or design helpers), so the S31 `FALLBACK_C` path, `FORCE_C` and a chip without a vector backend run them from IRAM too. A model that no image calls is dropped by the linker and costs nothing; one that is linked costs its size in IRAM (the models of `pow`, `rs`, `fe` and `copy` together: 1072 bytes on the S3 and 1244 on the S31, measured in `tests/bench/zdsp_kern`, the only image that calls them all). Assembly kernels use `ZSDR_ASM_SECTION`; the `.S` files are run through the C preprocessor, so they see the placement macros and the Kconfig values. Helpers in a hot function are `static ALWAYS_INLINE`: rule C6 of [Code style](code-style.md) and [Code placement](code-placement.md).

## Add a module

1. Write `include/zdsp/<mod>.h`: the public function, its `_c` model and the contract. Inline helpers stay in the header and need no object code.
2. Write `lib/dsp/<mod>/<mod>.c` with the model, and `<mod>.cmake` with `zdsp_module(<mod> C <mod>.c)`.
3. Add `config ZDSP_<MOD>` to `lib/dsp/Kconfig` (selects `ZDSP`) and have each user select it. Add `ZDSP_<MOD>_FORCE_C` once a backend exists. Add the module's name to the `foreach` list in `lib/dsp/CMakeLists.txt`.
4. Moving existing code: record its outputs first. Run the callers' old code on edge and random inputs, store the results as CRC-32 values in `tests/unit/zdsp_<mod>/src/golden.h` (with the commit it came from, and "do not edit by hand"), and make the unit test compare the new code against them bit for bit on `native_sim`. Then switch the callers and delete their copies, with no compatibility names. Compare object sizes of the apps before and after.
5. Add the unit test as a ztest suite `zdsp_<mod>` in `tests/unit/zdsp_ops` (a folder `src/<mod>/` with `<mod>.c` and its golden headers, listed in `tests/unit/zdsp_ops/CMakeLists.txt` and in its `zdsp_add(app MODULES ...)`), or, for a module with its own config, as `tests/unit/zdsp_<mod>`.
6. Run `pytest tests/host -k zdsp_layout`.

## Add a backend

1. Pick or add the capability in `Kconfig.caps`. Name the chip only there and in the backend file name. A new RISC-V PIE capability needs the `zdsp.cmake` changes named above.
2. Write `<mod>_<backend>.S` (or `.c`) with `.global ZDSP_KERN(zdsp_<fn>)` and add a `BACKEND` line to `<mod>.cmake`, most preferred first.
3. Keep the contract of the model: the same bits for every input, including `INT16_MIN`, and the same preconditions. If the kernel cannot give the model's bits for some range, change the model or the contract, not the comparison.
4. Add a case to `tests/bench/zdsp_kern/src/main.c` that runs the backend against `_c` over the edge counts around chunk sizes and the extremes, and prints cycles per sample for both. `test_zdsp_layout.py` fails a backend function with no `_c` declaration or no bench call. Wire the bench: `select ZDSP_<MOD>` in `tests/bench/zdsp_kern/Kconfig` (so `ZDSP_<MOD>_FORCE_C` works there), the module in `MODULES` of its `CMakeLists.txt`, and `<mod>:<BACKEND>` in the `REQUIRE` list of the capability's branch. A module that gains a backend on another chip needs that chip's `REQUIRE` entry too.
5. On the S31, add the `ZDSP_VEC_WRAP` wrapper in `<mod>_s31pie.c` so that `FALLBACK_C` works, and run the bench in both policies.
6. Run the bench on each board that has the capability (`tests/bench/zdsp_kern`, scenarios `s3`, `p4`, `s31`, `s31.fallback_c`) and the unit tests on `native_sim`. Put the cycles per sample of the model and the backend, and the board results, in the commit message.

The hazards of a chip are in the [chip notes](chips.md): the P4's hardware loop of count 1 and the loop setup alignment, the S31's CPU 1 only unit, the CORDIC and the GDMA notes. The kernels follow them: no hardware loop of count 1 (straight code instead), setups aligned to 4 bytes, loop bodies of PIE instructions only (no compressed instructions), and no fused multiply load in the resampler loop.

## Add a caller

Select `ZDSP_<MOD>` in the app's Kconfig, include `<zdsp/<mod>.h>`, and call `zdsp_<fn>`, not the `_c` model (except in a test). The PIE modules (`core`, `copy`, `fs4`, `pack`, `pow`, `rs`, `fe`, `fft16`) must run between `zdsp_vec_begin()` and `zdsp_vec_end()`; `polar` and `dmacopy` need neither. An app that needs a module in its own placement scope calls `zdsp_add(app MODULES <mod>)`; `REQUIRE <mod>:<BACKEND>` is optional and per capability, as the bench does it. On the S31 under the default `ASSERT` policy the calling thread must be pinned to CPU 1 (`k_thread_cpu_pin()` on a suspended thread, as the bench does), or the app selects `ZDSP_VEC_OFF_CORE_FALLBACK_C`.

## Modules

Cycles per sample, PIE or other backend, with the C model in parentheses, from the commit messages (the board runs of `tests/bench/zdsp_kern`). "No" means no backend: the C model runs. The figures are those of the commit messages; the chip notes quote the same ones.

| Module | Purpose | S3 | P4 | S31 |
|---|---|---|---|---|
| `core` | `zdsp_vec_begin/end`, smoke kernel | PIE | PIE | PIE (CPU 1) |
| `copy` | plane copy into the mirrored history | 1.33 (17.6) | 1.14 (15.8) | 1.48 (14.6) |
| `fs4` | in place `-fs/4` mixer on two planes | 2.30 (17.0) | 2.31 (18.4) | 2.44 (16.6) |
| `pack` | int16 planes to int8, saturations, widening | 4.25 (17.5) | 3.85 (18.4) | 3.87 (19.1) |
| `pow` | power sum of an int16 spectrum | 0.92 (26.1) | 0.82 (28.1) | 0.81 (28.1) |
| `rs` | resampler multiply-accumulate and output run | run 78.2 (1368), vec 4.95 (32.5) | run 122 (1101), vec 7.5 (33.7) | run 124 (1108), vec 7.1 (31.6) |
| `fe` | front end and halfband decimator | hb 9.06 (181), run 7.10 (99.9) | hb 8.7 (141.7), run 10.2 (108.4) | hb 9.25 (141.7), run 10.1 (112) |
| `fft16` | int16 radix 2 FFT, twiddle table | 16.75 (286) | 13.5 to 18.4 (145 to 272), 8 to 4096 points | no (needs `esp.cmul`, suspect on rev v0.0) |
| `atan2` | bangle (integer angle) atan2, phase step, reciprocal table | no | no | no |
| `cic` | third order CIC core (header only) | no | no | no |
| `design` | Kaiser and sinc functions, filter tap builders | no | no | no |
| `gate` | burst gate, span classifier, gate servo | no | no | no |
| `polar` | approximate phase and magnitude | no | no | CORDIC 224 (243) |
| `dmacopy` | memory to memory copy on a GDMA channel | opt in | opt in | opt in |

The `fft16` backend of the S3 wraps esp-dsp's kernel; the P4's is its own, because esp-dsp's P4 kernel is wrong from 16 points and runs count 1 loops. `atan2` selects its quotient and its count of leading zeros by `ZDSP_CAP_RECIP_DIV` and `ZDSP_CAP_CLZ_FLOAT`.

## Modules that are not bit exact or not on by default

`polar` is approximate. The CORDIC backend gives the phase within 1.45 angle steps of the exact angle and within 42 of the bit exact `zdsp_atan2_bangle`; the magnitude equals the reference below 23170 and is within 2 above. The register access costs 30 to 35 cycles, so the unit wins on accuracy, not on speed (224 against 243 cycles per sample, 80 for the bit exact atan2 alone). It exists for callers that want the accuracy; a decoder that must keep its bits uses `atan2`. In an ISR, with interrupts locked, or after a ready-poll timeout it runs the C reference.

`dmacopy` is opt in (`ZDSP_DMACOPY_GDMA`, default off). It takes one GDMA channel pair (`ZDSP_DMACOPY_PAIR`) for good, so an app that uses the controller for a peripheral loses nothing while it is off. The channel never beats `memcpy` in time (about 0.24 against 1.6 bytes per cycle on the S3 at 64 KiB); it frees the CPU for the copy's duration. Below `ZDSP_DMACOPY_MIN_BYTES` (the capability's break-even: 8192, 53248 on the P4) it calls `memcpy`. Buffers must be in internal RAM and aligned (`ZDSP_CAP_GDMA_M2M_ALIGN`). `zdsp_dmacopy_start()` returns `-EINVAL` for a size that is not a multiple of the alignment, also below the minimum; only `zdsp_dmacopy_run()` copies the unaligned tail by `memcpy`. No caller uses it yet. The GDMA notes per chip are on the chip pages.

## Checks

- `pytest tests/host -k zdsp_layout`: no chip name outside `Kconfig.caps` and the backend files, every backend has `<dir>.c`, `<dir>.cmake`, a `_c` model and a bench call.
- `pytest tests/host -k code_rules`: C6 and C7 of [Code style](code-style.md) for the library's code.
- Unit tests `tests/unit/zdsp_*` and `tests/unit/dsp` on `native_sim` ([Testing: unit tests](testing-unit.md)).
- The board bench `tests/bench/zdsp_kern` ([Testing: the bench apps](testing-bench.md)).

## See also

- [Code style](code-style.md): C6 to C8.
- [Code placement](code-placement.md) and [Hot loops](hot-loops.md).
- [Chip notes](chips.md): PIE, the P4 loop hazard, the S31 CPU 1 policy, CORDIC and GDMA.
- [DMA chains](dma-chains.md): the descriptor chain work that the GDMA backend builds on.

<!-- nav-start -->
Previous: [Code style for C sources](code-style.md) · Up: [Reference](index.md) · Next: [Code placement](code-placement.md)
<!-- nav-end -->
