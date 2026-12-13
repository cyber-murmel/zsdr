# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/place/isr_calls.py: calls from IRAM into the flash, on synthetic listings and on a host built ELF."""

import platform
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO, load

isr_calls = load("scripts/place/isr_calls.py")

IRAM, FLASH = 0x2F000000, 0x40000000
SECTIONS = [(".iram0.text", IRAM, 0x1000), (".flash.text", FLASH, 0x1000)]
SYMBOLS = [("root", IRAM, 0x20), ("mid", IRAM + 0x20, 0x20), ("leaf", IRAM + 0x40, 0x20),
           ("far.constprop.0", FLASH, 0x20), ("rom_user", IRAM + 0x60, 0x20)]
IMAGE = isr_calls.Image(SECTIONS, SYMBOLS)

LISTING = textwrap.dedent("""\
    2f000000 <root>:
    2f000000:\t1141                \tc.addi\tsp,-16
    2f000002:\t0000f0ef            \tjal\tra,2f000020 <mid>
    2f000006:\t8082                \tc.jr\tra
    2f000020 <mid>:
    2f000020:\t0000f0ef            \tjal\tra,2f000040 <leaf>
    2f000024:\t00000097            \tauipc\tra,0x0
    2f000028:\t000080e7            \tjalr\t-8(ra) # 40000000 <far.constprop.0>
    2f00002c:\t9782                \tc.jalr\ta5
    2f000040 <leaf>:
    2f000040:\t0000006f            \tj\t2f8004a0
    2f000044:\t0000006f            \tj\t2f000044 <leaf+0x4>
    2f000048:\t8782                \tc.jr\ta5
    2f000060 <rom_user>:
    2f000060:\t0000f0ef            \tjal\tra,40000000 <far.constprop.0>
    """)


def test_listing_parser_finds_direct_targets_and_indirect_sites():
    funcs = {f.name: f for f in isr_calls.parse_listing(LISTING)}
    assert funcs["root"].calls == [IRAM + 0x20]
    assert funcs["mid"].calls == [IRAM + 0x40, FLASH]
    assert funcs["leaf"].calls == [0x2F8004A0, IRAM + 0x44]
    assert funcs["root"].indirect == []  # c.jr ra is the return
    assert funcs["mid"].indirect == ["2f00002c: c.jalr a5"]
    assert funcs["leaf"].indirect == ["2f000048: c.jr a5"]


def test_walk_reports_the_path_and_leaves_out_rom_and_unreached_code():
    funcs = isr_calls.parse_listing(LISTING)
    findings, indirect, walked = isr_calls.walk(funcs, IMAGE, [("root", IRAM)])
    assert findings == [("root", "root>mid>far", "mid", "far")]
    assert sorted(indirect) == ["leaf", "mid"]
    assert walked == 1
    assert all("rom_user" not in f[1] for f in findings)  # no root reaches it


def test_each_root_has_its_own_findings():
    funcs = isr_calls.parse_listing(LISTING)
    findings, _, _ = isr_calls.walk(funcs, IMAGE, [("root", IRAM), ("mid", IRAM + 0x20)])
    assert findings == [("root", "root>mid>far", "mid", "far"), ("mid", "mid>far", "mid", "far")]


def test_allowlist_is_scoped_to_the_root_and_stale_entries_fail():
    findings = [("root", "root>mid>far", "mid", "far"), ("other", "other>mid>far", "mid", "far")]
    allowed = isr_calls.read_allowlist("# c\nroot\tmid\tfar\ta reason\nroot\tmid\tgone\tstale\n"
                                       "elsewhere\tx\ty\tanother image\n")
    bad, stale = isr_calls.judge(findings, allowed, {"root", "other"})
    assert bad == ["other>mid>far"]  # a new root that reaches an allowed edge is a finding
    assert stale == [("root", "mid", "gone")]
    bad, stale = isr_calls.judge(findings[:1], {}, {"root"})
    assert bad == ["root>mid>far"] and stale == []


def test_allowlist_text_is_parsed_strictly():
    for text in ("a\tb\tc\n", "a\tb\tc\t\n", "a b c d\n", "a\tb\t\td\n"):
        with pytest.raises(ValueError):
            isr_calls.read_allowlist(text)


XTENSA = textwrap.dedent("""\
    40080000 <wrap>:
    40080000:\t004136            \tentry\ta1, 32
    40080003:\t0000a1            \tl32r\ta8, 40070000 <lit>
    40080006:\t0008e0            \tcallx8\ta8
    40080009:\t0000a1            \tl32r\ta9, 40070004 <lit+0x4>
    4008000c:\t00f0ad            \tmovi.n\ta9, 1
    4008000e:\t0009e0            \tcallx8\ta9
    40080011:\t0000a1            \tl32r\ta10, 40070008 <lit+0x8>
    40080014:\t000ae0            \tcallx8\ta10
    40080017:\t0000a1            \tcall8\t40090000 <helper>
    """)


def test_xtensa_longcall_through_an_l32r_literal_is_direct():
    words = {0x40070000: 0x400D0000, 0x40070004: 0x400D0100}
    funcs = isr_calls.parse_listing(XTENSA, words.get)
    assert funcs[0].calls == [0x400D0000, 0x40090000]
    assert [site.split(": ")[1] for site in funcs[0].indirect] == ["callx8 a9", "callx8 a10"]


def test_the_repository_allowlist_parses():
    allow = REPO / "tests/host/data/isr_calls_allow.tsv"
    assert isr_calls.read_allowlist(allow.read_text()) is not None


def test_converted_apps_exist():
    lines = (REPO / "lib/zsdr/place/isr_calls_converted.txt").read_text().splitlines()
    names = [line for line in lines if line and not line.startswith("#")]
    assert names and all((REPO / "apps" / n).is_dir() for n in names)


CC = shutil.which("cc") or shutil.which("gcc")
OBJDUMP = shutil.which("objdump")


@pytest.mark.skipif(CC is None or OBJDUMP is None or platform.machine() not in ("x86_64", "AMD64"),
                    reason="needs a host C compiler, objdump and an x86_64 host (call mnemonic)")
def test_host_elf_flash_call_found_through_a_second_file(tmp_path):
    (tmp_path / "a.c").write_text(textwrap.dedent("""\
        int helper(int x);
        __attribute__((noinline, section(".iram0.text"))) int mid(int x) { return helper(x) + 1; }
        __attribute__((noinline, section(".iram0.text"))) int root(int x) { return mid(x) * 2; }
        int main(int c, char **v) { return root(c); }
        """))
    (tmp_path / "b.c").write_text("__attribute__((noinline)) int helper(int x) { return x ^ 5; }\n")
    elf = tmp_path / "t.elf"
    subprocess.run([CC, "-O1", "-no-pie", "-fno-pie", "-fno-inline", "-o", str(elf), str(tmp_path / "a.c"),
                    str(tmp_path / "b.c")], check=True)
    image = isr_calls.image_of(elf)
    root = next(s for s in image.syms if s[0] == "root")
    funcs = isr_calls.parse_listing(isr_calls.disassemble(OBJDUMP, elf, image))
    findings, _, _ = isr_calls.walk(funcs, image, [("root", root[1])])
    assert [f[1] for f in findings] == ["root>mid>helper"]
    assert isr_calls.ElfWords(elf)(root[1]) is not None  # the literal reader finds the code
