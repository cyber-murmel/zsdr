# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/place/foreign.py and lib/zsdr/foreign.cmake: the lists of foreign code that
zsdr_place_foreign() places, and the checks that fail the build (a pattern that matches nothing, a
section outside the region, a clone left in flash, a stale allowance, a budget overrun)."""

import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO, load

foreign = load("scripts/place/foreign.py")
hot_text = load("scripts/place/hot_text.py")

IRAM, FLASH = 0x2F000000, 0x42000000
RANGE = (IRAM, IRAM + 0x1000)

# A linker map keeps one space before each input section: no dedent.
MAP = """\
Discarded input sections

 .text.gone     0x0000000000000000       0x20 app/libapp.a(x.c.obj)

Linker script and memory map

 .text.f_one    0x000000002f000100       0x40 zephyr/libzephyr.a(a.c.obj)
 .text.f_two    0x000000002f000200       0x40 zephyr/libzephyr.a(a.c.obj)
 .text.f_kick_1
                0x000000002f000300       0x20 zephyr/libzephyr.a(a.c.obj)
 .rodata.tab_x  0x000000002f000400       0x10 zephyr/libzephyr.a(a.c.obj)
 .text.f_two.isra.0
                0x000000002f000500       0x10 zephyr/libzephyr.a(a.c.obj)
 .text.unlikely.f_two
                0x0000000042000900       0x10 zephyr/libzephyr.a(a.c.obj)
 .text.f_far    0x0000000042001000       0x40 zephyr/libzephyr.a(a.c.obj)
 .text.other    0x0000000042002000       0x40 zephyr/libzephyr.a(b.c.obj)
