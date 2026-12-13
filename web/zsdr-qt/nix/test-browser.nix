# SPDX-License-Identifier: GPL-3.0-or-later
#
# The nixpkgs of the browser tests, pinned (nixos-26.05, Playwright 1.59 with Chromium 147). The Chromium 156 of
# nixos-26.11 does not start software WebGL (ANGLE: "A requested extension is not supported"), so the page never
# runs in it. Python comes from the same pin, because Playwright and its browsers must match.
# To try a newer pin: change rev and sha256 (nix-prefetch-url --unpack URL), then run
# tests/host/test_zsdr_qt_page.py.
let
  rev = "30b364446a7aa3aeffd1995c318a599063e6d541";
  pkgs = import (builtins.fetchTarball {
    url = "https://github.com/NixOS/nixpkgs/archive/${rev}.tar.gz";
    sha256 = "0drna2snzwml915avjvrbsjyvd1ip19yfrixnhb3k6bk3sghy7y2";
  }) { };
in
{
  python = import ../../zsdr-core/test-python.nix { inherit pkgs; };
  browsers = pkgs.playwright-driver.selectBrowsers {
    withFirefox = false;
    withWebkit = false;
  };
}
