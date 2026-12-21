# SPDX-License-Identifier: GPL-3.0-or-later
"""The web page in the CoreBoard's release image: default.nix gives the web build the page (webPage), the
release has no USB stick archive any more, and the workflows that build the image can build the page."""

import re

from conftest import REPO


def test_default_nix_gives_the_web_build_the_page_and_has_no_stick_archive():
    nix = (REPO / "default.nix").read_text()
    assert re.search(r'img\.name == "multiapp-web"\)\s*"multiapp_CONFIG_MULTIAPP_WWW_DIST=\\"\$\{webPage\}\\""', nix)
    assert "usbStick" not in nix and "zsdr-usb-stick" not in nix


def test_the_stick_archive_is_gone_from_the_release():
    for name in ("nix/stick_archive.py", "nix/usb-stick-readme.txt", "tests/host/test_stick_archive.py"):
        assert not (REPO / name).exists(), name
    for name in (".github/workflows/release.yml", ".github/release-notes.md", "nix/release.py"):
        text = (REPO / name).read_text()
        assert "usb-stick" not in text and "usbStick" not in text and "stick_archive" not in text, name


def test_the_coreboard_firmware_job_restores_qt_and_the_release_does_not_wait_for_a_stick_job():
    text = (REPO / ".github/workflows/release.yml").read_text()
    firmware = text.split("  firmware:\n", 1)[1].split("  extras:\n", 1)[0]
    assert "Restore Qt for WebAssembly" in firmware and "nix/qt_wasm_cache.sh import" in firmware
    assert "usb-stick" not in text.split("  release:\n", 1)[1].split("steps:", 1)[0]


def test_both_workflows_use_the_same_qt_cache_key():
    key = "qt-wasm-${{ hashFiles('web/zsdr-qt/nix/nixpkgs.nix', 'web/zsdr-qt/nix/qt-wasm.nix') }}"
    for name in ("release.yml", "nix.yml"):
        assert key in (REPO / ".github/workflows" / name).read_text(), name


def test_the_release_notes_name_the_web_front_runner():
    text = (REPO / ".github/release-notes.md").read_text()
    assert "zsdr-multiapp-web-@TAG@-esp32s31_function_coreboard-esp32s31.bin" in text
    assert "front runner is `vrt_49_2`" not in text
    assert "zsdr-vrt_49_2-@TAG@-esp32s31_function_coreboard" not in text


def test_the_stick_of_zsdr_web_is_opt_in_and_off_by_default():
    kconfig = (REPO / "apps/zsdr-web/Kconfig").read_text()
    block = kconfig.split("config ZSDR_WEB_USB_STICK", 1)[1].split("\nconfig ", 1)[0]
    assert "bool" in block and "default y" not in block
    conf = (REPO / "apps/zsdr-web/socs/esp32s31_hpcore.conf").read_text()
    assert "USB_HOST_STACK" not in conf
    stick = (REPO / "apps/zsdr-web/stick.conf").read_text()
    assert "CONFIG_ZSDR_WEB_USB_STICK=y" in stick and "CONFIG_USB_HOST_STACK=y" in stick


def test_sysbuild_adds_the_stick_fragment_only_on_request():
    text = (REPO / "apps/zsdr-web/sysbuild.cmake").read_text()
    assert "if(ZSDR_WEB_USB_STICK)" in text and "stick.conf" in text
