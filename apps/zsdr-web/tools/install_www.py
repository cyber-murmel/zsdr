#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy the web app to the folder zsdr-web of a target directory (the www folder of the flash or the stick, where
apps/multiapp serves /zsdr-web/ from) and write .gz next to the compressible files, keeping the originals: Zephyr's
HTTP_SERVER_COMPRESSION serves foo.js.gz by Accept-Encoding. With --standalone the files go into the target
directory itself, which the firmware apps/zsdr-web serves at /. With --gzip-only the compressible files are written as
.gz alone (about 7.5 MB less than with the originals): for a flash volume, which has no room for both. It is the
default for the multiapp layout (a target without --standalone); --with-originals keeps both there. A plain file left in
the target by an earlier install is removed when its .gz twin is written in this mode."""
import argparse
import gzip
import shutil
from pathlib import Path

REQUIRED = ("index.html", "zsdr_core.wasm")
COMPRESSIBLE = {".wasm", ".html", ".js", ".css", ".json", ".svg", ".txt"}


def install(src, dst, gzip_only=False):
    src, dst = Path(src), Path(dst)
    missing = [n for n in REQUIRED if not (src / n).is_file()]
    if missing:   # an unbuilt dist would install an empty app that only fails in the browser
        raise SystemExit(f"{src} lacks {', '.join(missing)}: build the web app first (make -C web/zsdr-qt all)")
    dst.mkdir(parents=True, exist_ok=True)
    written = []
    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        out = dst / f.relative_to(src)
        out.parent.mkdir(parents=True, exist_ok=True)
        if not (gzip_only and f.suffix in COMPRESSIBLE):
            shutil.copyfile(f, out)
            written.append(out)
        elif out.is_file():
            out.unlink()   # an earlier install with the originals: the flash has no room for both
        if f.suffix in COMPRESSIBLE:
            gz = out.with_name(out.name + ".gz")
            with open(gz, "wb") as raw, gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0, compresslevel=9) as g:
                g.write(f.read_bytes())
            written.append(gz)
    needed = [dst / (n + ".gz") for n in REQUIRED if gzip_only]
    absent = [p.name for p in needed if not p.is_file()]
    if absent:
        raise SystemExit(f"{dst} lacks {', '.join(absent)} after the install: the page would not be served")
    return written


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("target", help="the www directory to write into, e.g. /run/media/USB/www")
    ap.add_argument("--standalone", action="store_true", help="write into the target itself, for apps/zsdr-web")
    ap.add_argument("--gzip-only", action="store_true", help="write the compressible files as .gz only (the default of the multiapp layout)")
    ap.add_argument("--with-originals", action="store_true", help="in the multiapp layout keep the originals next to the .gz")
    ap.add_argument("--www", default=str(Path(__file__).resolve().parents[3] / "web" / "zsdr-qt" / "dist"))
    a = ap.parse_args()
    target = Path(a.target) if a.standalone else Path(a.target) / "zsdr-web"
    gzip_only = a.gzip_only or not (a.standalone or a.with_originals)
    for p in install(a.www, target, gzip_only):
        print(p)
