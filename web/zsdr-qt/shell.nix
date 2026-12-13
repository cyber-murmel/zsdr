# SPDX-License-Identifier: GPL-3.0-or-later
#
# zsdr-qt toolchain, from a pinned nixpkgs (nix/nixpkgs.nix, no flakes): Qt for WebAssembly (built once from
# source, about an hour, see nix/qt-wasm.nix), emscripten, the host Qt tools, and the Python test set with its
# Chromium (nix/test-browser.nix).
#   nix-shell web/zsdr-qt/shell.nix --run 'make -C web/zsdr-qt'
#   nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_qt_page.py'
# The tools are nix/toolchain.nix's, which the build of the release's stick archive (nix/page.nix) uses too.
{ pkgs ? import ./nix/nixpkgs.nix }:
let
  toolchain = import ./nix/toolchain.nix { inherit pkgs; };
  testBrowser = import ./nix/test-browser.nix;
in
pkgs.mkShell ({
  packages = toolchain.packages ++ [ testBrowser.python ];
  PLAYWRIGHT_BROWSERS_PATH = "${testBrowser.browsers}";
  PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS = "true";
  shellHook = ''
    # Per version: emscripten does not notice libraries in its cache that another version built.
    export EM_CACHE=''${EM_CACHE:-$HOME/.cache/zsdr-qt-em-cache-${pkgs.emscripten.version}}
    ${toolchain.prepare}
  '';
} // toolchain.env)
