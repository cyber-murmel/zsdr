# Code style for C sources

<!-- nav-start -->
Previous: [Writing the docs](writing.md) · Up: [Reference](index.md) · Next: [DSP library (lib/dsp)](dsp-library.md)
<!-- nav-end -->

Status: in use for converted modules; the rest follows module by module. This page holds the rules for C code in `lib/`, `apps/` and `drivers/`. `include/` is checked only for string literals (see "Refactors keep the strings"); the other tests run on the paths of the converted modules. Read it before you write or review C.

## Overview

The code structure and the names say what happens. A comment says why it happens. Four rules shape the structure (names, flat control flow, short functions, repeated patterns in helpers). Two keep hot code fast and chip differences in one place, and one asks for the chip's parallel, vector and DMA hardware when a path is too slow. Tests in `tests/host/` check what a scan can decide: `test_code_style.py` C1 to C3, `test_code_rules.py` C4 to C7, `test_refactor_literals.py` that a refactor keeps every string. Each rule below says what is checked and what stays with the reviewer.

## Maxims

These are the general maxims behind the rules. The system-wide version lives in the agent config. This page holds the project specifics: which rule or check implements each maxim, or that it stays with review.

- M1 Names say what, with unit suffixes and a short-name allowlist with reasons: C1.
- M2 Control flow is flat, at most 3 levels: C2.
- M3 A function does one job, with an 80-line backstop: C3.
- M4 A comment gives the reason, and no code stays commented out: C4.
- M5 A pattern that occurs 3 times becomes a helper, and a platform helper is reused first: C5.
- M6 A macro only where a function cannot do it, `UPPER_CASE`, a statement macro is `do { } while (0)`, a resource is released by scope and not by a `goto` chain: C5 (the statement macro and `goto` checks below).
- M7 A variant is chosen at build time by capability: C7.
- M8 Clean code costs nothing in hot paths. `place_diff.py`, a per-function object A/B (`scripts/place/obj_ab.py`) and a board A/B prove it: C6.
- M9 A refactor changes no behavior: strings, includes and public API names stay. Checked by `test_refactor_literals.py`.
- M10 A module is refactored from a measured baseline, each step is reviewed, and a plan item that does not hold is dropped: review.
- M11 A mechanical rename is bounded by the function scope and then rebuilt, never a `sed` over a line range: review.
- M12 Every decidable rule is a test. This page says what is checked and what stays with review, and a meta test in `test_code_rules.py` checks that every rule heading says so.
- M13 The checks ratchet: `CONVERTED` only grows, its entries must exist, and an allowlist entry carries a reason and fails when stale. Checked by the existing tests.

## The rules

### C1 Speaking names

Use speaking names, for variables too. A function is `verb_object`, such as `ring_advance_reader`. A variable is a noun that says what it holds, with a unit suffix where a unit exists: `_cycles`, `_hz`, `_samples`, `_bytes`, `_us`. Short names are allowed only as `i`, `j`, `k` for plain index counters and `i`, `q` for I/Q sample values. `n` is not allowed. The check reads the locals and parameters of every function, and nothing else: file-scope statics and function names are not looked at. It flags a name of one or two characters that is not in `ALLOWED_SHORT_NAMES`. The set is `i`, `j`, `k`, `q` and five more:

- `id` is an English word.
- `sh` is the shell handler parameter of Zephyr.
- `p1`, `p2` and `p3` are the parameters of a `k_thread_entry_t`.
- `ap` is the `va_list` idiom.

The scanner finds declarations by a pattern, so it misses some (function pointers, typedef names without `_t`). Checked by `test_code_style.py`.

### C2 Flat control flow

A function body nests at most 3 control levels. Take guard clauses with early `return` or `continue`, and move the inner part into a `static ALWAYS_INLINE` helper named after what it does. Checked by `test_code_style.py`. What counts as a level:

- `if`, `for`, `while`, `do` and `switch` add one level each, with or without braces.
- `else` and `else if` add none beyond their `if`.
- A `case` adds none beyond its `switch`.
- A scope macro such as `K_SPINLOCK(&lock) { }` adds one, as it is a loop.
- A label and a statement macro call without a trailing `;` add none.

