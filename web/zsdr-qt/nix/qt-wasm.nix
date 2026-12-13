# SPDX-License-Identifier: GPL-3.0-or-later
#
# Qt 6.11 for WebAssembly (wasm-emscripten), built from the sources of the nixpkgs qt6 packages, so the
# version equals the host Qt. Static and single-threaded: the board serves its page over plain http, which is
# no secure context, so SharedArrayBuffer and with it wasm threads are not available.
#   nix-build web/zsdr-qt/nix/qt-wasm.nix -o build-clanker/zsdr-qt/qt-wasm
#
# Emscripten: Qt 6.11.3 names 4.0.7 as the version it is tested with; for source builds that is a minimum.
# The nixpkgs emscripten (5.0.6 on the 26.05 channel) is used as it is.
{ pkgs ? import <nixpkgs> { } }:
let
  qt6 = pkgs.qt6;
  hostQt = pkgs.symlinkJoin {
    name = "qt-host-${qt6.qtbase.version}";
    paths = [ qt6.qtbase qt6.qtdeclarative qt6.qtshadertools ];
  };
  # Qt locates Emscripten through $EMSDK/.emscripten (EMSCRIPTEN_ROOT) and then $EMSDK/<root>/emcc.
  emsdk = pkgs.runCommand "emsdk-shim" { } ''
    mkdir -p $out/upstream
    ln -s ${pkgs.emscripten}/share/emscripten $out/upstream/emscripten
    echo "EMSCRIPTEN_ROOT = '/upstream/emscripten'" > $out/.emscripten
  '';
  # Modules after qtbase, in dependency order.
  modules = [ "qtshadertools" "qtsvg" "qtdeclarative" ];
in
pkgs.stdenv.mkDerivation {
  pname = "qt-wasm";
  inherit (qt6.qtbase) version;
  srcs = map (m: qt6.${m}.src) ([ "qtbase" ] ++ modules);
  sourceRoot = ".";

  nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.perl pkgs.python3 pkgs.nodejs pkgs.pkg-config pkgs.emscripten ];
  dontUseCmakeConfigure = true;
  dontWrapQtApps = true;
  dontFixup = true;
  passthru = { inherit hostQt emsdk; };

  buildPhase = ''
    runHook preBuild
    export EMSDK=${emsdk}
    # The nixpkgs emscripten cache is read-only; emcc wants to write ports and generated libraries into it.
    export EM_CACHE=$TMPDIR/em-cache
    cp -r ${pkgs.emscripten}/share/emscripten/cache $EM_CACHE
    chmod -R u+w $EM_CACHE
    export HOME=$TMPDIR

    mkdir build-qtbase
    (cd build-qtbase && ../qtbase-everywhere-src-${qt6.qtbase.version}/configure \
      -platform wasm-emscripten -static -no-feature-thread -release \
      -qt-host-path ${hostQt} -prefix $out \
      -nomake examples -nomake tests -- -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF \
      -DCMAKE_BUILD_TYPE=Release -Wno-dev)
    cmake --build build-qtbase --parallel $NIX_BUILD_CORES
    cmake --install build-qtbase
    rm -rf build-qtbase  # the build tree is several GB on a nearly full disk

    for m in ${pkgs.lib.concatStringsSep " " modules}; do
      mkdir build-$m
      (cd build-$m && $out/bin/qt-configure-module ../$m-everywhere-src-${qt6.qtbase.version} \
        -- -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release -Wno-dev)
      cmake --build build-$m --parallel $NIX_BUILD_CORES
      cmake --install build-$m
      rm -rf build-$m
    done
    runHook postBuild
  '';
  installPhase = "true";
}
