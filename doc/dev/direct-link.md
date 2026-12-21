# Direct link without a router

<!-- nav-start -->
Previous: [Browser SDR (zsdr-web)](zsdr-web.md) · Up: [Reference](index.md) · Next: [Repository layout](repository-layout.md)
<!-- nav-end -->

A board on a direct cable or a USB network link gives itself addresses that a browser can open. This page shows what the board does and what the host needs.

## What the board does

On a network with a router the board takes its addresses by DHCP and IPv6 autoconfiguration.

On a direct cable the board waits 5 to 7 seconds for a router. If none answers, it helps itself (`CONFIG_APP_NET_FALLBACK`):

- It announces a private IPv6 prefix (`fd...`) and takes the address `::1` in it. The host configures itself from the prefix. The board never offers itself as a default route.
- It takes an IPv4 link-local address (`169.254.x.y`).

Both come from the chip's device ID and stay the same for a board. The log shows them. They go away when a DHCP lease or an IPv6 router appears.

## Open the board

`http://zsdr.local/` finds a board and redirects to its own name, `http://zsdr<mac>.local/`. Boards probe for the name when they come up: the first on a network gets `zsdr.local`, the second `zsdr-2.local`, the third `zsdr-3.local`. Each of these redirects to the board's own name, so the page stays with that board. The console logs the name a board claimed.

The web images, multiapp's web build and zsdr-web, also advertise their HTTP server over DNS-SD as `_http._tcp`, with instance `zsdr<mac>` and TXT `path=/`. `avahi-browse -rt _http._tcp` lists every board with its address and port. So do GUI browsers: Avahi Discovery (`avahi-discover`), or Bonjour Browser and the Safari Bonjour list on macOS.

While vrt_49_2 runs in multiapp's web build, the board also advertises its VITA 49.2 stream as `_vita49._udp` on UDP 4992. The TXT keys are `txtvers=1`, `proto=vita49.2` and `tx=0`. `avahi-browse -rt _vita49._udp` lists those boards.

A service that opens is announced to the network at once (and again after one second), so a running browser lists it without asking. When the app stops, the board sends a goodbye (the records with TTL 0). The listing then goes away within a second, not after the 75 minutes of the PTR record's TTL. A board that loses power or its link cannot say goodbye: its entry stays until the TTL runs out.

On a direct link `http://[fd...::1]/` opens it too. A browser cannot open the board's `fe80::...` address, because a URL has no place for the interface it needs.

## Set up the host

The host must accept the addresses. With NetworkManager, set the profile of the direct connection:

```
nmcli connection modify "<profile>" ipv6.method auto ipv4.method auto ipv4.link-local fallback
nmcli connection up "<profile>"
```

A profile with `ipv6.method link-local` ignores the board's prefix. `ipv4.link-local fallback` needs NetworkManager 1.52 or later.

`.local` names need mDNS lookup on the host. On NixOS `services.avahi.nssmdns4` covers the IPv4 address and `services.avahi.nssmdns6` the IPv6 one.

## Over USB (CoreBoard S31)

The OTG port of the CoreBoard is a USB network card (CDC-NCM) in `multiapp` with the `USB 1` profile of `vrt_49_2` and in the web build. It needs no router and no Ethernet cable, and runs beside the Ethernet port: each of the two interfaces falls back to a link-local address on its own.

- The OTG HS port is the USB-A socket J4 and the board drives its VBUS whenever it has power. Use a cable with VBUS cut (tape pin 1 of the plug, or a cable made for it) from J4 to a USB port of the host, and power the board from its USB-C connector. A cable that carries VBUS would connect the two supplies.
- On the bench of this project the port goes to a small Linux computer (the benchbox) that has the other end of the network link.
- The host sees a new network interface. NetworkManager takes a link-local address for it (169.254.x.x), as for a direct Ethernet cable, then `zsdr.local` answers on it like on Ethernet.
- 20 MS/s fit the USB link; 40 MS/s needs the Ethernet port.
- Not verified on hardware yet: a client that reaches the board over USB is answered on the Ethernet interface of the board when both carry a 169.254 address.

## Troubleshooting

After you plug in the cable, the board waits 5 to 7 seconds before it takes its addresses. A browser that asks earlier gets no answer.

Chromium can remember that failed lookup and keep saying the name is not found. Clear its host cache at `chrome://net-internals/#dns`, or restart the browser, then reload.

`getent hosts zsdr.local` and `avahi-resolve -n zsdr.local` show whether the host itself finds the board.

## Further reading

- **Use it:** [The web build of multiapp](../apps/multiapp/web-build.md): flash the image that serves the page.

<!-- nav-start -->
Previous: [Browser SDR (zsdr-web)](zsdr-web.md) · Up: [Reference](index.md) · Next: [Repository layout](repository-layout.md)
<!-- nav-end -->