"""
LIST = "*libzephyr.a:a.c.obj(.text.f_one .text.f_two .text.f_kick*)\n"


def run(text, map_text=MAP, rng=RANGE, budget=None):
    return foreign.check(text, foreign.map_inputs(map_text), rng, budget)


def test_a_list_that_matches_passes_and_is_counted():
    problems, stats = run(LIST)
    assert problems == []
    assert stats == {"sections": 3, "functions": 3, "bytes": 0x40 + 0x40 + 0x20}


def test_the_map_leaves_out_what_the_linker_discarded():
    names = [s[0] for s in foreign.map_inputs(MAP)]
    assert ".text.gone" not in names and ".text.f_kick_1" in names


def test_a_pattern_that_matches_nothing_fails():
    problems, _ = run("*libzephyr.a:a.c.obj(.text.f_one .text.f_renamed)\n")
    assert len(problems) == 1 and "(.text.f_renamed) matches no input section" in problems[0]
    # a pattern of another object does not count either
    problems, _ = run("*libzephyr.a:b.c.obj(.text.f_one)\n")
    assert len(problems) == 1


def test_a_discarded_section_matches_nothing():
    problems, _ = run("*libapp.a:x.c.obj(.text.gone)\n")
    assert len(problems) == 1


def test_a_function_in_flash_fails():
    problems, _ = run("*libzephyr.a:a.c.obj(.text.f_far)\n")
    assert len(problems) == 1 and "outside the region" in problems[0]


def test_a_clone_left_in_flash_fails_and_the_clone_pattern_is_optional():
    far = MAP.replace("0x000000002f000500", "0x0000000042000500")
    problems, _ = run(LIST, far)
    assert len(problems) == 1 and ".text.f_two.isra.0" in problems[0] and "add .text.f_two.*" in problems[0]
    # claimed by a clone pattern: it must then be in the region
    assert run(LIST.replace(".text.f_two", ".text.f_two .text.f_two.*"), far)[0] != []
    assert run(LIST.replace(".text.f_two", ".text.f_two .text.f_two.*"))[0] == []
    # a clone pattern with no clone is fine; the unlikely part in flash is none of the check's
    assert run("*libzephyr.a:a.c.obj(.text.f_one .text.f_one.* .text.f_one$*)\n")[0] == []
    assert run(LIST, MAP.replace("f_two.isra.0", "f_two.cold"))[0] == []


def test_a_rodata_pattern_counts_and_must_match():
    assert run("*(.rodata.tab_*)\n")[0] == []
    problems, _ = run("*(.rodata.nothing_*)\n")
    assert len(problems) == 1


def test_a_wildcard_function_pattern_must_match():
    problems, _ = run("*libzephyr.a:a.c.obj(.text.f_none*)\n")
    assert len(problems) == 1


def test_literal_patterns_may_match_nothing():
    assert run("*libzephyr.a:a.c.obj(.literal.f_one .literal.f_one$* .text.f_one)\n")[0] == []


def test_an_allowed_entry_excuses_a_pattern_without_a_section():
    text = "/* zsdr-allow .text.f_inl: inlined into f_one */\n*libzephyr.a:a.c.obj(.text.f_one .text.f_inl)\n"
    assert run(text)[0] == []


def test_an_allowed_entry_that_is_not_needed_fails():
    text = "/* zsdr-allow .text.f_two: inlined into f_one */\n" + LIST
    problems, _ = run(text)
    assert len(problems) == 1 and "drop its zsdr-allow entry" in problems[0]
    problems, _ = run("/* zsdr-allow .text.nope: reason */\n" + LIST)
    assert len(problems) == 1 and "no such pattern" in problems[0]


def test_over_budget_fails():
    assert run(LIST, budget=0xA0)[0] == []
    problems, _ = run(LIST, budget=0x9F)
    assert len(problems) == 1 and "over the budget of 159 B" in problems[0]


def test_nested_parentheses_are_refused():
    with pytest.raises(ValueError):
        foreign.parse_list("KEEP(*(.text.f))\n")


def test_comments_inside_a_statement_are_skipped():
    statements, _ = foreign.parse_list("*a.o(.text.x /* .text.not_a_pattern */\n\t.text.y)\n")
    assert statements == [("*a.o", [".text.x", ".text.y"])]


def test_the_object_key_is_what_the_linker_script_matches():
    assert foreign.object_key("zephyr/libzephyr.a(a.c.obj)") == "zephyr/libzephyr.a:a.c.obj"
    assert foreign.object_key("app/CMakeFiles/app.dir/x.c.obj") == "app/CMakeFiles/app.dir/x.c.obj"


XTENSA = [(".iram0.vectors", 0x40370000, 0x400), (".iram0.text", 0x40370400, 0x8000),
          (".flash.text", 0x42000020, 0x20000), (".iram0.text_dummy", 0x40370400, 0x8000)]
RISCV = [(".iram0.text", 0x2F000000, 0x1000), (".flash.text", 0x42000000, 0x40000)]


def test_code_ranges_from_the_sections():
    assert foreign.code_ranges(XTENSA) == {"IRAM": (0x40370000, 0x40378400),
                                           "flash": (0x42000020, 0x42020020)}
    assert foreign.code_ranges(RISCV) == {"IRAM": (0x2F000000, 0x2F001000),
                                          "flash": (0x42000000, 0x42040000)}


@pytest.mark.skipif(shutil.which("cc") is None, reason="no host C compiler")
def test_the_elf_file_gives_its_sections_and_architecture(tmp_path):
    (tmp_path / "a.c").write_text("void _start(void) {}\n")
    subprocess.run(["cc", "-nostdlib", "-static", "-o", str(tmp_path / "a"), str(tmp_path / "a.c")],
                   check=True, capture_output=True)
    secs, xtensa = foreign.executable_sections(tmp_path / "a")
    assert not xtensa and ".text" in [s[0] for s in secs]
    assert "flash" in foreign.code_ranges(secs)


def test_hot_text_statements_for_both_architectures():
    obj = {"f": "app/libapp.a(x.c.obj)"}
    assert hot_text.statements(["f"], obj.get) == [
        "    *libapp.a:x.c.obj(", "        .literal.f .literal.f$*", "        .text.f .text.f$*)"]
    obj = {"f.constprop.0": "app/libapp.a(x.c.obj)"}
    assert hot_text.statements(["f.constprop.0"], obj.get, xtensa=False) == [
        "    *libapp.a:x.c.obj(", "        .text.f .text.f.*)"]


def test_hot_text_list_passes_the_check_it_is_written_for():
    obj = {"f": "zephyr/libzephyr.a(a.c.obj)", "f_one": "zephyr/libzephyr.a(a.c.obj)"}
    text = "\n".join(hot_text.statements(["f_one"], obj.get, xtensa=False)) + "\n"
    assert run(text)[0] == []


CMAKE = shutil.which("cmake")


def cmake_script(tmp_path, body):
    """Run a CMake script with lib/zsdr/foreign.cmake and stubs of what Zephyr provides."""
    script = tmp_path / "t.cmake"
    script.write_text(textwrap.dedent(f"""\
        set(SOC_LINKER_SCRIPT "{tmp_path}/soc.ld")
        set(CONFIG_KERNEL_BIN_NAME zephyr)
        set(PYTHON_EXECUTABLE python3)
        function(zephyr_linker_sources location)
          set_property(GLOBAL APPEND PROPERTY sources "${{location}}:${{ARGN}}")
        endfunction()
        include("{REPO}/lib/zsdr/foreign.cmake")
        """) + textwrap.dedent(body))
    (tmp_path / "soc.ld").write_text("#include <snippets-ramfunc-section.ld>\n")
    r = subprocess.run([CMAKE, f"-DZEPHYR_BINARY_DIR={tmp_path}", "-P", str(script)],
                       capture_output=True, text=True)
    return r.returncode, " ".join((r.stdout + r.stderr).split())  # CMake wraps its messages


@pytest.mark.skipif(CMAKE is None, reason="no cmake")
def test_cmake_refuses_a_region_that_does_not_exist(tmp_path):
    (tmp_path / "l.ld").write_text("*(.text.x)\n")
    code, out = cmake_script(tmp_path, f'zsdr_place_foreign(ZSDR_DRAM "{tmp_path}/l.ld")\n')
    assert code != 0 and "none of ZSDR_IRAM, ZSDR_HOTBLOCK" in out
    code, out = cmake_script(tmp_path, f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/none.ld")\n')
    assert code != 0 and "no " in out


@pytest.mark.skipif(CMAKE is None, reason="no cmake")
def test_cmake_stops_without_the_ramfunc_hook(tmp_path):
    (tmp_path / "l.ld").write_text("*(.text.x)\n")
    code, out = cmake_script(tmp_path, f"""
        file(WRITE "{tmp_path}/soc.ld" "*(.text)")
        zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld")
        """)
    assert code != 0 and "has no RAMFUNC_SECTION hook" in out


@pytest.mark.skipif(CMAKE is None, reason="no cmake")
def test_cmake_takes_several_lists_in_the_order_of_the_calls(tmp_path):
    for name in ("a", "b", "c"):
        (tmp_path / f"{name}.ld").write_text(f"*(.text.{name})\n")
    code, out = cmake_script(tmp_path, f"""
        set(CONFIG_ZSDR_HOT_TEXT y)
        set(CONFIG_ZSDR_HOT_TEXT_BUDGET 4096)
        zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/a.ld" BUDGET 100)
        zsdr_place_foreign(ZSDR_HOTBLOCK "{tmp_path}/b.ld")
        zsdr_place_foreign(ZSDR_HOTBLOCK "{tmp_path}/c.ld" BUDGET 200)
        zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/c.ld")
        get_property(sources GLOBAL PROPERTY sources)
        message(STATUS "sources=${{sources}}")
        """)
    assert code == 0, out
    assert out.count("RAMFUNC_SECTION:") == 2
    text = (tmp_path / "zsdr_hot_text.ld").read_text()
    assert text.index(f'#include "{tmp_path}/b.ld"') < text.index(f'#include "{tmp_path}/c.ld"')
    assert text.count("#include") == 2
    rows = [r.split("\t") for r in (tmp_path / "zsdr_foreign.tsv").read_text().splitlines()]
    assert rows == [["ZSDR_IRAM", "100", f"{tmp_path}/a.ld"],
                    ["ZSDR_HOTBLOCK", "4096", f"{tmp_path}/b.ld"],
                    ["ZSDR_HOTBLOCK", "200", f"{tmp_path}/c.ld"],
                    ["ZSDR_IRAM", "", f"{tmp_path}/c.ld"]]


@pytest.mark.skipif(CMAKE is None, reason="no cmake")
def test_cmake_hot_block_without_the_config_does_nothing(tmp_path):
    (tmp_path / "b.ld").write_text("*(.text.b)\n")
    code, out = cmake_script(tmp_path, f'zsdr_place_foreign(ZSDR_HOTBLOCK "{tmp_path}/b.ld")\n')
    assert code == 0, out
    assert (tmp_path / "zsdr_foreign.tsv").read_text() == ""
    assert not (tmp_path / "zsdr_hot_text.ld").exists()


# Findings of the review of the check

def test_an_allowed_pattern_still_has_its_clones_checked():
    far = MAP.replace("0x000000002f000500", "0x0000000042000500")
    text = "/* zsdr-allow .text.f_inl: inlined into f_one */\n" \
           "*libzephyr.a:a.c.obj(.text.f_one .text.f_inl .text.f_two)\n"
    far = far.replace(" .text.other", " .text.f_inl.isra.0\n                0x0000000042000600"
                      "       0x10 zephyr/libzephyr.a(a.c.obj)\n .text.other")
    problems, _ = run(text, far)
    assert any(".text.f_inl.isra.0" in p and "clone of .text.f_inl" in p for p in problems)


XT_MAP = MAP + (" .literal.f_one  0x0000000042000f00       0x4 zephyr/libzephyr.a(a.c.obj)\n"
                " .literal.f_two  0x000000002f000ff0       0x4 zephyr/libzephyr.a(a.c.obj)\n")


def test_an_xtensa_literal_in_flash_fails_a_riscv_image_has_none_to_check():
    inputs = foreign.map_inputs(XT_MAP)
    problems, _ = foreign.check(LIST, inputs, RANGE, xtensa=True)
    assert len(problems) == 1 and ".literal.f_one" in problems[0] and "add .literal.f_one" in problems[0]
    assert foreign.check(LIST, inputs, RANGE, xtensa=False)[0] == []
    listed = LIST.replace(".text.f_one", ".literal.f_one .text.f_one")
    problems, _ = foreign.check(listed, inputs, RANGE, xtensa=True)
    assert len(problems) == 1 and "outside the region" in problems[0]  # claimed, but in flash
    assert foreign.check(LIST.replace(".text.f_one", ".literal.f_two .text.f_two"), inputs,
                         RANGE, xtensa=True)[0] == []


def test_a_list_without_a_statement_or_with_a_preprocessor_line_is_refused():
    for text in ("", "/* only a comment */\n", "*a.o()\n"):
        with pytest.raises(ValueError, match="no FILE"):
            foreign.parse_list(text)
    with pytest.raises(ValueError, match="line 2: a preprocessor line"):
        foreign.parse_list("*a.o(.text.x)\n#include \"more.ld\"\n")
    with pytest.raises(ValueError, match="preprocessor"):
        foreign.parse_list("  #if CONFIG_X\n*a.o(.text.x)\n#endif\n")
    # a "#" inside a comment is nothing
    assert foreign.parse_list("/*\n# not a directive\n*/\n*a.o(.text.x)\n")[0]


def test_several_allowances_per_comment_each_with_its_reason():
    text = """/*
 * zsdr-allow .text.a: inlined into f_one,
 *   at every call site
 * zsdr-allow .text.b: renamed in the next release
 */
