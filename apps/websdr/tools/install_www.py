#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy the web app to a target directory (the stick's /www) and write .gz next to the compressible
files, keeping the originals: Zephyr's HTTP_SERVER_COMPRESSION serves foo.js.gz by Accept-Encoding."""
import argparse
import gzip
import shutil
from pathlib import Path

REQUIRED = ("index.html", "zsdr_core.wasm")
COMPRESSIBLE = {".wasm", ".html", ".js", ".css", ".json", ".svg", ".txt"}


def install(src, dst):
    src, dst = Path(src), Path(dst)
    missing = [n for n in REQUIRED if not (src / n).is_file()]
    if missing:   # an unbuilt dist would install an empty app that only fails in the browser
        raise SystemExit(f"{src} lacks {', '.join(missing)}: build the web app first (make -C web/zsdr-web all)")
    dst.mkdir(parents=True, exist_ok=True)
    written = []
    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        out = dst / f.relative_to(src)
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(f, out)
        written.append(out)
        if f.suffix in COMPRESSIBLE:
            gz = out.with_name(out.name + ".gz")
            with open(gz, "wb") as raw, gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0, compresslevel=9) as g:
                g.write(f.read_bytes())
            written.append(gz)
    return written


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("target", help="directory to write, e.g. /run/media/USB/www")
    ap.add_argument("--www", default=str(Path(__file__).resolve().parents[3] / "web" / "zsdr-web" / "dist"))
    a = ap.parse_args()
    for p in install(a.www, a.target):
        print(p)
