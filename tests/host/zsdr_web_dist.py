# SPDX-License-Identifier: GPL-3.0-or-later
"""Build web/zsdr-web/dist for the tests that serve it (make is a no-op when it is current)."""
import shutil
import subprocess

import pytest

from conftest import REPO

WEB = REPO / "web/zsdr-web"
DIST = WEB / "dist"


def build_dist():
    """The dist directory, built when clang and wasm-ld are there; skips the test when it cannot be built."""
    if shutil.which("clang") and shutil.which("wasm-ld") and shutil.which("make"):
        result = subprocess.run(["make", "-C", str(WEB), "all"], capture_output=True, text=True)
        assert result.returncode == 0, result.stderr[-2000:]
    if not (DIST / "zsdr_core.wasm").is_file():
        pytest.skip("web/zsdr-web/dist is not built and clang, wasm-ld or make is missing (nix-shell web/zsdr-web/shell.nix)")
    return DIST
