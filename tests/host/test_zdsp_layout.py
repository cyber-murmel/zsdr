# SPDX-License-Identifier: GPL-3.0-or-later
"""Layout rules of the DSP library (lib/dsp, include/zdsp; doc/dev/code-style.md C7 and C8):

- no chip name outside the capability file and the backend files: CONFIG_SOC_*, __XTENSA__, __riscv, esp32
  (every match of a line counts). The one exception is __XTENSA__ inside the zdsp_sat16 definition of
  include/zdsp/zdsp.h;
- a backend file (<mod>_s3pie.*, _p4pie, _s31pie, _cordic, _gdma, also s3pie.* etc.; a .inc counts only when named
  so) sits in a folder that has <folder>.c (the C model) and <folder>.cmake;
- every function a backend file defines (.global in assembly, a non-static zdsp_ definition in C) has its C model
  <name>_c declared in include/zdsp and is called in tests/bench/zdsp_kern/src (comments stripped).

The functions take the tree's root, so the negative tests run them on a planted tree."""

import re
from pathlib import Path

from conftest import REPO

LIBRARY_DIRS = ("lib/dsp", "include/zdsp")
BENCH_DIR = "tests/bench/zdsp_kern/src"
CAPABILITY_FILE = "lib/dsp/Kconfig.caps"

CHIP_WORDS = re.compile(r"CONFIG_SOC_|__XTENSA__|__riscv|esp32", re.I)
BACKEND_NAME = re.compile(r"(?:^|_)(?:s3pie|p4pie|s31pie|cordic|gdma)\.\w+$")
SAT16_XTENSA_BRANCH = re.compile(r"#if defined\(__XTENSA__\)\n(?:(?!#endif).)*?\bzdsp_sat16\s*\(.*?\n#endif", re.S)
# .global fn, or .global ZDSP_KERN(fn) where the CPU policy's wrapper (zdsp_asm.h) is the public fn
ASM_GLOBAL = re.compile(r"^\s*\.glob(?:a)?l\s+(?:ZDSP_KERN\(\s*(\w+)\s*\)|(\w+))", re.M)
# a CONFIG_ or ZDSP_ identifier with a chip as one of its underscore separated words (ZDSP_X_S31_Y, not S31PIE)
CHIP_IDENTIFIER = re.compile(r"\b(?:CONFIG_|ZDSP_)\w*?(?<![A-Za-z0-9])(?:S3|S31|P4|C3|C5|C6|C61|H2)(?![A-Za-z0-9])\w*")
CAPABILITY_SYMBOL = re.compile(r"^\s*config\s+(\w+)", re.M)
PLACEMENT_TAG = re.compile(r"\bZSDR_(?:CODE|HOT\w*)\s*(?:\([^)]*\))?[ \t]*")
C_DEFINITION = re.compile(r"^(?!static\b|inline\b)[A-Za-z_][^\n(){};#]*?\b(zdsp_\w+)\s*\([^;{}]*\)\s*\{", re.M)
COMMENTS = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def strip_comments(text):
    """The text without comments, the line breaks kept (a comment's newlines stay, so line numbers hold)."""
    return COMMENTS.sub(lambda match: "\n" * match.group(0).count("\n"), text)


def relative(root, path):
    return path.relative_to(root).as_posix()


def library_files(root):
    return sorted(path for name in LIBRARY_DIRS if (root / name).is_dir()
                  for path in (root / name).rglob("*") if path.is_file())


def backend_files(root):
    return [path for path in library_files(root)
            if relative(root, path).startswith("lib/dsp/") and BACKEND_NAME.search(path.name)]


def sat16_xtensa_lines(text):
    """The line numbers of the __XTENSA__ branch of the zdsp_sat16 definition."""
    lines = set()
    for match in SAT16_XTENSA_BRANCH.finditer(text):
        first = text.count("\n", 0, match.start()) + 1
        lines.update(range(first, first + match.group(0).count("\n") + 1))
    return lines


def chip_findings(root):
    findings = []
    for path in library_files(root):
        name = relative(root, path)
        if name == CAPABILITY_FILE or BACKEND_NAME.search(path.name):
            continue
        text = path.read_text()
        allowed = sat16_xtensa_lines(text) if name == "include/zdsp/zdsp.h" else set()
        for number, line in enumerate(text.splitlines(), 1):
            for match in CHIP_WORDS.finditer(line):
                if not (match.group(0) == "__XTENSA__" and number in allowed):
                    findings.append(f"{name}:{number}: {match.group(0)}")
    return findings


def capability_symbols(root):
    """The symbols Kconfig.caps defines, which may name a chip: the build's vocabulary of the hardware."""
    path = root / CAPABILITY_FILE
    return set(CAPABILITY_SYMBOL.findall(path.read_text())) if path.is_file() else set()


