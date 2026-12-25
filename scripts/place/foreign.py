#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the lists of foreign code that zsdr_place_foreign() places (lib/zsdr/foreign.cmake).

    foreign.py <elf> <map> <list file> --region ZSDR_IRAM|ZSDR_HOTBLOCK [--budget BYTES]

A list is a linker script snippet: statements "FILE(SECTION ...)" that claim input sections for
the region. The check reads the linker map, so it sees what the linker did with every input section
(rodata, literals and the compiler's clones included), not only what the symbols say:

* every section pattern of the list matches an input section of the linked image (an exact pattern
  may leave it to its clone pattern: the function exists as f$isra$0 only), or the list says
  why not with a comment "zsdr-allow <pattern>: <reason>" (a function the compiler inlined, say;
  several entries per comment, a reason may span lines); an allowance that is not needed (the
  pattern matches, or is exempt anyway) fails too, so the entry goes when the reason does;
* everything a pattern matches lies in the region (IRAM: the .iram0.text output section; hot
  block: between __zsdr_hot_text_start and __zsdr_hot_text_end);
* a clone of a listed function (.text.f.isra.0, .text.f$constprop$0, ...) that no pattern claims and
  that lies outside the region fails, an allowed pattern included;
* on an Xtensa core the literals of a matched function (.literal.f next to .text.f) lie in the
  region too: l32r reaches them from the function, and a literal in the flash would cost a cache
  miss per use;
* the matched input sections add up to no more than the budget.

Exempt from the match rule: literal patterns (.literal*: only the functions that need a literal
have one) and a clone pattern ("<exact pattern>.*" or "<exact pattern>$*": the function may have
no clone). A list holds at least one statement and no preprocessor line (the check reads the raw
text, the linker would run the preprocessor over it). Exit status 1 with the problems on stderr.
"""

import argparse
import fnmatch
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import place_report  # noqa: E402

REGIONS = ("ZSDR_IRAM", "ZSDR_HOTBLOCK")
COMMENT = re.compile(r"/\*.*?\*/", re.S)
ALLOW = re.compile(r"^(\S+?)\s*:\s*(\S.*)$", re.S)
STATEMENT = re.compile(r"([^\s()]+)\s*\(([^()]*)\)")
CLONE_SEP = re.compile(r"(?:[.$](?:constprop|isra|part|lto_priv|localalias)(?:[.$]\d+)?)+$")
HOT_START, HOT_END = "__zsdr_hot_text_start", "__zsdr_hot_text_end"


def parse_allowances(comment):
    """{pattern: reason} of the "zsdr-allow <pattern>: <reason>" entries of one comment: a reason
    runs to the next entry or the end of the comment and may span lines."""
    lines = [re.sub(r"^\s*\*(?!/)", "", line) for line in comment[2:-2].splitlines()]
    allowed = {}
    for chunk in re.split(r"zsdr-allow\s+", " ".join(lines))[1:]:
        m = ALLOW.match(chunk.strip())
        if m:
            allowed[m.group(1)] = " ".join(m.group(2).split())
    return allowed


def parse_list(text):
    """(statements, allowed): statements as (file pattern, [section patterns]), allowed as
    {pattern: reason} from the comments. A nested parenthesis (KEEP, EXCLUDE_FILE), a
    preprocessor line and a list without a statement are refused."""
    allowed = {}
    for comment in COMMENT.findall(text):
        allowed.update(parse_allowances(comment))
    body = COMMENT.sub(" ", text)
    for number, line in enumerate(body.splitlines(), 1):
        if line.lstrip().startswith("#"):
            raise ValueError(f"line {number}: a preprocessor line ({line.strip()}): the check "
                             "reads the raw text of the list, write the statements out")
    if body.count("(") != body.count(")") or re.search(r"\([^()]*\(", body):
        raise ValueError("unbalanced or nested parentheses: only FILE(SECTION ...) statements")
    statements = []
    for m in STATEMENT.finditer(body):
        tokens = m.group(2).replace(",", " ").split()
        if tokens:
            statements.append((m.group(1), tokens))
    if not statements:
        raise ValueError("the list has no FILE(SECTION ...) statement")
    return statements, allowed


def map_inputs(text):
    """The linked input sections of a linker map: (name, address, size, object), by address
    (place_report.linked_sections: what the linker discarded is left out)."""
    return place_report.linked_sections(text)


def object_key(obj):
    """The map's object ("dir/libx.a(y.c.obj)") as the linker script patterns see it
    ("dir/libx.a:y.c.obj"); a plain object file as it is."""
    m = re.match(r"^(.*)\(([^()]+)\)$", obj)
    return f"{m.group(1)}:{m.group(2)}" if m else obj


def region_range(elf_path, region):
    """(low, high) address of the region in the ELF file."""
    from elftools.elf.elffile import ELFFile

    with open(elf_path, "rb") as f:
        elf = ELFFile(f)
        if region == "ZSDR_IRAM":
            sec = elf.get_section_by_name(".iram0.text")
            if sec is None or not sec["sh_size"]:
                raise ValueError(f"{elf_path} has no .iram0.text")
            return sec["sh_addr"], sec["sh_addr"] + sec["sh_size"]
        tab = elf.get_section_by_name(".symtab")
        syms = {s.name: s["st_value"] for s in tab.iter_symbols()
                if s.name in (HOT_START, HOT_END)} if tab is not None else {}
    if len(syms) != 2:
        raise ValueError(f"{elf_path} has no hot block ({HOT_START}, {HOT_END})")
    return syms[HOT_START], syms[HOT_END]


def executable_sections(elf_path):
    """([(name, address, size)] of the executable sections, True for an Xtensa core)."""
    from elftools.elf.constants import SH_FLAGS
    from elftools.elf.elffile import ELFFile

    with open(elf_path, "rb") as f:
        elf = ELFFile(f)
        secs = [(s.name, s["sh_addr"], s["sh_size"]) for s in elf.iter_sections()
                if s["sh_flags"] & SH_FLAGS.SHF_EXECINSTR and s["sh_size"]]
        return secs, elf["e_machine"] == "EM_XTENSA"


def code_ranges(secs):
    """{"IRAM": (low, high), "flash": (low, high)}: the span of the executable sections by what
    place_report calls their region (the SoC's linker script names them)."""
    out = {}
    for name, addr, size in secs:
        key = {"IRAM": "IRAM", "flash code": "flash"}.get(place_report.region_of(name))
        if key is None or place_report.is_dummy(name):
            continue
        lo, hi = out.get(key, (addr, addr + size))
        out[key] = (min(lo, addr), max(hi, addr + size))
    return out


def is_exact(token):
    return not any(c in token for c in "*?[")


def clone_patterns(token):
    """The patterns that claim the compiler's clones of an exact function pattern."""
    return (f"{token}.*", f"{token}$*")


def optional(token, tokens):
    """A pattern that may match nothing: a literal, or the clone pattern of an exact one."""
    if token.startswith(".literal"):
        return True
    return any(token in clone_patterns(t) for t in tokens if is_exact(t))


def only_cloned(token, found_by):
    """An exact pattern that matches nothing while its clone pattern does: the compiler left the
    function as a clone only (f$isra$0), and the clone is in the list."""
    return is_exact(token) and any(found_by.get(c) for c in clone_patterns(token))


def check_statement(fpat, tokens, files, allowed, rng, xtensa=False):
    """(problems, used allowances, matched sections) of one statement of the list."""
    lo, hi = rng
    problems, used, hit = [], set(), {}
    found_by = {t: [s for s in files if fnmatch.fnmatchcase(s[0], t)] for t in tokens}
    for token in tokens:
        found = found_by[token]
        for s in found:
            hit[(s[0], s[1])] = s
            if not lo <= s[1] < hi:
                problems.append(f"{token}: {s[0]} of {s[3]} is at {s[1]:#x}, outside the region "
                                f"{lo:#x}..{hi:#x} (an earlier rule or script placed it)")
        claimed = [t for t in tokens if t != token]
        if is_exact(token) and token.startswith((".text.", ".literal.")):
            problems += clones_left_outside(token, claimed, files, rng)
        if token in allowed:
            used.add(token)
            problems += unneeded_allowance(token, found, tokens, found_by, allowed[token])
        elif not found and not optional(token, tokens) and not only_cloned(token, found_by):
            clones = sorted({s[0] for s in files if s[0].startswith(token.rstrip("*"))})
            hint = f" (only {', '.join(clones[:3])}: a clone is not matched)" if clones else ""
            problems.append(f"{fpat}({token}) matches no input section{hint}: renamed, "
                            f"discarded or inlined away (zsdr-allow {token}: <reason>)")
    if xtensa:
        problems += literals_left_outside(hit, files, rng)
    return problems, used, hit


def unneeded_allowance(token, found, tokens, found_by, reason):
    """Problems of an allowance whose pattern needs none: it matches, or it may match nothing."""
    if found:
        why = f"matches {len(found)} input section(s)"
    elif optional(token, tokens):
        why = "may match nothing (a literal or clone pattern)"
    elif only_cloned(token, found_by):
        why = "is satisfied by its clone pattern"
    else:
        return []
    return [f"{token} {why}: drop its zsdr-allow entry ({reason})"]


def literals_left_outside(hit, files, rng):
    """Problems of the Xtensa literals (.literal.f of a matched .text.f of the same object) that
    lie outside the region."""
    lo, hi = rng
    problems = []
    for name, _, _, obj in list(hit.values()):
        if not name.startswith(".text."):
            continue
        literal = ".literal." + name[len(".text."):]
        problems += [f"{literal} of {obj} is the literal of {name} and lies outside the region at "
                     f"{s[1]:#x}: add {literal}" for s in files
                     if s[0] == literal and s[3] == obj and not lo <= s[1] < hi
                     and (s[0], s[1]) not in hit]  # a claimed one is reported as outside
    return problems


def clones_left_outside(token, claimed, files, rng):
    """Problems of the clones of an exact pattern that lie outside the region unclaimed."""
    lo, hi = rng
    problems = []
    for s in files:
        if (s[0].startswith((token + ".", token + "$"))
                and CLONE_SEP.fullmatch(s[0][len(token):])
                and not lo <= s[1] < hi
                and not any(fnmatch.fnmatchcase(s[0], t) for t in claimed)):
            problems.append(f"{s[0]} of {s[3]} is a clone of {token} left outside the region at "
                            f"{s[1]:#x}: add {token}.* (Xtensa: {token}$*)")
    return problems


def check(text, inputs, rng, budget=None, xtensa=False):
    """(problems, stats) of a list against the map's input sections and the region's (low, high).
    xtensa: the literals of a matched function must lie in the region too (the list names them).
    stats: {"sections", "functions", "bytes"} of the input sections the patterns matched."""
    statements, allowed = parse_list(text)
    problems, used, hit = [], set(), {}
    for fpat, tokens in statements:
        files = [s for s in inputs if fnmatch.fnmatchcase(object_key(s[3]), fpat)]
        more, more_used, more_hit = check_statement(fpat, tokens, files, allowed, rng, xtensa)
        problems += more
        used |= more_used
        hit.update(more_hit)
    for token in sorted(set(allowed) - used):
        problems.append(f"zsdr-allow {token}: no such pattern in the list")
    total = sum(s[2] for s in hit.values())
    if budget is not None and total > budget:
        problems.append(f"{total} B are over the budget of {budget} B")
    stats = {"sections": len(hit), "functions": sum(1 for n, _ in hit if n.startswith(".text")),
             "bytes": total}
    return problems, stats


def check_files(elf, map_path, list_path, region, budget=None):
    text = Path(list_path).read_text()
    try:
        rng = region_range(elf, region)
        xtensa = executable_sections(elf)[1]
        return check(text, map_inputs(Path(map_path).read_text(errors="replace")), rng, budget,
                     xtensa)
    except ValueError as e:
        return [str(e)], {"sections": 0, "functions": 0, "bytes": 0}


def summary(name, region, stats, budget):
    room = f" of {budget} B" if budget is not None else ""
    return f"{name}: {region}, {stats['functions']} functions, {stats['bytes']} B{room}"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("elf")
    ap.add_argument("map")
    ap.add_argument("list")
    ap.add_argument("--region", required=True, choices=REGIONS)
    ap.add_argument("--budget", type=int)
    args = ap.parse_args()
    problems, stats = check_files(args.elf, args.map, args.list, args.region, args.budget)
    name = Path(args.list).name
    if problems:
        print(f"{name}: placement of foreign code failed ({args.region}):", file=sys.stderr)
        for p in problems:
            print(f"  {p}", file=sys.stderr)
        return 1
    print("PASS " + summary(name, args.region, stats, args.budget))
    return 0


if __name__ == "__main__":
    sys.exit(main())
