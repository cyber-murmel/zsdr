#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Keeps Qt for WebAssembly (web/zsdr-qt/nix/qt-wasm.nix, about an hour to build) out of the Nix store cache and in a cache
# of its own, for .github/workflows/nix.yml (fills it on main) and release.yml (reads it, a tag cannot fill it):
#
#   qt_wasm_cache.sh export FILE   write the built output path to FILE (zstd, about 30 MB; the closure is 4 GB, and
#                                  all of it but this path comes from the nixpkgs cache)
#   qt_wasm_cache.sh import FILE   put it back into the store (needs the right to import unsigned paths: SUDO
#                                  names the command that gives it, default sudo, empty for root or a test store)
#
# Run from the repository root. The cache key is the hash of the two files the path depends on (nixpkgs.nix, qt-wasm.nix).
set -eu

nix_dir=web/zsdr-qt/nix

qt_wasm() {
    nix-build --no-out-link "$nix_dir/qt-wasm.nix" "$@"
}

case "${1:-}" in
export)
    out=$(qt_wasm)
    nix-store --export "$out" | zstd -19 -T0 -q -o "$2"
    ;;
import)
    # An imported path needs its references in the store: the nixpkgs cache has them or builds them in seconds.
    qt_wasm -A hostQt > /dev/null
    qt_wasm -A emsdk > /dev/null
    nix-build --no-out-link "$nix_dir/nixpkgs.nix" -A cmake > /dev/null
    # shellcheck disable=SC2086 # SUDO is a command, or empty
    zstd -dc "$2" | ${SUDO-sudo} "$(command -v nix-store)" --import > /dev/null
    ;;
*)
    echo "usage: $0 export|import FILE" >&2
    exit 2
    ;;
esac