def identifier_findings(root):
    """CONFIG_ and ZDSP_ identifiers that name a chip, outside Kconfig.caps, the backend files and the
    capability symbols (the policy Kconfig and the macros say 'the core with the unit', not a chip)."""
    allowed = capability_symbols(root)
    findings = []
    for path in library_files(root):
        name = relative(root, path)
        if name == CAPABILITY_FILE or BACKEND_NAME.search(path.name):
            continue
        for number, line in enumerate(path.read_text().splitlines(), 1):
            for match in CHIP_IDENTIFIER.finditer(line):
                if match.group(0).removeprefix("CONFIG_") not in allowed:
                    findings.append(f"{name}:{number}: {match.group(0)}")
    return findings


def folder_findings(root):
    findings = []
    for path in backend_files(root):
        folder = path.parent
        for needed in (f"{folder.name}.c", f"{folder.name}.cmake"):
            if not (folder / needed).is_file():
                findings.append(f"{relative(root, path)}: {relative(root, folder)}/{needed} is missing")
    return findings


def backend_functions(path):
    text = strip_comments(path.read_text())
    if path.suffix in (".S", ".s", ".inc"):
        return [kernel or plain for kernel, plain in ASM_GLOBAL.findall(text)]
    found = C_DEFINITION.findall(PLACEMENT_TAG.sub("", text))
    return [name for name in found if not name.endswith("_c")]


def function_findings(root):
    declared = "".join(strip_comments(path.read_text()) for path in sorted((root / "include/zdsp").glob("*.h")))
    bench_dir = root / BENCH_DIR
    bench = "".join(strip_comments(path.read_text()) for path in sorted(bench_dir.glob("*.c"))) if bench_dir.is_dir() else ""
    findings = []
    for path in backend_files(root):
        for function in backend_functions(path):
            where = relative(root, path)
            if not re.search(rf"\b{function}_c\s*\(", declared):
                findings.append(f"{where}: {function}_c is not declared in include/zdsp")
            if not re.search(rf"\b{function}\s*\(", bench):
                findings.append(f"{where}: {function} is not called in {BENCH_DIR}")
    return findings


def test_no_chip_name_outside_capabilities_and_backends():
    assert not chip_findings(REPO), "chip names outside lib/dsp/Kconfig.caps and backend files:\n" + "\n".join(chip_findings(REPO))


def test_no_chip_in_an_identifier_outside_capabilities_and_backends():
    assert not identifier_findings(REPO), "chip names in identifiers outside lib/dsp/Kconfig.caps and backend files:\n" + "\n".join(identifier_findings(REPO))


def test_backend_folders_have_a_c_model_and_a_cmake_file():
    assert backend_files(REPO), "no backend file found"
    assert not folder_findings(REPO), "\n".join(folder_findings(REPO))


def test_every_backend_function_has_a_c_model_and_a_bench_call():
    assert any(backend_functions(path) for path in backend_files(REPO)), "no backend function found"
    assert not function_findings(REPO), "\n".join(function_findings(REPO))


# The negative tests: each rule fails on a planted violation.

def plant(root, files):
    for name, text in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    return root


SAT16 = """#if defined(__XTENSA__)
static inline int16_t zdsp_sat16(int32_t value) { return value; }
#else
static inline int16_t zdsp_sat16(int32_t value) { return value; }
#endif
"""


def test_every_match_of_a_line_counts(tmp_path):
    plant(tmp_path, {"lib/dsp/rs/rs.c": "int a = __riscv + __XTENSA__;\n"})
    assert len(chip_findings(tmp_path)) == 2


def test_chip_names_are_found_in_any_spelling(tmp_path):
    plant(tmp_path, {"include/zdsp/x.h": "#if CONFIG_SOC_SERIES_ESP32S3\n/* the ESP32 */\n"})
    assert len(chip_findings(tmp_path)) == 3


def test_the_sat16_exception_is_the_xtensa_branch_only(tmp_path):
    plant(tmp_path, {"include/zdsp/zdsp.h": SAT16})
    assert chip_findings(tmp_path) == []
    plant(tmp_path, {"include/zdsp/zdsp.h": SAT16 + "#if defined(__XTENSA__)\n#endif\n"})
    assert len(chip_findings(tmp_path)) == 1
    plant(tmp_path, {"include/zdsp/zdsp.h": SAT16.replace("__XTENSA__", "CONFIG_SOC_SERIES_ESP32S3")})
    assert chip_findings(tmp_path)


def test_the_sat16_exception_is_for_zdsp_h_only(tmp_path):
    plant(tmp_path, {"include/zdsp/other.h": SAT16})
    assert len(chip_findings(tmp_path)) == 1


def test_a_plain_inc_file_is_not_a_backend(tmp_path):
    plant(tmp_path, {"lib/dsp/rs/shared.inc": "#ifdef __XTENSA__\n", "lib/dsp/rs/rs_s3pie.inc": "#ifdef __XTENSA__\n"})
    assert chip_findings(tmp_path) == ["lib/dsp/rs/shared.inc:1: __XTENSA__"]


def test_backend_files_and_capabilities_may_name_chips(tmp_path):
    plant(tmp_path, {"lib/dsp/Kconfig.caps": "config ZDSP_CAP_PIE_S3\n\tdepends on SOC_SERIES_ESP32S3\n",
                     "lib/dsp/rs/rs_s3pie.S": "# ESP32-S3\n", "lib/dsp/core/s3pie.c": "#ifdef __XTENSA__\n"})
    assert chip_findings(tmp_path) == []


