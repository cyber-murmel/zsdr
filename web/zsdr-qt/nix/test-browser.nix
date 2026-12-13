# SPDX-License-Identifier: GPL-3.0-or-later
#
# The browser of the page tests, from the pinned nixpkgs (nixpkgs.nix says why). Python comes from the same pin,
# because Playwright and its browsers must match.
let
  pkgs = import ./nixpkgs.nix;
in
{
  python = import ../../zsdr-core/test-python.nix { inherit pkgs; };
  browsers = pkgs.playwright-driver.selectBrowsers {
    withFirefox = false;
    withWebkit = false;
  };
}