```c
/* before: four levels */
for (i = 0; i < count; i++) {
	if (chunk_valid(&chunks[i])) {
		if (chunks[i].length_bytes > 0) {
			if (!ring_full(ring)) {
				ring_push(ring, &chunks[i]);
			}
		}
	}
}

/* after: a guard clause and a named helper */
static ALWAYS_INLINE void ring_push_if_usable(struct ring *ring, const struct chunk *chunk)
{
	if (!chunk_valid(chunk) || chunk->length_bytes == 0 || ring_full(ring)) {
		return;
	}
	ring_push(ring, chunk);
}

for (i = 0; i < count; i++) {
	ring_push_if_usable(ring, &chunks[i]);
}
```

### C3 One job per function

A function does one job and has at most 80 lines of body. Split by job, not by line count. Checked by `test_code_style.py`, length only: the count is every line between the braces, blank and comment lines included.

### C4 Comments give the reason

A comment names the constraint, the measurement, the datasheet section or the trap. It never narrates the next line, and no code stays commented out.

`test_code_rules.py` finds commented-out code: a comment line that reads as a C statement (a call, an assignment, a `return`, a block bracket) and is not prose. It is conservative, so that it has no false positive on the converted modules: prose with two or more words around a `;`, indented examples and the lines between `@code` and `@endcode` are skipped. A comment that narrates the next line is not decidable by a scan. That stays with review.

### C5 Repeated patterns go to libraries

A pattern that occurs 3 or more times goes into a helper header. The shared ones live in `include/zsdr/util/`. Reuse Zephyr first: `WAIT_FOR`, `sys_put_le16`, `K_SPINLOCK`, `FIELD_PREP`, `FIELD_GET`, `GENMASK`.

A module does not define its own `ALWAYS_INLINE` (or a macro whose body is the `always_inline` attribute), does not wrap the hot tag in a file-level macro of its own (`HOT`, `GL_HOT`, `LORA_HOT`, `OFDM_HOT`, `QAM_HOT`, any `#define` of a name with the word `HOT`), and does not read a cycle counter with inline assembly or a macro (`rsr ... ccount`, `csrr` or `csrrs` with `cycle`, `mcycle`, `0xc00`, `0xb00` or `0x7e2`, `rdcycle`). The tags come from `zsdr/zsdr_place.h` (`ZSDR_HOT`, `ZSDR_HOT_WITH`), the reader is `zsdr_cycles()` from `zsdr/util/cycles.h`. `test_code_rules.py` checks all of it and names a reader by its own function or macro. A wrapper stays only with an allowlist reason that says what it adds beyond `ZSDR_HOT` (an attribute such as `noinline`, a Kconfig switch, an empty host build). A pattern that occurs 3 times is found by reading: that stays manual.

Meta programming through macros is allowed, in Zephyr's style:

- Prefer a `static inline` function wherever a function can do the job. Use a macro only where it must take a statement block, a type or a token.
- Names are `UPPER_CASE`. A statement macro is a `do { } while (0)` block.
- A lock that must survive an early `return` is a guard declaration with `__attribute__((cleanup))`, such as `ZSDR_MUTEX_GUARD(&mutex);` from `zsdr/util/lock.h`: the compiler releases it on every exit from the block. A measured or interrupt-locked block uses a `K_SPINLOCK`-style scope `for`. Inside such a scope `break` and `continue` end the scope, not an enclosing loop, so check for them when converting a block.
- Generated tables use `FOR_EACH`, `LISTIFY` and `COND_CODE_1`.


`test_code_rules.py` checks two more things on the macros and the control flow, both under C5:

- A function-like `#define` whose body has a `;` outside every pair of brackets is a `do { } while (0)` block. Not flagged: a scope macro (the body ends in a `for`, `if` or `while` header that takes the block after the call), a definition or declaration macro (the body starts with `static`, `extern`, `const`, a type and a name, an `UPPER_CASE` macro call such as `K_THREAD_DEFINE(...)`, or declares a cleanup guard), a body in `{ }` or `({ })`, and an object-like macro. Blind spot: a statement macro that starts with an `UPPER_CASE` call, or with a declaration, is taken for a definition macro.
- No `goto` in a function body. The symbol of a finding is the function. The functions that use `goto` today are listed as debts, 22 entries. The scan reads function bodies only, so a `goto` in a macro is not seen.

