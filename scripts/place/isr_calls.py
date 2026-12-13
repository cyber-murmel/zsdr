#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Calls from the repository's code in IRAM into the flash, across files and through the kernel.

    isr_calls.py <zephyr.elf or a build directory> [--sources compile_commands.json] [--allow FILE]
                 [--objdump TOOL] [--blind]

The roots are the functions the repository's sources tag as code (ZSDR_CODE() and its wrappers, found as
place_report.py finds them) that the image places in IRAM. From each root the script follows every direct call and
tail jump through any code in IRAM: other files, the kernel, the libraries. A call whose target is in a flash text
section is a finding, reported as the path root>...>caller>callee. A target in the ROM (an address in no section) or
in IRAM is fine.

Direct means: RISC-V jal, j, jalr with a target the disassembler resolved (the auipc pair); Xtensa call0/4/8/12 and
j; and Xtensa callx and jx through a register that an l32r in the same function loaded from a literal (the call
-mlongcalls makes), the literal's word read from the ELF. Other jumps and calls through a register (function pointers,
jump tables) cannot be followed: they are a blind spot, counted and, with --blind, listed. The Xtensa forms are tested
on synthetic listings only; no Xtensa image has been walked.

The allowlist (tests/host/data/isr_calls_allow.tsv, columns root, caller, callee, reason, tab separated; clone
suffixes such as .constprop.0 are removed from the names) takes one edge reached from one root out of the findings: a
new root that reaches the edge is a finding. An entry whose root is in the image but that no path from that root
reaches is stale and fails the check, like an entry of code_rules_allow.tsv. Exit status 1: a finding that is not
allowed, or a stale entry; 2: the image cannot be read (a wrong objdump). An image without IRAM code is skipped.
"""

import argparse
import bisect
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import place_report  # noqa: E402
from obj_ab import FUNCTION_HEAD, is_instruction  # noqa: E402

REPO = Path(__file__).resolve().parents[2]
DEFAULT_ALLOW = REPO / "tests/host/data/isr_calls_allow.tsv"
base_name = place_report.strip_clone

# Mnemonics that jump or call to an address: RISC-V (also compressed) and Xtensa.
DIRECT = {"jal", "c.jal", "j", "c.j", "call", "tail", "call0", "call4", "call8", "call12"}
# Through a register. A RISC-V jalr or jr with a comment naming its target is direct (the auipc pair).
REGISTER = {"jalr", "c.jalr", "jr", "c.jr", "callx0", "callx4", "callx8", "callx12", "jx"}
XTENSA_REGISTER = {"callx0", "callx4", "callx8", "callx12", "jx"}
TARGET = re.compile(r"(?:^|[,\s])([0-9a-f]+)(?:\s+<[^>]*>)?\s*$")
COMMENT_TARGET = re.compile(r"#\s*([0-9a-f]+)\b")
LITERAL_LOAD = re.compile(r"^(a\d+),\s*([0-9a-f]+)\b")


class ToolError(Exception):
    """The image cannot be read with the tool at hand."""


class Func:
    """One function of a disassembly: its start, the direct targets it calls or jumps to and its indirect sites."""

    def __init__(self, name, addr):
        self.name = name
        self.addr = addr
        self.calls = []
        self.indirect = []


def decode(line):
    """(address, mnemonic, operands) of an instruction line of objdump -d, or None."""
    if not is_instruction(line):
        return None
    fields = line.split("\t")
    addr = int(fields[0].strip().rstrip(":"), 16)
    rest = " ".join(fields[2:]) if len(fields) > 2 else fields[1]
    parts = rest.split(None, 1)
    return addr, parts[0], parts[1].strip() if len(parts) > 1 else ""


def direct_target(mnemonic, operands):
    """The address a call or jump goes to, or None when it goes through a register."""
    if "#" in operands:
        found = COMMENT_TARGET.search(operands)
        return int(found.group(1), 16) if found else None
    if mnemonic in DIRECT:
        found = TARGET.search(operands)
        return int(found.group(1), 16) if found else None
    return None


class LoadedLiterals:
    """The Xtensa registers an l32r loaded in the current function: {register: address of the literal}."""

    def __init__(self, read_word):
        self.read_word = read_word
        self.loaded = {}

    def reset(self):
        self.loaded.clear()

    def note(self, mnemonic, operands):
        """Follow one instruction: an l32r loads a register, another write to it forgets the literal."""
        load = LITERAL_LOAD.match(operands) if mnemonic == "l32r" else None
        if load:
            self.loaded[load.group(1)] = int(load.group(2), 16)
        elif mnemonic not in XTENSA_REGISTER:
            self.loaded.pop(operands.split(",")[0].strip(), None)

    def target_of(self, operands):
        """The address the literal of the register in operands holds, or None."""
        literal = self.loaded.get(operands.strip())
        return self.read_word(literal) if literal is not None and self.read_word else None


def parse_listing(text, read_word=None):
    """[Func] of the text of objdump -d: each function's direct targets and indirect call sites. read_word(address)
    gives the 32 bit word of the image there, for the Xtensa literals."""
    funcs, current = [], None
    literals = LoadedLiterals(read_word)
    for line in text.splitlines():
        head = FUNCTION_HEAD.match(line)
        if head:
            current = None
            literals.reset()
            if not head.group(1).startswith(".literal."):
                current = Func(head.group(1), int(line.split()[0], 16))
                funcs.append(current)
            continue
        ins = decode(line) if current is not None else None
        if ins is None:
            continue
        addr, mnemonic, operands = ins
        if mnemonic in XTENSA_REGISTER:
            target = literals.target_of(operands)
        elif mnemonic in DIRECT or mnemonic in REGISTER:
            target = direct_target(mnemonic, operands)
        else:
            literals.note(mnemonic, operands)
            continue
        if target is not None:
            current.calls.append(target)
        elif mnemonic in REGISTER and not (mnemonic in ("jr", "c.jr") and operands.startswith(("ra", "x1"))):
            current.indirect.append(f"{addr:x}: {mnemonic} {operands}")
    return funcs


class Image:
    """The sections and function symbols of an image: what a target address is, and the function it lies in."""

    def __init__(self, secs, syms):
        """secs: (name, address, size); syms: (name, address, size)."""
        self.secs = [s for s in secs if not place_report.is_dummy(s[0])]
        self.syms = sorted(syms, key=lambda s: (s[1], s[0]))
        self.starts = [s[1] for s in self.syms]

    def region(self, addr):
        """'IRAM', 'flash code', another region's name, or None: no section holds it (the ROM)."""
        for name, start, size in self.secs:
            if start <= addr < start + size:
                return place_report.region_of(name)
        return None

    def func_at(self, addr):
        """(name, start) of the symbol that holds addr, or the bare address."""
        i = bisect.bisect_right(self.starts, addr) - 1
        while i >= 0:
            name, start, size = self.syms[i]
            if start <= addr < start + max(size, 1):
                return name, start
            if start + size <= addr and size:
                break
            i -= 1
        return f"{addr:#x}", addr

    def iram_sections(self):
        return [n for n, _, _ in self.secs if place_report.region_of(n) == "IRAM"]


