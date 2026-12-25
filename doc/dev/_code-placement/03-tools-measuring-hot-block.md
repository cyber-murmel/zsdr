## Tools

The tools live in `scripts/place/`.

### The report

Each build writes `zephyr/place_report.txt` (`scripts/place/place_report.py`, a post-build step;
`-DZSDR_PLACE_REPORT=OFF` leaves it out). It holds:

- bytes per memory region;
- the room left below the banks and in the high region;
- the hot block against its budget;
- from the build's `compile_commands.json`, every tag with the symbols it became, as bytes per
  category and region.

```text
  categories, bytes by region (symbols):
    BULK          PSRAM 4586588 (11)
    SAMPLE        flash code 3128 (3)
    STACK         PSRAM 9216 (2)
  tagged, with no symbol (inlined, or left out by #if): 3
    ieee154_phy.c: EVENT crc16
```

#### Tags without a symbol

- A tag with no symbol was inlined (or not compiled); one whose symbol is in its object but not in
  the image was removed by the linker.
- For each such code tag the report adds the callers DWARF says it was inlined into, with their
  regions, and the region the rules chose for it (`ZSDR_REGION_CODE()`, preprocessed with the
  source's compile command).
- A caller elsewhere is marked `!`, since inlined code runs where its caller does.
- Copies in callers the linker removed are left out, as they never run.
- Tags in code the build leaves out by `#if` are listed by themselves (the source preprocessed
  with its compile command). The function of the same name in the other branch is not theirs, as
  link's esp-dsp FFT wrapper is not its C FFT.

#### Untagged objects and extensions

- Last come the repository's own functions and objects of 1 KB or more without a tag
  (`--untagged`), which should be none, or explained.
- A multiapp extension's tags are counted from its objects by input section.
- A buffer the host places for an extension shows as in the host's area.

### Proving that nothing moved

`scripts/place/place_diff.py record|diff|tree` compares where two images put their code and data.
It proves a change moved nothing, or names what moved.

- It compares the allocated output sections, and every symbol's address, size and section, local
  symbols keyed by their source file.
- The baseline and the build under test are built at the same path, since path lengths reach
  rodata (`-fmacro-prefix-map`). One board built twice comes out identical.
- `--allow-size REGEX` lets named functions change size while everything behind them shifts by the
  same amount, order and sizes unchanged.
- multiapp needs that: its build id hashes every header under `include/`, and its bytes are
  immediates in `check_trailer()` and `cmd_info()`.

### Comparing one function's code

`scripts/place/obj_ab.py <base.o> <branch.o>` compares two object files, or two directories of them,
function by function. place_diff.py looks at sizes and places, this tool at the instructions.

- Compile one source file twice with its `compile_commands.json` command, once at the base and once on
  the branch, then compare the two objects.
- It runs `objdump -d` (`--objdump xtensa-esp32s3-elf-objdump` for a chip toolchain), counts the
  instructions of every function and prints the functions whose count changed.
- `--functions REGEX` names the hot functions. It exits 1 when one of them has more instructions on
  the branch. Without the option every function counts.
- GCC clones (`.constprop.0`, `.isra.0`, `.part.0`, `.cold`, Xtensa `$constprop$0`) are summed under
  their base name, so a renumbered clone is the same function. Literal pools are skipped. A listed
  name found in neither object only warns on stderr (probably inlined) and does not fail.

## Measuring

### The other CPU's profile

`CONFIG_ZSDR_CPU_PROF` (`zsdr_prof.h`) samples one CPU from the other.

- While the receive ring runs, its CPU reads the other CPU's program counter (the debug assist's
  host recorder) and current thread at a fixed period, into PSRAM.
- The sampled CPU takes no interrupt and runs no code for it. The code it runs with interrupts
  masked is sampled too; there are no stacks.
- `prof start [period_us] | stop | dump` drives it (lib/app_common).
- A sniffing capture took 131072 samples at 64 us over 8.8 s with none missed.
- The dump has the layout of perf's `printbuf`: each sample is its program counter under a frame
  that stands for its thread (the thread's entry function; the table before the samples names the
  threads). So Zephyr's `scripts/profiling/stackcollapse.py` reads it too.
- 131072 samples are 7 MB, 11 s over CDC-ACM: with the `prof` shell, lib/app_common raises the
  shell's transmit buffer from 8 bytes (46 s) to 1 KB.

### Zephyr's perf

`subsys/profiling/perf` (`CONFIG_PROFILING` and `CONFIG_PROFILING_PERF`) samples the interrupted
stack in the timer interrupt on CPU 0 and, through IPIs, on the other CPU (`perf record`,
`perf printbuf`).

- The zsdr fork adds an Xtensa backend (`PROFILING_PERF_BACKEND_XTENSA`) and a CPU mask:
  `perf record <ms> <Hz> [thread [cpus]]`.
