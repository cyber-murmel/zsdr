# SPDX-License-Identifier: GPL-3.0-or-later
#
# Everything zsdr-web needs, from the channel (no flakes): clang with the wasm32 target, wasm-ld and
# make for the core, and Python with numpy, pytest, websockets and playwright for the tests.
#   nix-shell web/zsdr-web/shell.nix --run 'make -C web/zsdr-web'
#   nix-shell web/zsdr-web/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_core.py'
# The browser tests also need a Chromium for playwright, see tests/host/test_zsdr_web_browser.py.
{ pkgs ? import <nixpkgs> { } }:
pkgs.mkShell {
  packages = [
    pkgs.llvmPackages.clang-unwrapped
    pkgs.llvmPackages.lld
    pkgs.gnumake
    (pkgs.python3.withPackages (p: [ p.numpy p.pytest p.websockets p.playwright ]))
  ];
}
