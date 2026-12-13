# SPDX-License-Identifier: GPL-3.0-or-later
"""Build web/zsdr-web/dist for the tests that serve it (make is a no-op when it is current)."""
import functools
import shutil
import subprocess

from conftest import REPO

WEB = REPO / "web/zsdr-web"
DIST = WEB / "dist"
SHELL_HINT = "run the tests inside `nix-shell web/zsdr-web/shell.nix` (it provides make, clang and wasm-ld)"


@functools.cache
def build_dist():
    """The dist directory, rebuilt by `make -C web/zsdr-web` (once per session). Fails, never uses stale files,
    when make cannot run."""
    if not shutil.which("make"):
        raise RuntimeError(f"make is not on PATH, so web/zsdr-web/dist cannot be refreshed: {SHELL_HINT}")
    result = subprocess.run(["make", "-C", str(WEB), "all"], capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"make -C web/zsdr-web failed ({SHELL_HINT}):\n{result.stderr[-2000:]}")
    return DIST
