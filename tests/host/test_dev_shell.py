# SPDX-License-Identifier: GPL-3.0-or-later
"""The development shell (default.nix, shell) links against its pinned glibc, not the host's."""

import os

import pytest


@pytest.mark.skipif("IN_NIX_SHELL" not in os.environ, reason="needs the nix shell")
@pytest.mark.parametrize("name", ["NIX_LDFLAGS", "NIX_CFLAGS_LINK"])
def test_no_host_library_path_reaches_the_linker(name):
    host = {"-L/usr/lib", "-L/usr/lib32"} & set(os.environ.get(name, "").split())
    assert not host, f"{name} has {host}: the shellHook of default.nix removes them"
