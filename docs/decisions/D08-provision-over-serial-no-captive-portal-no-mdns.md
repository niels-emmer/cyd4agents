# D08 — Provision over the serial console; no captive portal, no mDNS in v1

**Date:** 2026-12-06 · **Status:** accepted

## Context

Before the device can serve anything it needs WiFi credentials, an HA base URL and token, and a
device API token. The board has a CH340 USB-serial bridge and 4 MB of flash. The options were: a
serial console, a captive-portal AP, BLE provisioning, or compile-time secrets.

It also needs to be findable on the LAN. The prior project tried mDNS and measured that
`espressif/mdns` overflowed DRAM by 944 bytes on this board — there is no PSRAM to absorb it.

## Decision

- Provisioning is three **serial console lines at 115200**, written to NVS:
  `CYDWIFI <ssid> <password>`, `CYDHA <base-url> <long-lived-token>`, `CYDTOKEN <device-token>`.
- The device prints `joined "<ssid>" ip=<ip> http://<ip>/mcp` at boot and `wifi=<ip>` in the
  heartbeat.
- **No captive portal. No mDNS. No BLE.** Discovery is a DHCP reservation or a static lease.

## Why

- **It works before WiFi exists.** The serial console is the only channel that is up on first boot;
  a captive portal needs an AP, DHCP, DNS and an HTTP UI before it can configure the station.
- **The code and DRAM cost are near zero.** A line parser and NVS writes; no AP mode, no responder,
  no additional server.
- **mDNS does not fit.** The responder failed to link on the prior board by 944 bytes; the device
  already publishes its address three ways.
- **The provisioning channel is also the recovery channel.** The same USB cable that flashes can
  re-provision a typo; there is no hidden second path.
- **Secrets stay out of the repo.** Compile-time credentials would put the WiFi password in the
  image and the build logs.

## Rejected alternatives

- **Captive portal.** An AP, a DHCP server, DNS hijacking and a configuration web UI: a large amount
  of code and RAM, and an attack surface that exists before the device is on the network.
- **mDNS.** Measured and rejected on this board (prior D14); it has no consumer here, because the
  agent is given the URL and a human can read the console.
- **BLE provisioning.** The BLE stack is large and the board has a single radio shared with WiFi;
  the setup cost outweighs typing three lines once.
- **Compile-time secrets in `sdkconfig`.** Commits credentials, breaks the “flash the same image to
  any board” property, and makes rotation a rebuild.
- **A config file on SPIFFS.** Still needs a way to write it; the serial line is that way, with less
  code.

## Consequences

- **A serial cable is required to change WiFi or HA settings.** That is acceptable for a desk device,
  and is the same cable used to flash.
- **The URL can change** if the DHCP lease does. Use a reservation; there is no name to look up.
- The provisioning parser must tolerate SSIDs and passwords with spaces only if the line format says
  so; the current format is space-separated, so an SSID with a trailing space is not representable.
  This is a known limitation to document, not to paper over.
- The device is not discoverable by an agent that has never been told its address; the human supplies
  it once.
</content>
