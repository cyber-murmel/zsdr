# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/zsdr-web/src/usb_root.h: what the poll thread does about the stick and when the page comes from it. The
header is pure C: every input combination is compiled in with gcc and printed."""

import itertools
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

pytestmark = pytest.mark.skipif(shutil.which("gcc") is None, reason="needs gcc")

PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include "usb_root.h"
    int main(void)
    {
        for (int bits = 0; bits < 32; bits++) {
            bool a = bits & 1, b = bits & 2, c = bits & 4, d = bits & 8, e = bits & 16;
            printf("%d %d\\n", usb_next_act(a, b, c, e), usb_pick_root(a, b, c, d, e));
        }
        return 0;
    }
""")


def key(bits):
    return tuple(bool(bits & (1 << i)) for i in range(5))


@pytest.fixture(scope="module")
def table(tmp_path_factory):
    work = tmp_path_factory.mktemp("usb_root")
    src = work / "t.c"
    src.write_text(PROGRAM)
    exe = work / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-I", str(REPO / "apps/zsdr-web/src"), str(src), "-o", str(exe)],
                   check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split("\n")[:-1]
    return {key(bits): tuple(map(int, line.split())) for bits, line in enumerate(out)}


NONE, MOUNT, UNMOUNT, REFRESH = 0, 1, 2, 3
FLASH, STICK, NOPAGE = 0, 1, 2
FALSE_TRUE = (False, True)


def test_mount_when_ready_and_not_mounted(table):
    for stale, other in itertools.product(FALSE_TRUE, repeat=2):
        assert table[(True, False, stale, other, False)][0] == MOUNT


def test_gives_up_after_a_failed_mount_until_replugged(table):
    for stale, other in itertools.product(FALSE_TRUE, repeat=2):
        assert table[(True, False, stale, other, True)][0] == NONE
        assert table[(False, False, stale, other, False)][0] == NONE


def test_unmount_when_gone_or_after_a_failed_unmount(table):
    for other, gave_up in itertools.product(FALSE_TRUE, repeat=2):
        assert table[(False, True, False, other, gave_up)][0] == UNMOUNT
        assert table[(False, True, True, other, gave_up)][0] == UNMOUNT
        assert table[(True, True, True, other, gave_up)][0] == UNMOUNT
        assert table[(True, True, False, other, gave_up)][0] == REFRESH


def test_page_from_the_stick_only_when_healthy_and_with_index(table):
    for flash in FALSE_TRUE:
        for ready, mounted, stale, page in itertools.product(FALSE_TRUE, repeat=4):
            want = STICK if (ready and mounted and not stale and page) else (FLASH if flash else NOPAGE)
            assert table[(ready, mounted, stale, page, flash)][1] == want
