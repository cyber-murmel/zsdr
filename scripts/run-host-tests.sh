#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs the host tests of the Python tools (tests/host/, pytest) under coverage and prints the
# report; further arguments go to pytest. Needs pytest, coverage and PyYAML (the nix shell
# has them). Runs from the repository root, which gets .coverage (and host-coverage/ with
# "coverage html --rcfile tests/host/coveragerc").
set -eu
cd "$(dirname "$0")/.."
# With pytest-xdist and pytest-cov the tests run in parallel, one worker per CPU (conftest.py
# groups the tests that share a build directory); pytest-cov combines the workers' data into
# .coverage. Without them one process runs everything under "coverage run".
if python3 -c "import xdist, pytest_cov" 2>/dev/null; then
    python3 -m pytest -q -n auto --dist loadgroup --cov --cov-config tests/host/coveragerc --cov-report= \
        tests/host "$@"
else
    python3 -m coverage run --rcfile tests/host/coveragerc -m pytest -q tests/host "$@"
fi
python3 -m coverage report --rcfile tests/host/coveragerc
