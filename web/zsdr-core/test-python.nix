# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Python of the zsdr-web and zsdr-qt tests, shared by web/zsdr-core/shell.nix and web/zsdr-qt/shell.nix.
{ pkgs }:
pkgs.python3.withPackages (p: [ p.numpy p.pytest p.websockets p.playwright p.aiohttp ])