def reach(by_addr, image, root_addr):
    """(findings, indirect, walked) from one root: findings (path, caller, callee) with the shortest path of names
    root>...>caller>callee, indirect {function: [sites]}, walked the number of functions followed."""
    parent = {root_addr: None}
    order = [root_addr]
    findings, indirect, seen = [], {}, set()
    for addr in order:  # breadth first, order grows while it is walked
        func = by_addr[addr]
        if func.indirect:
            indirect[base_name(func.name)] = func.indirect
        for target in func.calls:
            region = image.region(target)
            callee, start = image.func_at(target)
            if region in ("flash code", "hot block"):
                edge = (base_name(func.name), base_name(callee))
                if edge not in seen:
                    seen.add(edge)
                    findings.append((path_to(by_addr, parent, addr) + ">" + edge[1], *edge))
            elif region is not None and start != addr and start in by_addr and start not in parent:
                parent[start] = addr
                order.append(start)
    return findings, indirect, len(order)


def path_to(by_addr, parent, addr):
    chain = []
    while addr is not None:
        chain.append(base_name(by_addr[addr].name))
        addr = parent[addr]
    return ">".join(reversed(chain))


def walk(funcs, image, roots):
    """(findings, indirect, walked) of all roots ([(name, address)]): each finding (root, path, caller, callee)."""
    by_addr = {f.addr: f for f in funcs}
    findings, indirect, walked = [], {}, set()
    for name, addr in roots:
        if addr not in by_addr:
            continue
        root_findings, root_indirect, count = reach(by_addr, image, addr)
        findings += [(base_name(name), *f) for f in root_findings]
        indirect.update(root_indirect)
        walked.add(addr)
    return findings, indirect, len(walked)


def read_allowlist(text):
    """{(root, caller, callee): reason}; '#' starts a comment line, columns are tab separated."""
    allowed = {}
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) != 4 or not all(c.strip() for c in cols):
            raise ValueError(f"allowlist line {number}: want root, caller, callee and reason, tab separated")
        allowed[tuple(c.strip() for c in cols[:3])] = cols[3].strip()
    return allowed


def judge(findings, allowed, root_names):
    """(unallowed finding paths, stale entries): an entry is stale when its root is one of root_names and no path
    from that root reaches its edge."""
    edges = {(root, caller, callee) for root, _, caller, callee in findings}
    bad = [path for root, path, caller, callee in findings if (root, caller, callee) not in allowed]
    stale = sorted(e for e in allowed if e not in edges and e[0] in root_names)
    return bad, stale


