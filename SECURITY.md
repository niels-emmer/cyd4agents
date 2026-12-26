# Security policy

## Reporting

Report vulnerabilities privately via **GitHub Security Advisories** on this repository, or by email
to the maintainer address on the GitHub profile. Do not open a public issue. Expect an initial
response within 7 days.

This is a hobby-scale, single-user device that controls lights in a home. It is not a hardened
appliance and does not claim to be one. The threat model is written down so the limits are explicit
rather than discovered in an incident.

## What the thing is, security-wise

A small HTTP server on the LAN that can:

- change what is displayed on a 320×240 screen,
- read and write **Home Assistant** state (lights, climate, scenes), list scenes/entities on demand,
  and fire a fixed-name Home Assistant event from a screen's `ha_event` action,
- hold a Home Assistant **long-lived access token** in NVS.

It cannot execute shell commands or install anything. Its only outbound traffic is to Home Assistant
on the LAN, DNS, and SNTP (`pool.ntp.org`, UDP 123) so timestamps, the clock row/footer, quiet hours
and scheduled alerts have a wall clock; it
accepts no inbound connection from the internet. The worst realistic outcome of a compromise is an
attacker who can toggle lights, change what the panel shows, and — through HA — do anything that
particular HA token is allowed to do.

## Controls

| Control | What it does |
|---|---|
| **Bearer token on every route except three public ones** | One gate in front of the HTTP surface (I8). Exactly `GET /health`, `GET /` (static landing page) and `GET /.well-known/mcp.json` (discovery) are public ([D14](docs/decisions/D14-intentional-public-routes.md)); everything else, including the catch-all, is gated and the token compare is constant-time. A route registered outside it is a defect. `/health` returns only `{"ok":true,"uptime":…}`; firmware/IP/heap/HA detail moved behind the gate (`device_status`) so an unauthenticated host cannot fingerprint the build. |
| **Debug endpoints are compiled out of release images** | `/debug/screen.ppm` and `/debug/click` are wrapped in `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS`, default `n` in [`firmware/sdkconfig.defaults`](firmware/sdkconfig.defaults). A release image registers no `/debug/*` route, so a token holder cannot replay a tap, trigger an HA action, self-answer an `ask` prompt or dump the framebuffer. A development build may opt in (docs/DEVELOPMENT.md); that build is not a release. |
| **Heap guard checks the decoded tool name** | The transport's pre-scan matches the literal quoted tool name, which a JSON escape (`screen\u005fset`) evades. `mcp.c` re-checks `cyd_tool_is_heavy()` and `cyd_heap_guard_admit()` on the decoded name at the shared response chokepoint, and `mcp_post()` returns the same structured `503` the pre-scan does, so REST and MCP are symmetric. |
| **One blocking wait at a time** | `ask`/`wait_for_answer` and `/api/events/wait` take a single atomic waiter slot before cloning the request. A second concurrent wait is refused with `503 {"error":"another blocking wait is in progress"}` instead of parking another 6 KB task; the device has one pending prompt anyway. |
| **The server starts on every boot; the network surface does not** | Since [I15](docs/INVARIANTS.md) the HTTP server is started even on a board with no stored credentials (it is what removes the unprovisioned reset loop, F17). It has no reachable interface until the station joins, so an unprovisioned board answers nothing over the LAN; once it joins, the bearer gate and the three public routes are exactly as described above. |
| **Plain HTTP on a trusted LAN** | Deliberate; TLS is absent because the ESP32 has no PSRAM and a server handshake does not fit (D07). Not safe on an untrusted network. |
| **Secrets only in NVS** | WiFi password, HA long-lived token and device API token are written over the serial console, never compiled in, never in the repo, never in a screen document (I9). |
| **Bounded parsing** | Fixed buffers, in-place JSON cursor, 4 KB request cap, 3 KB screen cap, 8 rows. Malformed or oversized input is rejected with `400`, not partially applied (I3). |
| **Explicit HA targets** | Every HA *action* names its own entity and service; there is no default entity, no wildcard, no "admin" path (D04). An `entity` row acts only on its own `entity`, and its sheet can only pick a service from the compile-time table for a whitelisted domain — a caller cannot name a service or another entity. `ha_scenes` and `ha_entities` are read-only listings through one fixed, caller-input-free template each (D15); `ha_entities` rejects an unlisted domain before any request. An `ha_event` action fires only a validated `[a-z0-9_]+` event name on the configured HA endpoint with a ≤40-char JSON-escaped string payload — never a caller-chosen URL (D21). |
| **Validated device configuration** | `display_config` (`GET`/`POST /api/display`) changes only display policy (quiet window/brightness, fixed UTC offset, theme schedule) behind the bearer gate; strict types and ranges, no secret stored or returned, heap-guarded set path. `alert {at}` is bounded (≤24 h ahead, synced clock) and RAM-only. |
| **Durable event history, untrusted on load** | The newest 64 events persist on SPIFFS with wall-clock `at` (D19); the journal is appended/compacted only from the 500 ms housekeeping tick, never the renderer (I17/D24), and is validated on load (header magic/size, 64-record cap, NUL-checked fields, seq != 0). No credential is stored in it. |
| **Fixed outbound clock call** | Message timestamps sync from one compile-time SNTP server (`pool.ntp.org`, UDP 123); the server is not caller-configurable and the wall clock is display metadata only (no auth, expiry or timeout reads it). |
| **No OTA** | Firmware changes require physical USB access (I12). There is no remote update path to attack. |
| **No runtime dependency** | The Node toolchain is build/flash/provision only; a compromised build machine is out of the runtime threat model. |

