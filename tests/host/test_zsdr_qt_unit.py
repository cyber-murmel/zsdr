# SPDX-License-Identifier: GPL-3.0-or-later
"""The native QtTest unit tests of web/zsdr-qt/tests (BoardControl, ControlsModel), built with the host Qt and run by
ctest. They need cmake, ctest and the host Qt 6 (Core, Qml, Test); without them the test is skipped. In
`nix-shell web/zsdr-qt/shell.nix` QT_HOST_PATH names the host Qt.

  nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_qt_unit.py'
"""

import os
import shutil
import subprocess

import pytest

from conftest import REPO

TESTS_DIR = REPO / "web/zsdr-qt/tests"
BUILD_TIMEOUT_S = 900


def run(command, **kwargs):
    return subprocess.run(command, capture_output=True, text=True, timeout=BUILD_TIMEOUT_S, **kwargs)


def host_qt_prefix():
    return os.environ.get("QT_HOST_PATH")


@pytest.fixture(scope="module")
def build_dir(tmp_path_factory):
    if shutil.which("cmake") is None or shutil.which("ctest") is None:
        pytest.skip("cmake and ctest are not on PATH")
    build = tmp_path_factory.mktemp("zsdr_qt_unit")
    generator = "Ninja" if shutil.which("ninja") else "Unix Makefiles"
    configure = ["cmake", "-S", str(TESTS_DIR), "-B", str(build), "-G", generator]
    if host_qt_prefix():
        configure.append(f"-DCMAKE_PREFIX_PATH={host_qt_prefix()}")
    result = run(configure)
    if result.returncode != 0 and "Qt6Config.cmake" in result.stderr:
        pytest.skip("host Qt 6 (Core, Qml, Test) not found by cmake: " + result.stderr[-300:])
    assert result.returncode == 0, "cmake configure failed: " + result.stdout[-2000:] + result.stderr[-2000:]
    result = run(["cmake", "--build", str(build), "-j8"])
    assert result.returncode == 0, result.stdout[-3000:] + result.stderr[-3000:]
    return build


def test_unit_tests_pass(build_dir):
    result = run(["ctest", "--test-dir", str(build_dir), "--output-on-failure"])
    assert result.returncode == 0, result.stdout[-4000:] + result.stderr[-2000:]
