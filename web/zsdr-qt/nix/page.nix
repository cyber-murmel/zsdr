# SPDX-License-Identifier: GPL-3.0-or-later
#
# The page (web/zsdr-qt/dist) as a Nix build: the Makefile of web/zsdr-qt in the sandbox, with the tools of
# nix/toolchain.nix, the same as shell.nix gives a developer. libvrt is the checkout the core compiles in
# (web/zsdr-core/Makefile, LIBVRT); default.nix passes the one its west2nix.toml pins.
#   nix-build -A webPage
# Qt for WebAssembly is the one input that takes long (about an hour from source): it is the store path
# nix/qt-wasm.nix names, which the release workflow caches on its own (.github/workflows/nix.yml).
{ pkgs ? import ./nixpkgs.nix, libvrt }:
let
  toolchain = import ./toolchain.nix { inherit pkgs; };
  web = ../..;
  # Sources only: a developer's build and dist folders, tests and caches stay out, so that they do not change the hash.
  sources = pkgs.lib.fileset.toSource {
    root = web;
    fileset = pkgs.lib.fileset.difference
      (pkgs.lib.fileset.unions [ (web + "/zsdr-qt") (web + "/zsdr-core") ])
      (pkgs.lib.fileset.unions (map (path: pkgs.lib.fileset.maybeMissing (web + path)) [
        "/zsdr-qt/build" "/zsdr-qt/dist" "/zsdr-qt/tests" "/zsdr-qt/nix"
        "/zsdr-core/build" "/zsdr-core/dist" "/zsdr-core/tests"
      ]));
  };
in
pkgs.stdenvNoCC.mkDerivation ({
  name = "zsdr-qt-dist";
  src = sources;
  nativeBuildInputs = toolchain.packages ++ [ pkgs.python3 ];
  dontConfigure = true;
  dontFixup = true;
  # Qt's qmlcachegen and emcc read and write the home folder.
  buildPhase = ''
    runHook preBuild
    export HOME=$TMPDIR
    export EM_CACHE=$TMPDIR/em-cache
    ${toolchain.prepare}
    make -C zsdr-qt LIBVRT=${libvrt}
    runHook postBuild
  '';
  installPhase = ''
    runHook preInstall
    mkdir -p $out
    cp zsdr-qt/dist/* $out/
    runHook postInstall
  '';
} // toolchain.env)
