# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/multiapp/mkfat.py: the page of zsdr-web in the www folder of the image (--www-dist), read back by a small
FAT reader that walks directories."""

import gzip
import re
import struct

import pytest

from conftest import REPO, load

mkfat = load("apps/multiapp/mkfat.py")
S31_PARTITIONS = REPO / "lib/app_common/dts/partitions_s31.dtsi"
# the volume of the web build: the size of the "fat" partition
S31_VOLUME = int(re.search(r'label = "fat";\s*reg = <0x[0-9a-f]+ (0x[0-9a-f]+)>',
                           S31_PARTITIONS.read_text()).group(1), 16)
PREBUILT_DIST = REPO.parent.parent / "zsdr-web" / "zsdr" / "web" / "zsdr-qt" / "dist"


class Fat:
    """FAT12/16 image: {path: bytes} of all files below the root, directories followed."""

    def __init__(self, img):
        self.img = img
        bps, self.spc, rsvd, nfats, self.root_entries, _t16, _m, fat_secs = struct.unpack_from("<HBHBHHBH", img, 11)
        self.bps = bps
        self.kind = img[54:62].decode().strip()
        self.fat = img[rsvd * bps:(rsvd + fat_secs) * bps]
        self.root_off = (rsvd + nfats * fat_secs) * bps
        self.data_off = self.root_off + self.root_entries * 32

    def next(self, c):
        if self.kind == "FAT12":
            v = struct.unpack_from("<H", self.fat, c + c // 2)[0]
            return v >> 4 if c & 1 else v & 0xFFF
        return struct.unpack_from("<H", self.fat, 2 * c)[0]

    def chain(self, cluster, size=None):
        eoc = 0xFF8 if self.kind == "FAT12" else 0xFFF8
        data, c = bytearray(), cluster
        while c and c < eoc:
            off = self.data_off + (c - 2) * self.spc * self.bps
            data += self.img[off:off + self.spc * self.bps]
            c = self.next(c)
        return bytes(data if size is None else data[:size])

    def entries(self, raw):
        lfn = {}
        for i in range(0, len(raw), 32):
            e = raw[i:i + 32]
            if e[0] == 0:
                return
            if e[11] == 0x0F:
                lfn[e[0] & 0x1F] = e[1:11] + e[14:26] + e[28:32]
                continue
            if e[11] & 0x08:
                continue
            if lfn:
                name = b"".join(lfn[k] for k in sorted(lfn)).decode("utf-16-le").split("\x00")[0]
            else:
                base, ext = e[:8].decode().rstrip(), e[8:11].decode().rstrip()
                name = base + ("." + ext if ext else "")
            lfn = {}
            cluster, size = struct.unpack_from("<HI", e, 26)
            yield name, e[11], cluster, size

    def walk(self, raw=None, prefix=""):
        raw = self.img[self.root_off:self.data_off] if raw is None else raw
        found = {}
        for name, attr, cluster, size in self.entries(raw):
            if name in (".", ".."):
                continue
            if attr & 0x10:
                found.update(self.walk(self.chain(cluster), prefix + name + "/"))
            else:
                found[prefix + name] = self.chain(cluster, size)
        return found


def make_dist(root, wasm=b"\0asm" * 3000):
    root.mkdir(parents=True)
    (root / "index.html").write_text("<html>" + "page " * 500 + "</html>")
    (root / "zsdr_core.wasm").write_bytes(wasm)
    (root / "favicon.ico").write_bytes(b"\x00\x01icon")
    (root / "sub").mkdir()
    (root / "sub" / "app.js").write_text("var a = 1;\n" * 100)
    return root


def test_www_in_the_image_is_gzip_only(tmp_path):
    dist = make_dist(tmp_path / "dist")
    stage = tmp_path / "stage"
    stage.mkdir()
    tree = mkfat.stage_www(str(dist), str(stage))
    img = mkfat.build(1024 * 1024, [], "MULTIAPP", 1, 4096, [tree])[0]
    files = Fat(bytes(img)).walk()
    assert sorted(files) == ["www/zsdr-web/favicon.ico", "www/zsdr-web/index.html.gz", "www/zsdr-web/sub/app.js.gz",
                             "www/zsdr-web/zsdr_core.wasm.gz"]
    assert gzip.decompress(files["www/zsdr-web/index.html.gz"]) == (dist / "index.html").read_bytes()
    assert gzip.decompress(files["www/zsdr-web/sub/app.js.gz"]) == (dist / "sub" / "app.js").read_bytes()
    assert files["www/zsdr-web/favicon.ico"] == b"\x00\x01icon"


def test_files_and_a_tree_share_the_root(tmp_path):
    (tmp_path / "t").mkdir()
    (tmp_path / "t" / "inner.bin").write_bytes(b"i" * 5000)
    (tmp_path / "a.llext").write_bytes(b"a" * 100)
    img = mkfat.build(256 * 1024, [str(tmp_path / "a.llext")], "MULTIAPP", 1, 4096,
                      [("data", str(tmp_path / "t"))])[0]
    assert Fat(bytes(img)).walk() == {"a.llext": b"a" * 100, "data/inner.bin": b"i" * 5000}


def test_a_directory_over_one_cluster(tmp_path):
    tree = tmp_path / "t"
    tree.mkdir()
    for k in range(150):
        (tree / f"f{k:03}.txt").write_bytes(bytes([k]))
    img = mkfat.build(1024 * 1024, [], "MULTIAPP", 1, 4096, [("t", str(tree))])[0]
    got = Fat(bytes(img)).walk()
    assert got == {f"t/f{k:03}.txt": bytes([k]) for k in range(150)}


def test_image_overflow_is_an_error(tmp_path):
    dist = make_dist(tmp_path / "dist", wasm=bytes(range(256)) * 4000)   # compresses, but not to nothing
    (dist / "noise.bin").write_bytes(__import__("os").urandom(200 * 1024))
    stage = tmp_path / "stage"
    stage.mkdir()
    tree = mkfat.stage_www(str(dist), str(stage))
    with pytest.raises(SystemExit, match="does not fit"):
        mkfat.build(128 * 1024, [], "MULTIAPP", 1, 4096, [tree])


def test_unbuilt_dist_is_refused(tmp_path):
    (tmp_path / "dist").mkdir()
    (tmp_path / "dist" / "index.html").write_text("x")
    with pytest.raises(SystemExit, match="zsdr_core.wasm"):
        mkfat.stage_www(str(tmp_path / "dist"), str(tmp_path))


def test_main_with_www_dist(tmp_path, run_main, capsys):
    dist = make_dist(tmp_path / "dist")
    out = tmp_path / "fat.img"
    run_main(mkfat, "--size", "0x100000", "--out", str(out), "--www-dist", str(dist))
    assert "www/zsdr-web/index.html.gz" in Fat(out.read_bytes()).walk()


@pytest.mark.skipif(not (PREBUILT_DIST / "index.html").is_file(), reason="no built web page next to the workspace")
def test_real_page_fits_the_s31_volume(tmp_path):
    stage = tmp_path / "stage"
    stage.mkdir()
    tree = mkfat.stage_www(str(PREBUILT_DIST), str(stage))
    img, _kind, _clusters, _data0, used = mkfat.build(S31_VOLUME, [], "MULTIAPP", 1, 4096, [tree])
    assert Fat(bytes(img)).walk()["www/zsdr-web/zsdr_core.wasm.gz"]
    assert used < S31_VOLUME
