#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare two object files, or two directories of them, per function by instruction count.

    obj_ab.py <base.o> <branch.o> [options]
    obj_ab.py <base dir> <branch dir> [options]

Method: compile one source file twice with its compile_commands.json command, once at the base and
once on the branch, and compare the two objects. objdump -d lists every function; the tool counts
its instructions and prints each function whose count changed. A directory pair compares the .o
files that both hold, by their path below the directory. Exit 1 when a listed function grew.

Options: --objdump TOOL (default objdump from PATH, for example xtensa-esp32s3-elf-objdump),
--functions REGEX (the hot functions, repeatable or comma separated; default every function);
a function that only appears or disappears does not count as grown. Literal pools (.literal.*) and
symbols without instructions are not functions and are skipped. GCC clones (name.constprop.0,
name.isra.0, name.part.0, name.cold, and the Xtensa spelling name$constprop$0$isra$0) count under their
base name: the instruction counts of all clones of a base name are summed, so a renumbered clone compares
as the same function, and a --functions name matches its clones. A --functions entry that matches no
function in any object only warns on stderr (probably inlined into its caller) and does not fail.
"""

import argparse
import re
import subprocess
import sys
from pathlib import Path

FUNCTION_HEAD = re.compile(r"^[0-9a-fA-F]+ <([^>]+)>:\s*$")
CLONE_SUFFIX = re.compile(r"(?:[.$](?:constprop|isra|part|cold|lto_priv|localalias)(?:[.$]\d+)?)+$")
HEX_ONLY = re.compile(r"^[0-9a-fA-F ]*$")


def is_instruction(line):
    """Whether an objdump -d line is an instruction: 'address:<TAB>bytes<TAB>mnemonic operands'. A line of only
    bytes (the continuation of a long instruction) and the '...' of skipped zeros are not."""
    fields = line.split("\t")
    if len(fields) < 2 or not re.match(r"^\s*[0-9a-fA-F]+:\s*$", fields[0]):
        return False
    if len(fields) == 2:
        return bool(fields[1].strip()) and not HEX_ONLY.match(fields[1]) and fields[1].strip() != "..."
    return bool(fields[2].strip()) and fields[2].strip() != "..."


def parse_objdump(text):
    """{base function name: instruction count} of the text of objdump -d. Clones are summed under their base
    name; literal pools and symbols without instructions are left out."""
    counts, current = {}, None
    for line in text.splitlines():
        head = FUNCTION_HEAD.match(line)
        if head:
            current = None if head.group(1).startswith(".literal.") else base_name(head.group(1))
            if current is not None:
                counts.setdefault(current, 0)
        elif current is not None and is_instruction(line):
            counts[current] += 1
    return {name: count for name, count in counts.items() if count}


def base_name(name):
    """The name without GCC clone suffixes (.constprop.0, .isra.0, .part.0, .cold, $constprop$0, ...)."""
    return CLONE_SUFFIX.sub("", name) or name


def compare(base, branch):
    """[(name, base count or None, branch count or None)] of every function whose count changed, appeared or
    disappeared, sorted by name."""
    names = sorted(set(base) | set(branch))
    return [(name, base.get(name), branch.get(name)) for name in names if base.get(name) != branch.get(name)]


def grown(changes, hot):
    """The changes of a function that matches the REGEX list hot (every function when empty) and has more
    instructions on the branch."""
    patterns = [re.compile(pattern) for pattern in hot]
    return [(name, a, b) for name, a, b in changes
            if a is not None and b is not None and b > a and (not patterns or any(p.search(name) for p in patterns))]


def unmatched(hot, names):
    """The REGEXes of hot that match none of names."""
    return [p for p in hot if not any(re.search(p, name) for name in names)]


def format_change(name, before, after):
    if before is None:
        return f"+ {name}: new, {after} instructions"
    if after is None:
        return f"- {name}: gone, was {before} instructions"
    return f"{'>' if after > before else '<'} {name}: {before} -> {after} ({after - before:+d})"


def disassemble(objdump, path):
    result = subprocess.run([objdump, "-d", str(path)], capture_output=True, text=True, check=True)
    return parse_objdump(result.stdout)


def object_pairs(base, branch):
    """[(label, base path, branch path)] for two files, or for the .o files that two directories both hold."""
    if base.is_file() and branch.is_file():
        return [("", base, branch)]
    both = sorted({p.relative_to(base) for p in base.rglob("*.o")} & {p.relative_to(branch) for p in branch.rglob("*.o")})
    return [(f"{rel.as_posix()}:", base / rel, branch / rel) for rel in both]


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("base", type=Path)
    parser.add_argument("branch", type=Path)
    parser.add_argument("--objdump", default="objdump")
    parser.add_argument("--functions", action="append", default=[])
    args = parser.parse_args(argv)
    hot = [p for entry in args.functions for p in entry.split(",") if p]
    pairs = object_pairs(args.base, args.branch)
    if not pairs:
        print("no object file pair to compare", file=sys.stderr)
        return 2
    grew, seen = 0, set()
    for label, base_path, branch_path in pairs:
        before, after = disassemble(args.objdump, base_path), disassemble(args.objdump, branch_path)
        seen |= set(before) | set(after)
        changes = compare(before, after)
        grew += len(grown(changes, hot))
        for name, before, after in changes:
            print(label + format_change(name, before, after))
    missing = unmatched(hot, seen)
    for name in missing:
        print(f"warning: {name}: not in either object: probably inlined into its caller", file=sys.stderr)
    print(f"{grew} listed functions grew, {len(missing)} listed not found", file=sys.stderr)
    return 1 if grew else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