/* zsdr-allow .text.c: one line */
*a.o(.text.x)
"""
    _, allowed = foreign.parse_list(text)
    assert allowed == {".text.a": "inlined into f_one, at every call site",
                       ".text.b": "renamed in the next release", ".text.c": "one line"}


def test_an_allowance_that_is_not_needed_fails():
    # a literal pattern and a clone pattern may match nothing anyway
    text = "/* zsdr-allow .literal.f_one: no literal */\n" \
           "*libzephyr.a:a.c.obj(.text.f_one .literal.f_one)\n"
    problems, _ = run(text)
    assert len(problems) == 1 and "may match nothing" in problems[0]
    text = "/* zsdr-allow .text.f_one.*: no clone */\n" \
           "*libzephyr.a:a.c.obj(.text.f_one .text.f_one.*)\n"
    problems, _ = run(text)
    assert len(problems) == 1 and "may match nothing" in problems[0]
    # an exact pattern its clone pattern satisfies
    only = MAP.replace(" .text.f_one    ", " .text.f_one.isra.0 ")
    assert run("*libzephyr.a:a.c.obj(.text.f_one .text.f_one.*)\n", only)[0] == []
    text = "/* zsdr-allow .text.f_one: only a clone */\n" \
           "*libzephyr.a:a.c.obj(.text.f_one .text.f_one.*)\n"
    problems, _ = run(text, only)
    assert len(problems) == 1 and "satisfied by its clone pattern" in problems[0]


@pytest.mark.parametrize("suffix, clone", [
    (".isra.0", True), (".isra.0.constprop.2", True), (".constprop.1", True), (".part.0", True),
    ("$isra$0", True), (".part.0.cold", False), (".cold", False), (".other", False)])
def test_clone_suffixes_that_count_as_clones(suffix, clone):
    far = MAP.replace(" .text.f_two.isra.0\n", f" .text.f_two{suffix}\n").replace(
        "0x000000002f000500", "0x0000000042000500")
    problems, _ = run(LIST, far)
    assert bool(problems) == clone, problems


def test_the_map_reads_plain_object_files_too():
    text = ("Linker script and memory map\n\n"
            " .text.f        0x000000002f000100       0x40 app/CMakeFiles/app.dir/x.c.obj\n")
    assert foreign.map_inputs(text) == [(".text.f", 0x2F000100, 0x40, "app/CMakeFiles/app.dir/x.c.obj")]
    assert run("*(.text.f)\n", text)[0] == []
    assert run("*x.c.obj(.text.f)\n", text)[0] == []


@pytest.fixture(scope="module")
def host_elf(tmp_path_factory):
    """A host ELF file with an .iram0.text section and the hot block's two symbols."""
    if shutil.which("cc") is None:
        pytest.skip("no host C compiler")
    d = tmp_path_factory.mktemp("elf")
    (d / "a.c").write_text('int __zsdr_hot_text_start, __zsdr_hot_text_end;\n'
                           '__attribute__((section(".iram0.text"))) int iram_fn(void) { return 1; }\n'
                           'void _start(void) {}\n')
    subprocess.run(["cc", "-nostdlib", "-static", "-o", str(d / "a.elf"), str(d / "a.c")],
                   check=True, capture_output=True)
    return d / "a.elf"