def test_a_backend_folder_needs_its_c_model_and_cmake_file(tmp_path):
    plant(tmp_path, {"lib/dsp/rs/rs_s3pie.S": ".global zdsp_rs_vec\n"})
    assert len(folder_findings(tmp_path)) == 2
    plant(tmp_path, {"lib/dsp/rs/rs.c": "", "lib/dsp/rs/rs.cmake": ""})
    assert folder_findings(tmp_path) == []
    plant(tmp_path, {"lib/dsp/fe/rs.c": "", "lib/dsp/fe/rs.cmake": "", "lib/dsp/fe/fe_cordic.c": ""})
    assert len(folder_findings(tmp_path)) == 2


def test_backend_functions_come_from_the_backend_files(tmp_path):
    plant(tmp_path, {"lib/dsp/a/a_s3pie.S": "/* .global zdsp_comment */\n\t.global\tzdsp_a_run\n\t.globl zdsp_a_hb\n",
                     "lib/dsp/b/b_cordic.c": ("static int zdsp_b_helper(void) { return 0; }\n"
                                              "int zdsp_b_decl(void);\n"
                                              "ZSDR_CODE(PACED_SAMPLE, zdsp_b_run) unsigned int zdsp_b_run(void)\n{\n}\n"
                                              "void zdsp_b_run_c(void) {\n}\n"
                                              "void zdsp_b_two(int x,\n\t\tint y) {\n}\n")})
    assert backend_functions(tmp_path / "lib/dsp/a/a_s3pie.S") == ["zdsp_a_run", "zdsp_a_hb"]
    assert backend_functions(tmp_path / "lib/dsp/b/b_cordic.c") == ["zdsp_b_run", "zdsp_b_two"]


def test_a_kernel_behind_the_cpu_policy_wrapper_counts_as_the_public_function(tmp_path):
    plant(tmp_path, {"lib/dsp/a/a_s31pie.S": "\t.global\tZDSP_KERN(zdsp_a_run)\n\t.global zdsp_a_plain\n"})
    assert backend_functions(tmp_path / "lib/dsp/a/a_s31pie.S") == ["zdsp_a_run", "zdsp_a_plain"]


def planted_module(tmp_path, header, bench):
    return plant(tmp_path, {"lib/dsp/a/a_s3pie.S": ".global zdsp_a_run\n", "include/zdsp/a.h": header,
                            f"{BENCH_DIR}/main.c": bench})


def test_a_backend_function_needs_a_declared_model_and_a_bench_call(tmp_path):
    planted_module(tmp_path, "void zdsp_a_run(void);\nvoid zdsp_a_run_c(void);\n", "void t(void) { zdsp_a_run(); zdsp_a_run_c(); }\n")
    assert function_findings(tmp_path) == []
    planted_module(tmp_path, "void zdsp_a_run(void);\n", "void t(void) { zdsp_a_run(); }\n")
    assert function_findings(tmp_path) == ["lib/dsp/a/a_s3pie.S: zdsp_a_run_c is not declared in include/zdsp"]
    planted_module(tmp_path, "void zdsp_a_run_c(void);\n", "void t(void) { zdsp_a_run_c(); }\n")
    assert len(function_findings(tmp_path)) == 1 and "not called" in function_findings(tmp_path)[0]


def test_the_model_declaration_and_bench_call_in_comments_do_not_count(tmp_path):
    planted_module(tmp_path, "/* void zdsp_a_run_c(void); */\n", "// zdsp_a_run();\n/* zdsp_a_run(); */\n")
    assert len(function_findings(tmp_path)) == 2


def test_the_bench_call_of_the_model_is_not_a_call_of_the_kernel(tmp_path):
    planted_module(tmp_path, "void zdsp_a_run_c(void);\n", "void t(void) { zdsp_a_run_c(); }\n")
    assert len(function_findings(tmp_path)) == 1


def test_a_chip_word_in_an_identifier_is_found_unless_it_is_a_capability_symbol(tmp_path):
    plant(tmp_path, {"lib/dsp/Kconfig.caps": "config ZDSP_CAP_PIE_S3\n",
                     "lib/dsp/rs/rs.cmake": "CAP ZDSP_CAP_PIE_S3 and CONFIG_ZDSP_CAP_PIE_S3\n",
                     "include/zdsp/x.h": "#if defined(CONFIG_ZDSP_S31_PIE_ASSERT) && ZDSP_OFF_P4\n#endif\n"})
    assert [finding.split(": ")[1] for finding in identifier_findings(tmp_path)] == ["CONFIG_ZDSP_S31_PIE_ASSERT", "ZDSP_OFF_P4"]


def test_a_backend_name_and_a_version_are_not_a_chip_word(tmp_path):
    plant(tmp_path, {"lib/dsp/rs/rs.c": "#if defined(ZDSP_RS_BACKEND_S3PIE) || CONFIG_ZDSP_CAP_PIE_V2P2\n"})
    assert identifier_findings(tmp_path) == []