A third check, that every `#define` name is `UPPER_CASE`, runs only as `python3 tests/host/test_code_rules.py --names <paths>`. It finds 209 macros on the converted paths, which is too many to list: 156 are the pin and place tokens of `place.h` (`ZSDR_PIN_CODE_<app>_<function>`, mixed case on purpose, pasted from a function name), and the rest are aliases of lower-case Zephyr, ROM and vendor names. It is not enforced until those are renamed or exempted by rule.

### C6 Hot code

Hot code is a function whose placement category is `PACED_SAMPLE`, `PACED_CHUNK`, `PACED_EVENT`, `SAMPLE`, `CHUNK` or `EVENT`, however it is tagged: `ZSDR_CODE`, `ZSDR_HOT` (`ZSDR_CODE` plus `optimize("O3")`), `ZSDR_HOT_WITH`, or a file's own wrapper of them (`OFDM_HOT(cat, fn)`, `LORA_HOT(fn)`), whose category is its first argument or the one in its `#define`. `COLD` and `NOCACHE` are not hot, and the word `HOT` in a name is not a category. Its helpers are `ALWAYS_INLINE`, its placement tags stay, and a zero-overhead loop body is never split into a called function. [Hot loops](hot-loops.md) and [Code placement](code-placement.md) say why. `test_code_rules.py` checks the callees: every function that the same translation unit defines (the `.c` file and the headers of its directory that it includes) and that a hot function calls is `static ALWAYS_INLINE` (the macro, or `__attribute__((always_inline))`, also through a `#define` that stands for it) or hot itself. A `static inline` without `ALWAYS_INLINE` is a hint the compiler may refuse, so it fails too, and so does a macro such as `FUNC_NO_INLINE`. A call written through a function-like macro of the same file (`PROF_T(t0)` that expands to `prof_now()`) counts as a call of the function in the macro's body. The check does not prove that the loop is flat or that the code stays in its region. A change is proven by `scripts/place/place_diff.py` (no region move, no inner-loop growth), `scripts/place/obj_ab.py` (compile the one file at the base and on the branch with its `compile_commands.json` command, compare the instruction count per function, exit 1 when a hot function grew), a look at the disassembly with `objdump`, and a board A/B run of the regression suites. Those stay manual. The unit scan cannot see across files, so a second check does: `scripts/place/isr_calls.py` reads the linked image, starts from the tagged code the image places in IRAM and follows every direct call and tail jump through any code in IRAM (other files, the kernel, the libraries), and fails on a call whose target is in a flash text section, with the path `root>...>caller>callee`. ROM and IRAM targets are fine. The apps in `lib/zsdr/place/isr_calls_converted.txt` (a list that only grows, now `zsdr-web`) run it after the link, so a new flash call fails their build; `tests/host/data/isr_calls_allow.tsv` holds the exceptions (root, caller, callee, reason): an entry covers the edge as reached from that root only, and one that no path from its root reaches any more fails. Its blind spots: calls through a register (function pointers, `callx`, `jalr` and `jr` without a known target, jump tables), which it counts and lists with `--blind`, and code that is not tagged as a root and that no root reaches. Blind spots of the unit scan: a callee defined in a file that is not in the unit (a header outside the directory, a library; `isr_calls.py` covers this for converted apps), a macro defined in another file that expands to a call, a call through a function pointer, and `#if` combinations (see below).

### C7 Chip differences

Choose a chip difference once, at build time, not inside a function body. A difference that is a constant or a register address goes into a table or a helper in a header. A difference in behavior goes behind a function declared in a shared header, with one implementation per chip in its own source file (`zsdr_s31.c`, `zsdr_c6_rom.c`), picked in `sources.cmake` by `CONFIG_SOC_SERIES_*`. Shared code then calls the function on every chip and stays free of `#if`. Where an `#if` is unavoidable, test a capability (a Kconfig symbol of the feature, `DT_HAS_COMPAT_STATUS_OKAY`, `DT_HAS_ALIAS`), not a chip name. Chip dependent signal code goes into `lib/dsp`, where `Kconfig.caps` turns the chip into capability symbols and CMake picks the backend ([DSP library](dsp-library.md)).

`test_code_rules.py` fails an `#if`, `#ifdef` or `#elif` on `CONFIG_SOC_*` (also inside `IS_ENABLED()` or `defined()`) between the braces of a function. A test of a feature or devicetree symbol is not looked at. The functions that still do this are listed as debts in `code_rules_allow.tsv`.