def test_region_range_from_the_section_and_the_symbols(host_elf, tmp_path):
    lo, hi = foreign.region_range(host_elf, "ZSDR_IRAM")
    assert 0 < hi - lo <= 16
    lo, hi = foreign.region_range(host_elf, "ZSDR_HOTBLOCK")
    assert abs(hi - lo) == 4  # two ints one after the other, in the linker's order
    nothing = tmp_path / "b.c"
    nothing.write_text("void _start(void) {}\n")
    subprocess.run(["cc", "-nostdlib", "-static", "-o", str(tmp_path / "b"), str(nothing)],
                   check=True, capture_output=True)
    for region, message in (("ZSDR_IRAM", "no .iram0.text"), ("ZSDR_HOTBLOCK", "no hot block")):
        with pytest.raises(ValueError, match=message):
            foreign.region_range(tmp_path / "b", region)


def write_map_for(host_elf, tmp_path, offset=0):
    lo, _ = foreign.region_range(host_elf, "ZSDR_IRAM")
    map_path = host_elf.with_suffix(".map")
    map_path.write_text("Linker script and memory map\n\n"
                        f" .text.iram_fn  {lo + offset:#018x}       0x10 app/libapp.a(a.c.obj)\n")
    return map_path


def test_check_files_and_the_exit_status(host_elf, tmp_path, capsys):
    map_path = write_map_for(host_elf, tmp_path)
    good = tmp_path / "good.ld"
    good.write_text("*libapp.a:a.c.obj(.text.iram_fn)\n")
    bad = tmp_path / "bad.ld"
    bad.write_text("*libapp.a:a.c.obj(.text.iram_fn .text.gone)\n")
    problems, stats = foreign.check_files(host_elf, map_path, good, "ZSDR_IRAM", 0x10)
    assert problems == [] and stats["bytes"] == 0x10
    assert foreign.check_files(host_elf, map_path, good, "ZSDR_IRAM", 0xF)[0] != []
    argv = ["foreign.py", str(host_elf), str(map_path)]
    import sys
    from unittest import mock
    with mock.patch.object(sys, "argv", argv + [str(good), "--region", "ZSDR_IRAM", "--budget", "16"]):
        assert foreign.main() == 0
    assert capsys.readouterr().out.startswith("PASS good.ld: ZSDR_IRAM, 1 functions, 16 B of 16 B")
    with mock.patch.object(sys, "argv", argv + [str(bad), "--region", "ZSDR_IRAM"]):
        assert foreign.main() == 1
    err = capsys.readouterr().err
    assert "bad.ld: placement of foreign code failed (ZSDR_IRAM)" in err and ".text.gone" in err
    with mock.patch.object(sys, "argv", argv + [str(good), "--region", "ZSDR_HOTBLOCK"]):
        assert foreign.main() == 1  # the hot block is somewhere else: the section is outside it
    assert "outside the region" in capsys.readouterr().err