- `perf record 3000 1000 0 1` samples CPU 0 alone and sends the ring's CPU no IPI. Why IPIs
  matter to the ring is in [Gapless receive](../../samples/rings-s3.md#interrupts-inside-the-ring).
- With Ubertooth's ring at 4 MS/s, in runs of 3 s at 10 kHz:

| perf | Runs that abandoned a ring unit |
|---|---|
| sampling both CPUs | every run (6 to 10 pairs) |
| sampling CPU 0 alone | 3 of 7 (5 to 11 pairs) |
| no perf | none of 6 |

- perf prints the end of a recording from the system work queue, where a CDC-ACM shell transmits
  too unless `CONFIG_USBD_CDC_ACM_WORKQUEUE` gives it a queue of its own.
- Without it the print waits for itself until the liveness watchdog resets the board, so
  lib/app_common turns that option on in builds with perf.

### Functions and the cache

- `scripts/place/prof_map.py <elf> <capture>...` maps either capture (`prof dump` or perf's
  `printbuf`) to functions, samples per byte and section, or to collapsed stacks for a flame
  graph.
- `scripts/place/icache.py <port>` reads the ESP32-S3 I-cache's access and miss counters through
  Zephyr's devmem shell (`CONFIG_DEVMEM_SHELL`), block by block.

## Foreign code

The rules of `zsdr_place.h` place code whose source carries a tag. Zephyr, the HAL and the
libraries have none, and the fork carries no macros for them. Their hot functions go to a region
through a list: linker script statements per object that claim input sections for it.

### When what

- Our own source, or a source we may tag: a rule and a tag ([Usage categories](#usage-categories)).
  It moves with the code, the report names it, and a rename keeps it.
- Foreign source, a few functions, a measured gain: a list, one call in the `CMakeLists.txt` of the
  library or app that needs it.
- A list is the exception: prove the gain on the board first, keep the reason in its comment.

### The call

`zsdr_place_foreign(<region> <list file> [BUDGET <bytes>])` (`lib/zsdr/foreign.cmake`):

| Region | Where | Notes |
| --- | --- | --- |
| `ZSDR_IRAM` | the chip's IRAM text, through the `RAMFUNC_SECTION` hook | every Espressif linker script has it; CMake stops where it is missing |
| `ZSDR_HOTBLOCK` | the S3's [hot block](#the-hot-block) | does nothing without `CONFIG_ZSDR_HOT_TEXT`; the budget defaults to `CONFIG_ZSDR_HOT_TEXT_BUDGET` |

- Any other region is an error; any number of calls. `ZSDR_HOTBLOCK` lists enter the block in call
  order, but Zephyr sorts the `ZSDR_IRAM` snippets by file path. Order matters only where two patterns
  claim the same input section (first match wins): keep the lists of an image apart.
- A list is a file of statements such as `*libzephyr.a:x.c.obj(.text.f .text.f.* .rodata.tab_*)`.
  On Xtensa the literals need patterns too (`.literal.f`), and the linker pools them at the
  block's start, so no label or assignment may stand between the statements. Rodata goes in the
  same way (`.rodata.tab_*`) when the code must not read it through the flash cache.

### What fails the build

`scripts/place/foreign.py` runs after the link and reads the linker map, so it sees rodata, literals
and the compiler's clones as well as functions:

- A pattern that matches no input section of the image (renamed, discarded, inlined away). A
  function the compiler inlined everywhere has a comment `zsdr-allow <pattern>: <reason>` in the list
  (several per comment). An entry that is not needed fails: the pattern matches, or is exempt anyway.
- A matched section outside the region (an earlier rule or script placed it).
- A clone (`.text.f.isra.0` on RISC-V, `.text.f$constprop$0` on Xtensa) that no pattern claims and
  that lies outside the region: add `.text.f.*` (Xtensa `.text.f$*`). A `.cold` part may stay in flash.
  An allowed pattern gets the same check.
- On Xtensa, the literal (`.literal.f`) of a matched function outside the region (a cache miss per
  use), for the hot block too.
- A list without a statement or with a preprocessor line (the check reads the raw text), and a
  `zsdr_place_foreign()` call with unknown arguments or a `BUDGET` that is no positive number.
- A list larger than its budget (the input sections it matches, text, literals and rodata).

Exempt from the match rule: literal patterns and the clone patterns `f.*`, `f$*` of a pattern that
is there. `zephyr/place_report.txt` lists every list: region, functions, bytes and budget.

### A list from a profile

`scripts/place/hot_text.py <build> <list file> <capture>...` writes a list for any chip. It reads the
flash and IRAM ranges from the ELF's sections and the core's architecture from its header: Xtensa
lists have literal patterns and `$` clones, RISC-V lists neither. `--region ZSDR_IRAM --budget N`
makes a list for IRAM (the S3's default region is the hot block). Regenerating a `ZSDR_IRAM` list
from an image that uses it: the listed functions run from the IRAM, so the tool counts them as
candidates (like `--also`) and names the ones it leaves out. Check every list on the board.

### Profilers

- `CONFIG_ZSDR_CPU_PROF` samples with the ESP32-S3's debug assist: S3 only.
- Zephyr's `PROFILING_PERF` (shell `perf record`, `perf printbuf`, which `prof_map.py` reads) has a
  RISC-V backend (`subsys/profiling/perf/backends/perf_riscv.c`) that needs `ARCH_STACKWALK`, which
  the RISC-V architecture of this tree provides. So it is meant to work on the S31's core
  (a timer interrupt samples the stack). A small image for the S31 with `CONFIG_SHELL`, `CONFIG_PROFILING` and
  `CONFIG_PROFILING_PERF` builds (checked 2026-12-25); nobody has run it on the board: builds, not run.
  Expect it to bias towards interrupt-free code, as a timer sample does.

## The hot block

`CONFIG_ZSDR_HOT_TEXT` (ESP32-S3) gathers an image's hottest flash code into one block of flash
text aligned to the cache's way (`lib/zsdr/hot_text.ld.in`). Its lines keep their cache sets
whatever code comes before or after.

### Contents and budget

- The block holds the lists of the `ZSDR_HOTBLOCK` calls of `zsdr_place_foreign()` ([Foreign
  code](#foreign-code)), then the code its rules place in `ZSDR_HOTBLOCK`.
- `CONFIG_ZSDR_HOT_TEXT_BUDGET` (12 KB, text and literals) limits it, so that it takes 6 of the
  8 ways of each set and leaves 2 to the rest.
- The list is linker script statements per object that claim input sections from the flash
  text's catch-all.
- The Xtensa linker pools their literals at the block's start, and any label or assignment
  between them would move those pools.

### Linker hook

- The cache-way aligned block stays S3-only (its 16 KB instruction cache is shared and Ubertooth is
  its only user); the S31 and the others use `ZSDR_IRAM`.
- The block needs the TEXT_SECTIONS hook of the ESP32-S3 linker script (Zephyr commit "soc:
  espressif: let applications place code in esp32s3 flash text" in the zsdr fork). <!-- term-ok -->
- CMake stops without it, and the link stops (`hot_text_check.ld`) should the block not reach the
  image.

### Making the list

`scripts/place/hot_text.py <build> <list file> <capture>...` writes the list from profiles of the
image ([Measuring](#measuring), [A list from a profile](#a-list-from-a-profile)).

- It takes the flash functions sampled, densest first (samples per byte), while their text and
  literals (sizes from the linked map) fit the budget less what the rules place there.
- Functions tagged `COLD` never go in.
- Profiles of the time on average are not always the right input. Ubertooth's stream losses come
  in bursts, when the USB driver's code thrashes the cache.
- A list made from fresh profiles of Ubertooth's image without the Wi-Fi driver lost five times as
  much as the list it was to replace
  ([ubertooth internals](../../apps/ubertooth-internals-design.md#the-hot-list-remade)).
- Every list is an A/B on the board.

## Moving code

1. Change one rule or pin, in the app's `place.h` where the move concerns one app.
2. Build, and compare with `place_diff.py` and the report: only the intended code moved, and the
   regions it left and entered have the room.
3. Measure on the board against the image before, interleaved and repeated: the app's own figure
   (stream loss, skipped frames, cycles per sample) and the cache counters.
4. Keep the change only if it is no worse within the spread.

## multiapp extensions

The categories reach an extension's sections through `multiapp/ext.h`. How the loader places
them is in [multiapp internals](../../apps/multiapp-internals-mechanism.md#modules).

An extension's data and bss are in PSRAM, so a thread of an extension whose stack is a static object there must never touch the
flash. MicroPython on the S31 reaches it only through `zsdr.shell()` and the calibration requests, which run on a worker (`mp_flash`) with an
internal stack allocated from the libc arena; the Python thread's own 32 KB stack is in the extension's bss (PSRAM), and `src/flashguard.c`
refuses a flash call from any thread with a PSRAM stack. `scripts/tcm_groups.py --mp-ext` fails the build if the extension defines any other
thread stack than that one and the radio worker's, which never touch the flash
([phase 4](../network-services-repl.md#phase-4-the-micropython-repl-over-ssh)). A static `k_heap`, `k_mem_slab`, `net_buf_pool` or `K_THREAD_DEFINE`
in an extension fails the build too (`exports.py`): the kernel initializes those only for the host's own objects.

| Region | In an extension |
|---|---|
| `ZSDR_IRAM` | `.module_fast` |
| PSRAM and the rest | the loader's heaps |
| the high region's buffers and stacks | the host's area |

A hot block inside an extension is out of scope: the loader places modules at load time, and
`sdr` and `ieee154` build without `-ffunction-sections`.
