# SPDX-License-Identifier: GPL-3.0-or-later
#
# What building the page needs, from the pinned nixpkgs (nixpkgs.nix): shell.nix puts it into the developer's
# shell, page.nix into the sandbox of the release's build, so that both build the same page with the same tools.
{ pkgs ? import ./nixpkgs.nix }:
let
  qtWasm = import ./qt-wasm.nix { inherit pkgs; };
in
rec {
  inherit qtWasm;
  # clang, wasm-ld and make are for the core and the workers of web/zsdr-core, which the Makefile reuses.
  # qt-cmake is the one of the WebAssembly Qt; the host Qt is reached through QT_HOST_PATH.
  packages = [
    qtWasm
    pkgs.emscripten
    pkgs.cmake
    pkgs.ninja
    pkgs.gnumake
    pkgs.llvmPackages.clang-unwrapped
    pkgs.llvmPackages.lld
    pkgs.nodejs
  ];
  env = {
    EMSDK = "${qtWasm.emsdk}";
    QT_HOST_PATH = "${qtWasm.hostQt}";
  };
  # Shell code to run after EM_CACHE is set (its name is the caller's choice: a per-version folder in the home of
  # a developer, a folder of the build in the sandbox).
  prepare = ''
    # The host Qt tools (moc, rcc, qmlcachegen, ...) last on PATH, so that qt-cmake stays the one of Qt for wasm.
    export PATH=$PATH:${qtWasm.hostQt}/bin
    # The cache of the nixpkgs emscripten is read-only, and emcc writes ports and libraries into it.
    if [ ! -d "$EM_CACHE" ]; then
      mkdir -p "$(dirname "$EM_CACHE")"
      cp -r ${pkgs.emscripten}/share/emscripten/cache "$EM_CACHE"
      chmod -R u+w "$EM_CACHE"
    fi
  '';
}
