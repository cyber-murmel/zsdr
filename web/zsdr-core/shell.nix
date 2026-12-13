# SPDX-License-Identifier: GPL-3.0-or-later
#
# Everything the zsdr-web core needs, from the channel (no flakes): clang with the wasm32 target, wasm-ld and
# make for the core, and Python with numpy, pytest, websockets and playwright for the tests.
#   nix-shell web/zsdr-core/shell.nix --run 'make -C web/zsdr-core'
#   nix-shell web/zsdr-core/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_core.py'
# The browser tests (they build the Qt dist) run in web/zsdr-qt/shell.nix, which has qt-cmake; see
# tests/host/test_zsdr_web_browser.py.
{ pkgs ? import <nixpkgs> { } }:
pkgs.mkShell {
  packages = [
    pkgs.llvmPackages.clang-unwrapped
    pkgs.llvmPackages.lld
    pkgs.gnumake
    (import ./test-python.nix { inherit pkgs; })
  ];
}