### C8 Use the hardware for speed

When a signal path is too slow for real time, use what the chip offers before giving up rate or features: both cores under SMP (a pipeline split with pinned threads and a single-producer, single-consumer block queue), the vector unit (PIE on the S3, S31 and P4), wide vector operations, accelerators such as the S31 CORDIC for phase, magnitude, sine and cosine, and DMA (GDMA descriptor chains, peripheral-to-memory and memory-to-memory) so that copies and data moves leave the CPU ([DMA chains](dma-chains.md)). Each vector kernel has a C model that gives the same bits (the structure is in the [DSP library](dsp-library.md): a module per folder, one backend per chip, no run-time dispatch), and the scalar, single-core path stays buildable for the `native_sim` unit tests. Measure before and after on the board (cycles per sample per core, share of real time) and give the figures in the commit message. No test checks this rule: it stays with review.

## Where the checks apply

The tests check only the paths in the `CONVERTED` list of `test_code_style.py`. Each module conversion adds its paths, so the list grows. Assembly (`.S`) files and `tests/unit` are out of scope. To measure a module before adding it, run `python3 tests/host/test_code_style.py <paths>` or `python3 tests/host/test_code_rules.py [--summary] <paths>`.

The scanner (`tests/host/csource.py`) blanks comments and string and character literals and keeps line numbers. It reads each `#if` group once per arm: a group with an `#else` or `#elif` is scanned once with each arm live, so a function that exists in two variants (a host and a chip version, an `IS_ENABLED` fallback) is judged in both. Include guards and `#if 0` bodies are skipped, and a plain `#if` group stays whole. Nested groups are covered arm by arm, not in every combination. A combination that no single pass selects is not seen, and neither is a callee that only a combination of two `#if` groups defines. Macros are read from the text of every arm, not evaluated.

Findings that must stay are listed with a reason in `tests/host/data/code_rules_allow.tsv`: rule, path, symbol and reason, tab separated. The symbol is the function for C7, the macro, the function that reads the counter or the function with a `goto` for C5, and `function>callee` for C6: one entry per call of a hot function to a helper that is neither `ALWAYS_INLINE` nor hot, there is no wildcard. An entry that matches no finding fails the test, so the list cannot keep a debt that was paid. A C6 entry says the callee existed already at the base the work started from (`994da862`); a helper that a refactor extracted is made `static ALWAYS_INLINE` instead of listed. The C6 and C7 entries are debts, not approvals: they mark code that needs a `place_diff` run and a board A/B before it can change.

## Refactors keep the strings

`test_refactor_literals.py` compares the files of a module (`apps/<name>`, `lib/<name>`, `drivers/<name>`, `include/`) that changed against a base: the set of string literals with comments stripped, and the set of `#include` lines. A moved literal passes. An added, dropped or edited literal fails, so a log line or a name for Kconfig, the device tree or the shell does not change under a rename. An added `#include <zsdr/util/...>` passes, any other include change fails. Exceptions go into `tests/host/data/refactor_literals_allow.tsv`, each with a reason and the base (first column, a commit hash) that it was written against.

The base is `$CODE_STYLE_BASE`, else `git merge-base HEAD main`, else `origin/main`. A `$CODE_STYLE_BASE` that names no commit fails the test. Without the variable the test skips with the reason when there is no base, or when HEAD is the base and nothing changed. An allowlist entry counts only when the run's base is the commit it names: against another base it is ignored, neither an exception nor stale, because another base shows other differences. Move the entries to the new base when you change the base. It compares sets, so a literal that is dropped from one of two uses is not seen. The CI job "Host tools" checks out with the default depth of 1, so it has no `main` and skips there. The test runs on a developer's clone.

## See also

- [Writing the docs](writing.md): the rules for a doc page.
- [Code placement](code-placement.md): regions, usage categories and the placement tools.
- [Hot loops](hot-loops.md): the loops that C6 protects.
- [Testing](testing.md): where the host tests run.

<!-- nav-start -->
Previous: [Writing the docs](writing.md) · Up: [Reference](index.md) · Next: [DSP library (lib/dsp)](dsp-library.md)
<!-- nav-end -->
