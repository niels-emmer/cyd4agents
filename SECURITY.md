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
- read and write **Home Assistant** state (lights, climate, scenes), and list all scenes on demand,
- hold a Home Assistant **long-lived access token** in NVS.

It cannot execute shell commands, install anything, or reach outside the LAN on its own. The worst
realistic outcome of a compromise is an attacker who can toggle lights, change what the panel shows,
and — through HA — do anything that particular HA token is allowed to do.

## Controls

| Control | What it does |
|---|---|
| **Bearer token on every route except three public ones** | One gate in front of the HTTP surface (I8). Exactly `GET /health`, `GET /` (static landing page) and `GET /.well-known/mcp.json` (discovery) are public ([D14](docs/decisions/D14-intentional-public-routes.md)); everything else, including the catch-all, is gated and the token compare is constant-time. A route registered outside it is a defect. |
| **Plain HTTP on a trusted LAN** | Deliberate; TLS is absent because the ESP32 has no PSRAM and a server handshake does not fit (D07). Not safe on an untrusted network. |
| **Secrets only in NVS** | WiFi password, HA long-lived token and device API token are written over the serial console, never compiled in, never in the repo, never in a screen document (I9). |
| **Bounded parsing** | Fixed buffers, in-place JSON cursor, 4 KB request cap, 3 KB screen cap, 8 rows. Malformed or oversized input is rejected with `400`, not partially applied (I3). |
| **Explicit HA targets** | Every HA *action* names its own entity and service; there is no default entity, no wildcard, no "admin" path (D04). `ha_scenes` is a read-only listing through one fixed, caller-input-free template (D15). |
| **No OTA** | Firmware changes require physical USB access (I12). There is no remote update path to attack. |
| **No runtime dependency** | The Node toolchain is build/flash/provision only; a compromised build machine is out of the runtime threat model. |

## Threat model summary

Full STRIDE table: [`docs/threat-models/device.md`](docs/threat-models/device.md).

Three trust boundaries:

```
agent / MCP client ──HTTP + bearer──► device ──HTTP + HA token──► Home Assistant
                                         ▲
                              USB serial │ (provisioning + flashing, physical)
```

- **LAN → device.** Anyone on the LAN can attempt a request. The bearer token is the only
  authentication; there is no TLS, so the token crosses the wire in clear text.
- **device → HA.** The device holds a long-lived token and can call any service that token permits.
  The token's HA-side scope is the real blast radius.
- **Physical → device.** USB serial can provision and reflash. Physical access is game over, by
  design (no secure boot, no flash encryption in v1).

## Accepted risks (v1)

- **Plaintext HTTP on the LAN.** A passive sniffer on the same network sees screen data, event data
  and the bearer token. Accepted: home LAN, single device, disclosure-only unless the attacker also
  has the HA token — which they would obtain from the same sniffed traffic or from HA itself.
- **No TLS.** Measured constraint, not laziness: a TLS handshake needs roughly 40 KB of heap the
  board does not have. Revisit only on a PSRAM (ESP32-S3) variant.
- **Three public routes.** `/health`, `/` and `/.well-known/mcp.json` are intentionally
  unauthenticated so a human and an agent can discover the device before they have a token. They
  return liveness, a static page and the endpoint/protocol/tool count — no state and no credential.
  The catch-all is gated, so an unauthenticated caller cannot enumerate routes.
- **Long-lived HA token in NVS.** NVS is not encrypted in v1. Anyone who can read flash can read the
  token. Mitigation is HA-side: issue a token scoped to the entities the panel uses, and revoke it if
  the device is lost.
- **Physical access.** Serial console provisioning means a USB cable can rewrite WiFi and HA
  credentials. Accepted for a device that lives on a desk in the same house.
- **No rate limiting beyond the HTTP worker pool.** A LAN host can hammer the device; the outcome is
  a reboot or a dropped request, not data loss.
- **Event ring is RAM-only.** It is lost on reboot, so there is no tamper-evident history (deferred,
  D05).

## Handling secrets

- Provision with `CYDTOKEN <device-token>` and `CYDHA <base-url> <ha-token>` over serial at 115200.
  Both land in NVS. Do not echo them into shell history if you can avoid it, and never paste them into
  an agent prompt.
- The repository contains **placeholders only**: `<ssid>`, `<ha-token>`, `<device-token>`.
- CI runs `npm run check:secrets`. If it flags anything, treat it as a real finding.
- HA can also be configured at runtime with `ha_config_set` / `POST /api/ha/config`. The token is
  write-only: `ha_config_get` returns only `hasToken`. To rotate, call it with the new token (or
  re-provision the serial line), then revoke the old token in Home Assistant. There is no way to read
  a token back out of the device over the network.

## Out of scope

Internet exposure; multi-tenant use; hostile-LAN operation; hardware tampering; supply-chain attacks
on the Docker image or ESP-IDF; vulnerabilities in Home Assistant itself.
</content>
