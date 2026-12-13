# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the dist directory of the Qt page for the tests that serve it (make is a no-op when it is current)."""
import functools
import os
import shutil
import subprocess

import pytest

from conftest import REPO

HINT = "run the tests inside `nix-shell web/zsdr-qt/shell.nix` (it provides qt-cmake of Qt for wasm)"


@functools.cache
def build_dist():
    """web/zsdr-qt/dist, rebuilt by `make -C web/zsdr-qt` (once per session; the make of web/zsdr-core builds the
    workers and the core it copies). Skips the test when make or qt-cmake is missing (the dist cannot be
    refreshed, and stale files are never served); fails when make runs and fails."""
    if not shutil.which("make"):
        pytest.skip(f"make is not on PATH, so web/zsdr-qt/dist cannot be refreshed: {HINT}")
    qt_cmake = os.environ.get("QT_CMAKE", "qt-cmake")   # the variable of web/zsdr-qt/Makefile
    if not shutil.which(qt_cmake):
        pytest.skip(f"{qt_cmake} is not on PATH, so web/zsdr-qt/dist cannot be refreshed: {HINT}")
    web = REPO / "web" / "zsdr-qt"
    result = subprocess.run(["make", "-C", str(web), "all"], capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"make -C web/zsdr-qt failed ({HINT}):\n{result.stdout[-2000:]}{result.stderr[-2000:]}")
    return web / "dist"
