# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/websdr/src/usb_root.h: what the poll thread does about the stick and when the page comes from it. The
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
        for (int bits = 0; bits < 16; bits++) {
            bool a = bits & 1, b = bits & 2, c = bits & 4, d = bits & 8;
            printf("%d %d\\n", usb_next_act(a, b, c), usb_serves_page(a, b, c, d));
        }
        return 0;
    }
""")


@pytest.fixture(scope="module")
def table(tmp_path_factory):
    work = tmp_path_factory.mktemp("usb_root")
    src = work / "t.c"
    src.write_text(PROGRAM)
    exe = work / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-I", str(REPO / "apps/websdr/src"), str(src), "-o", str(exe)],
                   check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split("\n")[:-1]
    rows = {}
    for bits, line in enumerate(out):
        act, serve = map(int, line.split())
        rows[(bool(bits & 1), bool(bits & 2), bool(bits & 4), bool(bits & 8))] = (act, serve)
    return rows


NONE, MOUNT, UNMOUNT, REFRESH = 0, 1, 2, 3


def test_mount_when_ready_and_not_mounted(table):
    for stale, index in itertools.product([False, True], repeat=2):
        assert table[(True, False, stale, index)][0] == MOUNT


def test_nothing_without_disk_and_mount(table):
    for stale, index in itertools.product([False, True], repeat=2):
        assert table[(False, False, stale, index)][0] == 0


def test_unmount_when_gone_or_after_a_failed_unmount(table):
    for index in (False, True):
        assert table[(False, True, False, index)][0] == UNMOUNT
        assert table[(False, True, True, index)][0] == UNMOUNT
        assert table[(True, True, True, index)][0] == UNMOUNT
        assert table[(True, True, False, index)][0] == REFRESH


def test_page_from_the_stick_only_when_healthy_and_with_index(table):
    served = [key for key, (_, serve) in table.items() if serve]
    assert served == [(True, True, False, True)]
