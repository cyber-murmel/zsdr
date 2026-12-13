# SPDX-License-Identifier: GPL-3.0-or-later
"""esp_timer starts once per boot: only zsdr_esp_timer_start() names esp_timer_init(), and only the image that owns
esp_timer's state (the zsdr library, or the host of apps/multiapp) builds that helper and its flag."""

import re

from conftest import REPO
from csource import blank_literals, strip_comments

HELPER = "lib/zsdr/src/zsdr_timer.c"
# Any use of the name counts, not only a call: SYS_INIT(esp_timer_init, ...) starts it as well.
INIT_NAME = re.compile(r"\besp_timer_init\b")
HELPER_CALL = re.compile(r"\bzsdr_esp_timer_start\s*\(\s*\)")
ROOTS = ("apps", "drivers", "lib", "samples", "tests")
STARTERS = ("lib/zsdr/src/zsdr.c", "apps/multiapp/ext/wifi_glue.c")
# Where zsdr_timer.c is built: lib/zsdr alone, in both branches (host of multiapp, library elsewhere).
BUILDERS = {"lib/zsdr/CMakeLists.txt"}


def code_of(path):
    return blank_literals(strip_comments(path.read_text(errors="replace")))


def sources():
    for root in ROOTS:
        assert (REPO / root).is_dir(), root
        yield from (REPO / root).rglob("*.[ch]")


def build_files():
    for root in ROOTS:
        for pattern in ("CMakeLists.txt", "*.cmake"):
            yield from (REPO / root).rglob(pattern)


def relative(paths):
    return {str(path.relative_to(REPO)) for path in paths}


def test_only_the_helper_names_esp_timer_init():
    users = relative(path for path in sources() if INIT_NAME.search(code_of(path)))
    assert users == {HELPER}


def test_both_modules_start_it_through_the_helper():
    for name in STARTERS:
        assert HELPER_CALL.search(code_of(REPO / name)), name


def test_one_build_file_builds_the_helper():
    builders = relative(path for path in build_files() if "zsdr_timer.c" in strip_cmake_comments(path))
    assert builders == BUILDERS


def strip_cmake_comments(path):
    return "\n".join(line.split("#", 1)[0] for line in path.read_text(errors="replace").splitlines())
