#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the list of an app's foreign code for a region (zsdr_place_foreign()) from CPU profiles.

    hot_text.py <build dir> <list file> <capture>... [--region ZSDR_HOTBLOCK|ZSDR_IRAM]
                [--budget BYTES] [--threads PREFIX,...] [--also NAME,...] [--dry-run]

<build dir> is the app's build of the image the captures came from (the directory holding
zephyr/zephyr.elf, zephyr/zephyr.map, zephyr/.config and compile_commands.json); <list file> is the
file the app passes to zsdr_place_foreign() (lib/zsdr/foreign.cmake). The address ranges (flash
code, IRAM) come from the ELF's sections, the core's architecture (Xtensa: literal patterns and
$-clones, RISC-V: none and .-clones) from its header, so the list is the same for any chip. A capture is console output
of "prof dump" (CONFIG_ZSDR_CPU_PROF) or of Zephyr's "perf printbuf" (prof_map.py reads both; a
perf sample counts for its program counter only); --threads keeps the samples of the threads whose
names start with one of the prefixes (prof dumps).

The flash functions the captures sampled are ranked by samples per byte, and the densest taken
while their text and literals (their sizes in the linked map, after relaxation) fit the budget.
For ZSDR_HOTBLOCK (the default, the S3's) that is CONFIG_ZSDR_HOT_TEXT_BUDGET of the build (or
--budget) less what the rules already place in the block (the .text.zsdr_hot.* input sections);
ZSDR_IRAM needs --budget, the bytes of IRAM the list may take. Functions tagged COLD
(zsdr_place.h) never go in. The list holds one statement per object, archive and member, in the
order of each object's densest function; the file keeps its leading comment and gets the
statements after it. --also counts the named functions wherever the profiled image ran them (IRAM,
say), for a rule change that moves them to flash. For ZSDR_IRAM the functions the existing list
file names count the same way (an image that uses the list runs them from the IRAM, where no flash
sample sees them); the tool names those the new list leaves out. --dry-run prints the statements
instead.
"""

import argparse
import re
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import foreign  # noqa: E402
import place_report  # noqa: E402
import prof_map  # noqa: E402

HOT_RULED = re.compile(r"^\.(text|literal)\.zsdr_hot\.")


def map_sections(text, lo, hi):
    """Input sections of a linker map in [lo, hi): (name, address, size, object), by address."""
    return [s for s in place_report.linked_sections(text) if lo <= s[1] < hi]


def scan_range(ranges, also):
    """(low, high) of the addresses whose input sections are read: the flash code, widened over
    the IRAM when --also names functions that run there (the IRAM lies above the flash on the
    P4, below it on the S3)."""
    lo, hi = ranges["flash"]
    if also:
        lo, hi = min(lo, ranges["IRAM"][0]), max(hi, ranges["IRAM"][1])
    return lo, hi


def listed_functions(list_path):
    """The base names of the functions an existing list (the output file) names: its exact
    .text.<name> patterns. They run in the region, not in the flash, once the image uses the list."""
    path = Path(list_path)
    if not path.is_file():
        return set()
    try:
        statements, _ = foreign.parse_list(path.read_text())
    except ValueError as e:
        sys.exit(f"{path}: {e}; the functions it lists cannot be kept: name them with --also, "
                 "and empty the file")
    return {base_name(t[len(".text."):]) for _, tokens in statements for t in tokens
            if t.startswith(".text.") and foreign.is_exact(t)}


def base_name(name):
    """A function's name without GCC's clone suffixes (foo$constprop$0, foo.part.0)."""
    return place_report.strip_clone(name)


def literal_sizes(secs):
    """Bytes of literals per (object, function base name), from .literal.<name> input sections."""
    out = Counter()
    for name, _, size, obj in secs:
        if name.startswith(".literal.") and not HOT_RULED.match(name):
            out[(obj, base_name(name[len(".literal."):]))] += size
    return out


def pick(ranked, cost, budget, skip=()):
    """The densest names while their costs fit the budget, in rank order, and the bytes used."""
    picked, used = [], 0
    for name in ranked:
        if name in skip:
            continue
        c = cost(name)
        if used + c > budget:
            break
        used += c
        picked.append(name)
    return picked, used


def statements(picked, obj_of, xtensa=True):
    """Linker script statements: one per object (archive:member), in the order of each object's
    first picked function, claiming the functions' text, clones included, and on Xtensa their
    literals (clones are named f$constprop$0 there, f.constprop.0 elsewhere)."""
    clone = "$*" if xtensa else ".*"
    order, by_obj = [], {}
    for name in picked:
        m = re.match(r"(?:.*/)?([^/(]+)\((.+)\)$", obj_of(name) or "")
        if m is None:
            continue
        key = (m.group(1), m.group(2))
        if key not in by_obj:
            order.append(key)
            by_obj[key] = []
        f = base_name(name)
        if f not in by_obj[key]:
            by_obj[key].append(f)
    body = []
    for lib, member in order:
        pats = []
        for f in by_obj[(lib, member)]:
            if xtensa:
                pats.append(f".literal.{f} .literal.{f}{clone}")
            pats.append(f".text.{f} .text.{f}{clone}")
        body.append(f"    *{lib}:{member}(")
        body += [f"        {p}" for p in pats[:-1]] + [f"        {pats[-1]})"]
    return body


def rewrite(text, body):
    """The list file: its leading comment kept, the statements after it."""
    head = ""
    if text.lstrip().startswith("/*"):
        end = text.index("*/") + 2
        head = text[:end] + "\n\n"
    return head + "\n".join(body) + "\n"


def config_value(build, name):
    cfg = Path(build) / "zephyr" / ".config"
    if cfg.is_file():
        m = re.search(rf"^{name}=(\d+)$", cfg.read_text(), re.M)
        if m:
            return int(m.group(1))
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("build")
    ap.add_argument("list")
    ap.add_argument("captures", nargs="+")
    ap.add_argument("--region", default="ZSDR_HOTBLOCK", choices=foreign.REGIONS,
                    help="the region the list is for (default the S3's hot block)")
    ap.add_argument("--budget", type=int)
    ap.add_argument("--threads", default="")
    ap.add_argument("--also", default="")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()
    build = Path(args.build)

    hotblock = args.region == "ZSDR_HOTBLOCK"
    budget = args.budget or (config_value(build, "CONFIG_ZSDR_HOT_TEXT_BUDGET") if hotblock else None)
    if budget is None:
        sys.exit("no budget: --budget, or CONFIG_ZSDR_HOT_TEXT_BUDGET in the build's .config "
                 "for ZSDR_HOTBLOCK")
    elf = build / "zephyr" / "zephyr.elf"
    img = prof_map.Image(elf)
    exec_sections, xtensa = foreign.executable_sections(elf)
    ranges = foreign.code_ranges(exec_sections)
    flash_lo, flash_hi = ranges["flash"]
    also = {n for n in args.also.split(",") if n}
    # An image that already uses the list ran its functions from the IRAM: they stay candidates.
    kept = listed_functions(args.list) if args.region == "ZSDR_IRAM" else set()
    also |= kept
    scan_lo, scan_hi = scan_range(ranges, also)
    secs = map_sections((build / "zephyr" / "zephyr.map").read_text(errors="replace"),
                        scan_lo, scan_hi)
    starts = [s[1] for s in secs]
    ruled = sum(s[2] for s in secs if HOT_RULED.match(s[0])) if hotblock else 0
    lits = literal_sizes(secs)

    def sec_at(addr):
        import bisect
        i = bisect.bisect_right(starts, addr) - 1
        return secs[i] if i >= 0 and addr < secs[i][1] + secs[i][2] else None

    cc = build / "compile_commands.json"
    cold = {t["name"] for t in place_report.scan_sources(cc) if t["cat"] == "COLD"} \
        if cc.is_file() else set()

    keep = [p for p in args.threads.split(",") if p]
    samples, where = Counter(), {}
    for c in args.captures:
        for stack, thread, count in prof_map.parse(Path(c).read_text(errors="replace")):
            if keep and not thread.startswith(tuple(keep)):
                continue
            pc = stack[0]
            name, size = img.func(pc)
            if not flash_lo <= pc < flash_hi and base_name(name) not in also:
                continue
            sec = sec_at(pc)
            if size == 0 or sec is None or HOT_RULED.match(sec[0]):
                continue
            samples[name] += count
            where[name] = (sec[3], size)

    def cost(name):
        obj, size = where[name]
        return ((size + 3) & ~3) + lits.get((obj, base_name(name)), 0)

    total = sum(samples.values())
    ranked = sorted(samples, key=lambda n: (-samples[n] / max(where[n][1], 1), n))
    skip = {n for n in ranked if base_name(n) in cold}
    picked, used = pick(ranked, cost, budget - ruled, skip)
    body = statements(picked, lambda n: where[n][0], xtensa)
    if args.dry_run:
        print("\n".join(body))
    else:
        path = Path(args.list)
        path.write_text(rewrite(path.read_text() if path.is_file() else "", body))
    covered = sum(samples[n] for n in picked)
    left = sorted(kept - {base_name(n) for n in picked})
    if left:
        print(f"{len(left)} functions of the old list are not in the new one (not sampled, or no "
              f"room): {', '.join(left[:10])}", file=sys.stderr)
    print(f"{len(picked)} of {len(samples)} functions, {used} B with literals of {budget} B "
          f"({ruled} B placed by the rules), {100.0 * covered / max(total, 1):.1f} % of {total} "
          f"flash samples; {len(skip)} COLD left out", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
