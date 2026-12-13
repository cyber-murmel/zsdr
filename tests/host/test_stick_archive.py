# SPDX-License-Identifier: GPL-3.0-or-later
"""nix/stick_archive.py and the places that name the USB stick archive: the release's zip of the
zsdr-web page (default.nix usbStick), the workflows that build and publish it."""

import zipfile

from conftest import REPO, load

stick = load("nix/stick_archive.py")
release = load("nix/release.py")

NAME = "zsdr-usb-stick-v1.2.3.zip"


def make_dist(tmp_path):
    dist = tmp_path / "dist"
    dist.mkdir()
    (dist / "index.html").write_text("<html>zsdr-web</html>" * 50)
    (dist / "zsdr_core.wasm").write_bytes(b"\0asm" * 4000)
    (dist / "zsdr_qt.js").write_text("var a = 1;\n" * 200)
    readme = tmp_path / "readme.txt"
    readme.write_text("unpack in the root\n")
    return dist, readme


def build(tmp_path, out_name="stick.zip"):
    dist = tmp_path / "dist"
    if not dist.exists():
        make_dist(tmp_path)
    out = tmp_path / out_name
    stick.build_archive(dist, tmp_path / "readme.txt", out)
    return out


def test_the_archive_makes_www_zsdr_web_with_gz_copies_and_a_readme(tmp_path):
    names = zipfile.ZipFile(build(tmp_path)).namelist()

    assert stick.README_NAME in names
    for page in ("index.html", "zsdr_core.wasm", "zsdr_core.wasm.gz", "index.html.gz"):
        assert f"www/zsdr-web/{page}" in names
    # Unpacked in the root of the stick: nothing above www/.
    assert all(n == stick.README_NAME or n.startswith("www/zsdr-web/") for n in names)


def test_the_archive_has_the_bytes_of_install_www(tmp_path):
    install_www = load("apps/zsdr-web/tools/install_www.py")
    archive = zipfile.ZipFile(build(tmp_path))
    expected = tmp_path / "expected"
    install_www.install(tmp_path / "dist", expected)

    for path in expected.rglob("*"):
        if path.is_file():
            member = "www/zsdr-web/" + path.relative_to(expected).as_posix()
            assert archive.read(member) == path.read_bytes(), member


def test_the_same_page_gives_the_same_archive_bytes(tmp_path):
    first = build(tmp_path, "a.zip").read_bytes()
    second = build(tmp_path, "b.zip").read_bytes()
    assert first == second


def test_the_release_names_the_archive_by_the_tag():
    assert release.usb_stick_name("v1.2.3") == NAME


def test_default_nix_builds_the_archive_under_the_release_name():
    nix = (REPO / "default.nix").read_text()
    assert "zsdr-usb-stick-v${version}.zip" in nix
    assert "usbStick" in nix.split("passthru", 1)[1]


def test_the_release_workflow_builds_checks_and_publishes_the_archive():
    text = (REPO / ".github/workflows/release.yml").read_text()
    assert "nix-build -A usbStick" in text
    assert "unzip -Z1" in text and "www/zsdr-web/index.html" in text and "zsdr_qt.wasm.gz" in text
    assert "usb-stick" in text.split("  release:\n", 1)[1].split("steps:", 1)[0]  # needs
    assert text.count("stick/*") >= 2  # the dry run's artifact and the release


def test_both_workflows_use_the_same_qt_cache_key():
    key = "qt-wasm-${{ hashFiles('web/zsdr-qt/nix/nixpkgs.nix', 'web/zsdr-qt/nix/qt-wasm.nix') }}"
    for name in ("release.yml", "nix.yml"):
        assert key in (REPO / ".github/workflows" / name).read_text(), name


def test_the_release_notes_name_the_archive_and_the_web_front_runner():
    text = (REPO / ".github/release-notes.md").read_text()
    assert "zsdr-usb-stick-@TAG@.zip" in text
    assert "zsdr-multiapp-web-@TAG@-esp32s31_function_coreboard-esp32s31.bin" in text
    assert "front runner is `vrt_49_2`" not in text
    assert "zsdr-vrt_49_2-@TAG@-esp32s31_function_coreboard" not in text
