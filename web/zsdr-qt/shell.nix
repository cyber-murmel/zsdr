# SPDX-License-Identifier: GPL-3.0-or-later
#
# zsdr-qt toolchain, from the channel (no flakes): Qt for WebAssembly (built once from source, about an hour,
# see nix/qt-wasm.nix), emscripten, the host Qt tools and the Python test set of web/zsdr-core/shell.nix.
#   nix-shell web/zsdr-qt/shell.nix --run 'make -C web/zsdr-qt'
#   PW=$(nix-build '<nixpkgs>' -A playwright-driver.browsers --no-out-link)
#   PLAYWRIGHT_BROWSERS_PATH=$PW PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \
#     nix-shell web/zsdr-qt/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_qt_page.py'
# clang, wasm-ld and make are for the core and the workers of web/zsdr-core, which the Makefile reuses.
# qt-cmake is the one of the WebAssembly Qt; the host Qt is reached through QT_HOST_PATH.
{ pkgs ? import <nixpkgs> { } }:
let
  qtWasm = import ./nix/qt-wasm.nix { inherit pkgs; };
in
pkgs.mkShell {
  packages = [
    qtWasm
    pkgs.emscripten
    pkgs.cmake
    pkgs.ninja
    pkgs.gnumake
    pkgs.llvmPackages.clang-unwrapped
    pkgs.llvmPackages.lld
    pkgs.nodejs
    (import ../zsdr-core/test-python.nix { inherit pkgs; })
  ];
  EMSDK = "${qtWasm.emsdk}";
  QT_HOST_PATH = "${qtWasm.hostQt}";
  shellHook = ''
    # The host Qt tools (moc, rcc, qmlcachegen, ...) last on PATH, so that qt-cmake stays the one of Qt for wasm.
    export PATH=$PATH:${qtWasm.hostQt}/bin
    export EM_CACHE=''${EM_CACHE:-$HOME/.cache/zsdr-qt-em-cache}
    if [ ! -d "$EM_CACHE" ]; then
      mkdir -p "$(dirname "$EM_CACHE")"
      cp -r ${pkgs.emscripten}/share/emscripten/cache "$EM_CACHE"
      chmod -R u+w "$EM_CACHE"
    fi
  '';
}