## Threat model summary

Full STRIDE table: [`docs/threat-models/device.md`](docs/threat-models/device.md).

Trust boundaries:

```
agent / MCP client ──HTTP + bearer──► device ──HTTP + HA token──► Home Assistant
                                         │  ▲        └──SNTP UDP 123──► pool.ntp.org
                              USB serial │ (provisioning + flashing, physical)
```

- **LAN → device.** Anyone on the LAN can attempt a request. The bearer token is the only
  authentication; there is no TLS, so the token crosses the wire in clear text.
- **device → HA.** The device holds a long-lived token and can call any service that token permits.
  The token's HA-side scope is the real blast radius.
- **device → NTP.** Unauthenticated SNTP sets the wall clock for timestamps, the clock row/footer,
  quiet hours and scheduled alerts; the clock is display/UX metadata only and no security decision
  reads it (timeouts, lifetimes and timer deadlines use the monotonic boot clock).
- **Physical → device.** USB serial can provision and reflash. Physical access is game over, by
  design (no secure boot, no flash encryption in v1).

## Accepted risks (v1)

- **Plaintext HTTP on the LAN.** A passive sniffer on the same network sees screen data, event data
  and the bearer token. Accepted: home LAN, single device, disclosure-only unless the attacker also
  has the HA token — which they would obtain from the same sniffed traffic or from HA itself.
- **No TLS.** Measured constraint, not laziness: a TLS handshake needs roughly 40 KB of heap the
  board does not have. Revisit only on a PSRAM (ESP32-S3) variant.
- **Three public routes.** `/health`, `/` and `/.well-known/mcp.json` are intentionally
  unauthenticated so a human and an agent can discover the device before they have a token.
  `/health` now returns only `{ok,uptime}` (no firmware version, IP, heap or WiFi state); discovery
  returns the endpoint/protocol/auth/DHCP-hostname/tool count. No state and no credential. The
  catch-all is gated, so an unauthenticated caller cannot enumerate routes.
- **Long-lived HA token in NVS.** NVS is not encrypted in v1. Anyone who can read flash can read the
  token. Mitigation is HA-side: issue a token scoped to the entities the panel uses, and revoke it if
  the device is lost.
- **Physical access.** Serial console provisioning means a USB cable can rewrite WiFi and HA
  credentials. Accepted for a device that lives on a desk in the same house.
- **No rate limiting beyond the HTTP worker pool.** A LAN host can hammer the device; the outcome is
  a reboot or a dropped request, not data loss. An authenticated token holder can also write NVS
  repeatedly (`display_config`/`set_brightness`) — flash wear, not a new capability.
- **Event history is durable but unattributed.** The newest 64 events persist on SPIFFS with a
  device-stamped wall-clock `at` when SNTP has synced (D19) and survive a reboot, but there is no
  actor field and no tamper-evident signature: anyone with the device token can read it and the
  human at the panel is anonymous. Accepted for a single-user panel.
- **Unauthenticated SNTP.** A spoofed NTP reply can shift displayed timestamps, the clock
  row/footer, quiet-hours/theme timing and when a scheduled `alert {at}` appears; all are display/UX
  metadata and no security decision (or monotonic timer/lifetime) uses the wall clock. Accepted
  (D18/D23).

## Handling secrets

- Provision with `CYDTOKEN <device-token>` and `CYDHA <base-url> <ha-token>` over serial at 115200.
  Both land in NVS. Do not echo them into shell history if you can avoid it, and never paste them into
  an agent prompt. The browser flasher is the same path over USB: the two-step page generates the
  32-hex token with the platform CSPRNG and writes it down the cable; it is never logged, never put in
  a URL and never written to browser storage.
- The repository contains **placeholders only**: `<ssid>`, `<ha-token>`, `<device-token>`.
- CI runs `npm run check:secrets`. It covers private keys, cloud/forge tokens, the HA JWT shape,
  real-value provisioning lines, `Bearer <16-64 hex>` values, a `device_token` field and any bare
  **exactly 32-hex** string (the generated device-token shape). Hashes (40/64 hex) and the 34-digit
  model fixture do not match, so the rule does not cry wolf on test vectors; a 32-hex string in prose
  still should be treated as a token. If the scan flags anything, treat it as a real finding.
- HA can also be configured at runtime with `ha_config_set` / `POST /api/ha/config`. The token is
  write-only: `ha_config_get` returns only `hasToken`. To rotate, call it with the new token (or
  re-provision the serial line), then revoke the old token in Home Assistant. There is no way to read
  a token back out of the device over the network.

## Out of scope

Internet exposure; multi-tenant use; hostile-LAN operation; hardware tampering; supply-chain attacks
on the Docker image or ESP-IDF; vulnerabilities in Home Assistant itself.
</content>
