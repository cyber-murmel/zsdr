# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/place/obj_ab.py: the per-function instruction count of objdump -d text, on canned output."""

from conftest import load

obj_ab = load("scripts/place/obj_ab.py")

BASE = """
base.o:     file format elf32-xtensa-le

Disassembly of section .text.run:

00000000 <run>:
   0:\t004136  \tentry\ta1, 32
   3:\t0020c0  \tmemw
   6:\tf03d    \tnop.n
   8:\t...
   9:\tf00d    \tret.n

Disassembly of section .text.helper:

00000000 <helper>:
   0:\t004136  \tentry\ta1, 16
   3:\tf00d    \tret.n
"""

BRANCH = BASE.replace("   6:\tf03d    \tnop.n\n", "   6:\tf03d    \tnop.n\n   7:\tf03d    \tnop.n\n") + """
00000000 <extra>:
   0:\tf00d    \tret.n
"""


def test_instructions_are_counted_per_function():
    assert obj_ab.parse_objdump(BASE) == {"run": 4, "helper": 2}


def test_dots_and_byte_continuations_are_not_instructions():
    text = "00000000 <f>:\n   0:\t48 8b 05 00 00 00 00 \tmov    0x0(%rip),%rax\n   7:\t00 00 00\n   a:\t...\n   b:\tc3  \tret\n"
    assert obj_ab.parse_objdump(text) == {"f": 2}
    assert obj_ab.is_instruction("   4:\tc3\tret")
    assert not obj_ab.is_instruction("   4:\tc3 90")


def test_changes_list_grown_new_and_gone_functions():
    changes = obj_ab.compare(obj_ab.parse_objdump(BASE), obj_ab.parse_objdump(BRANCH))
    assert changes == [("extra", None, 1), ("run", 4, 5)]
    assert obj_ab.compare({"a": 1}, {"a": 1}) == []
    assert obj_ab.compare({"a": 1}, {}) == [("a", 1, None)]


def test_only_listed_functions_that_grew_fail():
    changes = [("run", 4, 5), ("helper", 3, 2), ("cold_init", 1, 9), ("new", None, 3)]
    assert obj_ab.grown(changes, []) == [("run", 4, 5), ("cold_init", 1, 9)]
    assert obj_ab.grown(changes, ["^run$"]) == [("run", 4, 5)]
    assert obj_ab.grown(changes, ["^helper$", "^new$"]) == []


def test_changes_are_formatted():
    assert obj_ab.format_change("run", 4, 5) == "> run: 4 -> 5 (+1)"
    assert obj_ab.format_change("run", 5, 4) == "< run: 5 -> 4 (-1)"
    assert obj_ab.format_change("run", None, 2) == "+ run: new, 2 instructions"
    assert obj_ab.format_change("run", 2, None) == "- run: gone, was 2 instructions"
