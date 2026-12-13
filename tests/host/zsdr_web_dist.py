# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the dist directory of a browser page for the tests that serve it (make is a no-op when it is current)."""
import functools
import shutil
import subprocess

from conftest import REPO

APPS = {
    "zsdr-web": "run the tests inside `nix-shell web/zsdr-web/shell.nix` (it provides make, clang and wasm-ld)",
    "zsdr-qt": "run the tests inside `nix-shell web/zsdr-qt/shell.nix` (it provides qt-cmake of Qt for wasm)",
}


@functools.cache
def build_dist(app):
    """The dist directory of `app` ("zsdr-web" or "zsdr-qt"), rebuilt by `make -C web/<app>` (once per session). Fails,
    never uses stale files, when make cannot run."""
    hint = APPS[app]
    if not shutil.which("make"):
        raise RuntimeError(f"make is not on PATH, so web/{app}/dist cannot be refreshed: {hint}")
    if app == "zsdr-qt" and not shutil.which("qt-cmake"):
        raise RuntimeError(f"qt-cmake is not on PATH, so web/{app}/dist cannot be refreshed: {hint}")
    web = REPO / "web" / app
    result = subprocess.run(["make", "-C", str(web), "all"], capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"make -C web/{app} failed ({hint}):\n{result.stdout[-2000:]}{result.stderr[-2000:]}")
    return web / "dist"