place_report = load("scripts/place/place_report.py")


def test_place_report_lists_every_foreign_list(host_elf, tmp_path):
    map_path = write_map_for(host_elf, tmp_path)
    good, bad = tmp_path / "good.ld", tmp_path / "bad.ld"
    good.write_text("*libapp.a:a.c.obj(.text.iram_fn)\n")
    bad.write_text("*libapp.a:a.c.obj(.text.gone)\n")
    manifest = tmp_path / "zsdr_foreign.tsv"
    manifest.write_text(f"ZSDR_IRAM\t64\t{good}\nZSDR_IRAM\t\t{bad}\n")
    assert map_path.exists()
    lines = place_report.foreign_lines(manifest, host_elf)
    assert lines == ["  foreign good.ld: ZSDR_IRAM, 1 functions, 16 B of 64 B",
                     "  foreign bad.ld: ZSDR_IRAM, 0 functions, 0 B (1 problems)"]


def test_cmake_refuses_bad_arguments(tmp_path):
    if CMAKE is None:
        pytest.skip("no cmake")
    (tmp_path / "l.ld").write_text("*(.text.x)\n")
    cases = [(f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld" BUGDET 5)', "unknown arguments"),
             (f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld" extra)', "unknown arguments"),
             (f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld" BUDGET)', "BUDGET needs a value"),
             (f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld" BUDGET 0)', "not a positive"),
             (f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld" BUDGET -5)', "not a positive"),
             (f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld" BUDGET 12k)', "not a positive")]
    for call, message in cases:
        code, out = cmake_script(tmp_path, call + "\n")
        assert code != 0 and message in out, (call, out)
    code, out = cmake_script(tmp_path, f'zsdr_place_foreign(ZSDR_IRAM "{tmp_path}/l.ld" BUDGET 64)\n')
    assert code == 0, out
