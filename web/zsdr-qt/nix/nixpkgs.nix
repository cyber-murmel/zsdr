# SPDX-License-Identifier: GPL-3.0-or-later
#
# The one nixpkgs of the page's toolchain and of its browser tests, pinned (nixos-26.05: Qt 6.11.3, emscripten
# 5.0.6, Playwright 1.59 with Chromium 147). Not the channel, for two reasons:
# - Size: with nixos-26.11 (Qt 6.12.1, emscripten 6.0.9) the compressed page grows from 7.5 to 8.8 MB and no
#   longer fits the board's 8 MB flash drive.
# - Tests: the Chromium 156 of nixos-26.11 does not start software WebGL (ANGLE: "A requested extension is not
#   supported"), so the page never runs in it.
# To try a newer pin: change rev and sha256 (nix-prefetch-url --unpack URL), build (about an hour for Qt), look at
# the size of the .gz files that apps/zsdr-web/tools/install_www.py writes, and run
# tests/host/test_zsdr_qt_page.py.
let
  rev = "30b364446a7aa3aeffd1995c318a599063e6d541";
in
import (builtins.fetchTarball {
  url = "https://github.com/NixOS/nixpkgs/archive/${rev}.tar.gz";
  sha256 = "0drna2snzwml915avjvrbsjyvd1ip19yfrixnhb3k6bk3sghy7y2";
}) { }
