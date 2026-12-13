#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The USB stick archive of the release, for default.nix (usbStick).

    stick_archive.py DIST_DIR README OUT.zip

Stages what a FAT stick needs for the web build of multiapp, with apps/zsdr-web/tools/install_www.py (the
tool a developer uses: www/zsdr-web/ with a .gz next to each compressible file), adds README as
README-zsdr-usb-stick.txt, and writes OUT.zip with nix/release.py's write_zip, so that the same input gives the
same bytes. Unpacked in the root of the stick, the zip makes www/zsdr-web/ there.
"""

import importlib.util
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
README_NAME = "README-zsdr-usb-stick.txt"


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def build_archive(dist, readme, out):
    install_www = load_module("install_www", HERE.parent / "apps/zsdr-web/tools/install_www.py")
    release = load_module("release", HERE / "release.py")
    with tempfile.TemporaryDirectory() as stage:
        install_www.install(dist, Path(stage) / "www" / "zsdr-web")
        (Path(stage) / README_NAME).write_bytes(Path(readme).read_bytes())
        release.write_zip(Path(stage), "", Path(out))


if __name__ == "__main__":
    build_archive(*sys.argv[1:4])
