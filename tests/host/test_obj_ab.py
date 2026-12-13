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


def test_literal_pools_and_empty_symbols_are_skipped():
    text = ("00000000 <.literal.capture_open>:\n   0:\t00000000 \t.word 0x0\n\n"
            "00000000 <data_only>:\n   0:\t...\n\n00000000 <f>:\n   0:\tf00d    \tret.n\n")
    assert obj_ab.parse_objdump(text) == {"f": 1}


def test_clone_suffixes_of_both_spellings_give_the_base_name():
    for name in ("run_stop$constprop$0", "run_stop.constprop.3", "run_stop.cold", "run_stop.part.0.isra.1"):
        assert obj_ab.base_name(name) == "run_stop"
    assert obj_ab.base_name("k_mutex_unlock$constprop$0$isra$0") == "k_mutex_unlock"
    assert obj_ab.base_name("constprop_helper") == "constprop_helper"


def test_renumbered_clones_compare_as_one_function_and_match_listed_names():
    a = "00000000 <run_stop$constprop$0>:\n   0:\tf00d    \tret.n\n"
    b = "00000000 <run_stop$constprop$1>:\n   0:\tf00d    \tret.n\n   2:\tf00d    \tret.n\n"
    changes = obj_ab.compare(obj_ab.parse_objdump(a), obj_ab.parse_objdump(b))
    assert changes == [("run_stop", 1, 2)]
    assert obj_ab.grown(changes, ["^run_stop$"]) == changes


def test_listed_name_in_no_object_is_reported_unmatched():
    assert obj_ab.unmatched(["^run$", "^inlined$"], {"run", "helper"}) == ["^inlined$"]


def test_main_warns_for_missing_listed_name_without_failing(tmp_path, capsys):
    (tmp_path / "a.o").write_text("")
    (tmp_path / "b.o").write_text("")
    fake = tmp_path / "od"
    fake.write_text("#!/bin/sh\ncat <<'X'\n00000000 <run>:\n   0:\tf00d    \tret.n\nX\n")
    fake.chmod(0o755)
    code = obj_ab.main([str(tmp_path / "a.o"), str(tmp_path / "b.o"), "--objdump", str(fake), "--functions", "run,gone"])
    err = capsys.readouterr().err
    assert code == 0
    assert "gone: not in either object: probably inlined into its caller" in err
    assert "1 listed not found" in err
