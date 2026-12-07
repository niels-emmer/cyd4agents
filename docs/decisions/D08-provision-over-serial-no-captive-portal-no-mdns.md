# D08 — Provision over the serial console; no captive portal, no mDNS in v1

**Date:** 2026-12-06 · **Status:** accepted · **Revised:** 2026-12-07 (discovery after the D16 heap recovery)

## Context

Before the device can serve anything it needs WiFi credentials, an HA base URL and token, and a
device API token. The board has a CH340 USB-serial bridge and 4 MB of flash. The options were: a
serial console, a captive-portal AP, BLE provisioning, or compile-time secrets.

It also needs to be findable on the LAN. The device must be found by a human who just flashed it and
by an agent that is only given an address.

Two measurements decide the discovery question:

- **Before [D16](D16-lvgl-clib-malloc.md)** the board was tight on DRAM: LVGL reserved a fixed 64 KB
  pool and idle free heap was ~40 KB (largest block ~30 KB). `espressif/mdns` was measured at
  **~50 KB of static DRAM** and did not fit — the prior project overflowed by 944 bytes.
- **After D16** (LVGL moved to the ESP-IDF heap) the accepted unit idles at **~85 KB free / ~55–59 KB
  largest block**. That recovery is real, but an mDNS responder at ~50 KB static would consume almost
  all of it, leaving the server and its per-request buffers with no headroom again.

## Decision

- Provisioning is three **serial console lines at 115200**, written to NVS:
  `CYDWIFI <ssid> <password>`, `CYDHA <base-url> <long-lived-token>`, `CYDTOKEN <device-token>`
  (and the single-object `CYDPROV {…}` form the browser flasher sends as its **Step 2 — Configure**,
  after the same page's **Step 1 — Flash** writes the image over that cable).
- The device prints `joined "<ssid>" ip=<ip> http://<ip>/mcp` at boot and `wifi=<ip>` in the
  heartbeat.
- **Discovery is a DHCP hostname plus a DHCP reservation.** `wifi.c` sets the STA netif hostname to
  `cyd4agents` (DHCP option 12) before the station starts, so the router's lease shows
  `cyd4agents`. When the router registers local DNS names, `cyd4agents.lan` resolves; otherwise the
  reserved IP is used directly. The MAC to reserve is **`78:1c:3c:2c:62:e4`** on the reference unit.
- **No captive portal. No mDNS. No BLE. No SSDP/UPnP, no custom UDP beacon.**
- `hostname` is exposed in the gated `device_status` and in the public discovery document
  `/.well-known/mcp.json`, so a client that already has the IP can learn the intended name without a
  second lookup.

## Why

- **It works before WiFi exists.** The serial console is the only channel that is up on first boot;
  a captive portal needs an AP, DHCP, DNS and an HTTP UI before it can configure the station.
- **The code and DRAM cost are near zero.** A line parser, NVS writes and one `esp_netif_set_hostname`
  call; no AP mode, no responder, no additional server or listening socket.
- **mDNS does not fit the budget we just recovered.** The D16 change exists to give the server ~85 KB
  idle / ~55–59 KB largest block under an 8-row screen. `espressif/mdns` at ~50 KB static would take
  most of that back. Discovery must not undo the memory work.
- **DHCP already carries a name.** Option 12 is free: the router records `cyd4agents` in the lease,
  most LAN DNS resolvers can register it, and no packet is sent that the network did not already
  expect.
- **The provisioning channel is also the recovery channel.** The same USB cable that flashes can
  re-provision a typo; there is no hidden second path.
- **Secrets stay out of the repo.** Compile-time credentials would put the WiFi password in the
  image and the build logs.

## Rejected alternatives

- **Captive portal.** An AP, a DHCP server, DNS hijacking and a configuration web UI: a large amount
  of code and RAM, and an attack surface that exists before the device is on the network.
- **mDNS (`espressif/mdns`).** Measured at ~50 KB static DRAM. On the post-D16 unit that is most of the
  ~85 KB idle recovery, so it would starve the HTTP server and the per-request buffers. It is also a
  second responder and socket to maintain for a name the router can already record. Revisit only on a
  PSRAM board (S3), where the 50 KB stops competing with the server.
- **SSDP / UPnP discovery.** Deliberately skipped: another UDP listener, multicast membership and an
  XML description document for a discovery path that desktop appliances use, not the agents and the
  one human this device serves. It also enlarges the pre-auth network surface.
- **A custom UDP broadcast/multicast beacon.** Deliberately skipped: we would own the format, the
  listening client and the firewall behaviour, and it duplicates what DHCP + a reservation already
  give us. No host daemon exists to receive it (D01).
- **BLE provisioning.** The BLE stack is large and the board has a single radio shared with WiFi;
  the setup cost outweighs typing three lines once.
- **Compile-time secrets in `sdkconfig`.** Commits credentials, breaks the “flash the same image to
  any board” property, and makes rotation a rebuild.
- **A config file on SPIFFS.** Still needs a way to write it; the serial line is that way, with less
  code.

## Consequences

- **A serial cable is required to change WiFi or HA settings.** That is acceptable for a desk device,
  and is the same cable used to flash.
- **The lease name is advisory.** A router can ignore DHCP option 12 or not provide local DNS. Use a
  reservation on the MAC so the IP is stable; `cyd4agents.lan` works only where the router registers
  leases in DNS. The IP printed on the console is always the fallback.
- The provisioning parser must tolerate SSIDs and passwords with spaces only if the line format says
  so; the current format is space-separated, so an SSID with a trailing space is not representable.
  This is a known limitation to document, not to paper over.
- The device is not discoverable by an agent that has never been told an address; the human supplies
  the reservation (MAC above) or the IP once.
