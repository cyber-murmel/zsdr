# SPDX-License-Identifier: GPL-3.0-or-later
"""The network configuration rule of the multiapp web build (apps/multiapp/src/main.c, start_fallbacks()).

The CoreBoard has an Ethernet MAC and, in the web build, the USB network class (CDC-NCM). Zephyr turns
CONFIG_NET_CONFIG_AUTO_INIT off when a USB network class is on, and that init was the only caller of
net_dhcpv4_start(). No DHCP client ran on the Ethernet. So an image with an Ethernet MAC and the NCM class
has

- a DHCP client on the Ethernet and none on the USB network (the PC at the other end is no DHCP server).

The configuration is read from the fragments sysbuild.cmake merges for the web build, the code from main.c."""

import re

from conftest import REPO

MULTIAPP = REPO / "apps/multiapp"
NET = REPO / "lib/app_common/net"
# in the order sysbuild.cmake applies them to the web build: the later one wins
WEB_FRAGMENTS = [
    MULTIAPP / "socs/esp32s31_hpcore.conf",
    NET / "net.conf",
    NET / "mcumgr.conf",
    MULTIAPP / "ncm.conf",
    MULTIAPP / "web.conf",
]
MAIN = MULTIAPP / "src/main.c"


def merged_config(paths):
    config = {}
    for path in paths:
        for line in path.read_text().splitlines():
            m = re.match(r"(CONFIG_\w+)=(.*)$", line)
            if m:
                config[m.group(1)] = m.group(2).strip('"')
            m = re.match(r"# (CONFIG_\w+) is not set", line)
            if m:
                config[m.group(1)] = "n"
    return config


def function_body(source, name):
    m = re.search(r"^static \w[\w *]*\b" + name + r"\([^)]*\)\n\{\n(.*?)^\}\n", source, re.S | re.M)
    assert m, f"no function {name} in main.c"
    return m.group(1)


def test_the_web_build_has_an_ethernet_client_and_the_ncm_class_without_auto_init():
    config = merged_config(WEB_FRAGMENTS)
    assert config["CONFIG_USBD_CDC_NCM_CLASS"] == "y"
    assert config["CONFIG_NET_DHCPV4"] == "y"
    # the Kconfig default of NET_CONFIG_AUTO_INIT is n with a USB network class: nothing may turn it on again
    assert config.get("CONFIG_NET_CONFIG_AUTO_INIT", "n") != "y"


def test_the_dhcp_client_runs_on_the_ethernet_and_never_on_the_usb_network():
    source = MAIN.read_text()
    assert len(re.findall(r"net_dhcpv4_start\(", source)) == 1
    assert "net_dhcpv4_start(ethernet)" in function_body(source, "start_dhcp_client")
    starts = re.findall(r"start_dhcp_client\(([^)]*)\)", function_body(source, "start_fallbacks"))
    assert starts == ["ethernet"]


def test_the_dhcp_client_is_left_to_the_auto_init_when_that_runs():
    body = function_body(MAIN.read_text(), "start_dhcp_client")
    assert re.search(r"IS_ENABLED\(CONFIG_NET_CONFIG_AUTO_INIT\)", body)