def toolchain_objdump(elf):
    """The image's objdump: the build's CMAKE_OBJDUMP, the compiler's neighbour, then $OBJDUMP (the dev shell sets
    it to the host's), objdump."""
    cache = Path(elf).resolve().parent.parent / "CMakeCache.txt"
    if cache.is_file():
        text = cache.read_text(errors="replace")
        for key in ("CMAKE_OBJDUMP", "CMAKE_C_COMPILER"):
            found = re.search(rf"^{key}:\w+=(\S+)", text, re.M)
            if found and Path(found.group(1)).exists():
                tool = found.group(1)
                if key == "CMAKE_C_COMPILER":
                    tool = re.sub(r"gcc(?:-[\d.]+)?$", "objdump", tool)
                if Path(tool).exists():
                    return tool
    return os.environ.get("OBJDUMP") or shutil.which("objdump") or "objdump"


def image_of(elf):
    secs, _ = place_report.load(elf)
    syms = {(s[0], s[3], s[4]) for vs in place_report.symbols_of(elf).values() for s in vs if s[2] == "STT_FUNC"}
    return Image(secs, syms)


class ElfWords:
    """The 32 bit words of an ELF file's loaded sections, by address."""

    def __init__(self, elf_path):
        self.path = elf_path
        self.chunks = None

    def load(self):
        from elftools.elf.constants import SH_FLAGS
        from elftools.elf.elffile import ELFFile

        with open(self.path, "rb") as f:
            elf = ELFFile(f)
            self.chunks = [(s["sh_addr"], s.data()) for s in elf.iter_sections()
                           if s["sh_flags"] & SH_FLAGS.SHF_ALLOC and s["sh_type"] == "SHT_PROGBITS"]

    def __call__(self, addr):
        if self.chunks is None:
            self.load()
        for start, data in self.chunks:
            if start <= addr and addr + 4 <= start + len(data):
                return int.from_bytes(data[addr - start:addr - start + 4], "little")
        return None


def roots_of(elf, cc):
    """[(name, address)] of the code tags of the repository's sources that the image places in IRAM."""
    tags = place_report.resolve(place_report.scan_sources(cc), elf)
    roots = []
    for tag in tags:
        if tag["macro"] == "ZSDR_ASM_SECTION" or tag["cat"] not in place_report.CODE_CATS or tag.get("ext"):
            continue
        roots += [(s[0], s[1]) for s in tag["symbols"] if s[4] == "IRAM"]
    return sorted(set(roots), key=lambda r: r[1])


def disassemble(objdump, elf, image):
    """The text of objdump -d of the IRAM sections only; ToolError when the tool cannot read the image."""
    names = image.iram_sections()
    cmd = [objdump, "-d"] + [a for n in names for a in ("-j", n)] + [str(elf)]
    try:
        result = subprocess.run(cmd, capture_output=True, text=True)
    except OSError as e:
        raise ToolError(f"cannot run {objdump}: {e}") from e
    if result.returncode != 0:
        raise ToolError(f"{objdump} cannot disassemble {elf} (a tool of another architecture?): "
                        f"{result.stderr.strip()}")
    return result.stdout


def check(elf, cc, allowed, objdump, blind=False, out=print):
    """Exit status of the check on one image."""
    image = image_of(elf)
    if not image.iram_sections():
        out("isr_calls: the image has no IRAM section, nothing to check")
        return 0
    roots = roots_of(elf, cc)
    funcs = parse_listing(disassemble(objdump, elf, image), ElfWords(elf))
    findings, indirect, walked = walk(funcs, image, roots)
    if roots and not walked:
        raise ToolError(f"none of the {len(roots)} roots is in the disassembly of {objdump}")
    bad, stale = judge(findings, allowed, {base_name(n) for n, _ in roots})
    out(f"isr_calls: {len(roots)} roots in IRAM, {len(findings)} calls into the flash "
        f"({len(findings) - len(bad)} allowed), {sum(map(len, indirect.values()))} indirect call sites "
        f"in {len(indirect)} functions (not followed)")
    for path in bad:
        out(f"FLASH CALL from IRAM: {path}")
    for root, caller, callee in stale:
        out(f"STALE allowlist entry, root {root} reaches no such call: {caller}>{callee}")
    if blind:
        for name, sites in sorted(indirect.items()):
            out(f"indirect in {name}: " + "; ".join(sites))
    return 1 if bad or stale else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("build")
    ap.add_argument("--sources")
    ap.add_argument("--allow", default=str(DEFAULT_ALLOW))
    ap.add_argument("--objdump")
    ap.add_argument("--blind", action="store_true", help="list the indirect call sites")
    args = ap.parse_args(argv)
    elf = place_report.find_elf(args.build)
    cc = Path(args.sources) if args.sources else elf.parent.parent / "compile_commands.json"
    allow = Path(args.allow)
    allowed = read_allowlist(allow.read_text()) if allow.is_file() else {}
    try:
        return check(elf, cc, allowed, args.objdump or toolchain_objdump(elf), args.blind)
    except ToolError as e:
        print(f"isr_calls.py: error: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
