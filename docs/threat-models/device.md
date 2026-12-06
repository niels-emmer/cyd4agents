# Threat model — the on-device server

Scope: the v1 device as a network service. Design-time model; the point-in-time review counterpart is
[`../DEBUGGING.md`](../DEBUGGING.md) plus the audit in [`../AUDIT.md`](../AUDIT.md). **Status:
implemented v1** (the deployment's HA is unconfigured, which only removes capability from the model).

The product has no host daemon and no cloud component. The only runtime system is the ESP32, the
agent that talks to it, and Home Assistant.

## Data flow

```
agent / MCP client ──HTTP :80 + bearer──► device ──HTTP + HA token──► Home Assistant
        (LAN)                              │  ▲
                                           │  └── SPIFFS: screen, two slots
                                           │      NVS: WiFi, HA URL, HA token, device token
                                           │
                                 USB serial│ (provisioning, flashing — physical)
                                           ▼
                                        human
```

## Assets

| Asset | Why it matters | Where it lives |
|---|---|---|
| **HA long-lived token** | Can call any HA service the token permits | NVS (plaintext) |
| **Device API token** | Grants full control of the device surface | NVS (plaintext) |
| **Screen data** | Room names, temperatures, presence, scene names; privacy-relevant | RAM + SPIFFS |
| **Event data** | What the human tapped and when | RAM only |
| **Firmware** | Defines the whole behaviour | flash (no secure boot) |
| **WiFi password** | Network access | NVS (plaintext) |

## Trust boundaries

| # | Boundary | Why it matters |
|---|---|---|
| B1 | **LAN → device HTTP** | Any LAN host can attempt a request; the link is plaintext, so the bearer token crosses the wire in clear text |
| B2 | **device → Home Assistant** | The device holds a long-lived token and can call services; HA's own authorization is the real limit |
| B3 | **agent → device** | The agent is semi-trusted: it can rewrite the screen, raise prompts and call HA through the device |
| B4 | **physical → device (USB serial)** | Serial can provision credentials and reflash; physical access is effectively root |
| B5 | **flash → runtime** | NVS and the app image are not encrypted; reading flash reveals tokens and firmware |

## STRIDE

| # | STRIDE | Threat | Control | Status |
|---|---|---|---|---|
| 1 | Spoofing | A LAN host calls the API as if it were the agent | Bearer token on every `/api/*`, `/mcp` POST and `/debug/*` route; `401` before JSON-RPC. Compare is `strcmp` (non-constant-time), accepted on a trusted LAN; `/` is a public health alias and unknown paths return an unauth `404` | mitigated (I8; see AUDIT) |
| 2 | Spoofing | A rogue device answers at the expected IP and receives screen data | Device token; worst case is screen disclosure, no HA capability | accepted (residual) |
| 3 | Tampering | A screen document carries pixels, coordinates or a credential-like field to alter behaviour | Parser rejects unknown fields with `400`; model has no such fields (I2/I3) | mitigated |
| 4 | Tampering | A request or response is altered in transit | None — plain HTTP | accepted (LAN) |
| 5 | Repudiation | “Who changed the screen / toggled the light?” | No audit log on device; events carry `rowId`/kind but no authenticated identity | accepted (single user) |
| 6 | Info disclosure | A LAN sniffer reads screen data, events or the bearer token | None at transport; token is the main exposure | accepted (D07) |
| 7 | Info disclosure | A stolen/lost device leaks the HA token from NVS | No flash encryption; HA-side token scoping and revocation is the mitigation | accepted (residual) |
| 8 | Info disclosure | Tokens appear in logs, a screen document or an agent prompt | Tokens read from NVS at use time; never serialised; secret scan in CI; no credential field in the schema (I9) | mitigated |
| 9 | DoS | A LAN host floods requests and starves the HTTP worker | HTTP worker pool + a 25 s cap on blocking calls; outcome is dropped requests or a reboot, not data loss | accepted |
| 10 | DoS | An oversized/malformed JSON body exhausts memory | 4 KB body cap, 3 KB screen cap, in-place parse, no malloc (I3); reject whole, never partial | mitigated |
| 11 | DoS | A flood of `ask` calls keeps replacing the prompt | One pending prompt (I4); replacement is bounded and evented; no queue | mitigated |
| 12 | EoP | A compromised agent calls `ha_call` to unlock a door or change a thermostat | The device proxies only what the request names; the **HA token's scope** is the real boundary. Scope the token narrowly and do not give the panel `lock`/`alarm` domains | mitigated by deployment |
| 13 | EoP | Path traversal or injection through a row id, entity, service or label | Screen ids validated by slug regex; labels/data never interpolate into a request. **Gap:** `ha_call` `domain`/`service` are length-bounded but not charset-validated before the URL/body (AUDIT) | partial |
| 14 | EoP | An attacker on the LAN uses the device as a proxy to reach HA services it should not | Same as #12: the token's HA authorization is the limit; there is no device-side privilege escalation | accepted (residual) |
| 15 | EoP | Physical USB access reflashes the device or rewrites credentials | None — USB is root by design; no secure boot, no flash encryption | accepted (B4) |
| 16 | DoS | HA is slow/down and the poller blocks the renderer | HA on its own task, bounded timeouts, rows render `—`, retries back off (I11) | mitigated |
| 17 | Tampering | A torn SPIFFS write leaves a half-screen | Two slots + read-back + NVS pointer commit; boot falls back to the other slot (I6) | mitigated |

## Accepted risks

- **Plaintext HTTP on the LAN.** The token and all data are visible to a passive sniffer. Rationale:
  no PSRAM, TLS handshake does not fit; home LAN; the HA token is the real capability and is scoped
  separately (D07).
- **Non-constant-time bearer comparison.** `authorised()` uses `strcmp`; a timing side channel exists
  in theory. Accepted because the token crosses a plaintext LAN anyway and the attacker is already on
  the trusted network (D07). A constant-time compare is a cheap future fix.
- **Public `/` alias and unauthenticated `404`.** `GET /` returns the same health body as `/health`,
  and unknown paths return `404` without auth. Neither exposes data beyond liveness and route
  existence; both are departures from "/health is the only public route" (I8).
- **No flash encryption / secure boot.** A stolen device yields the HA token and firmware. Mitigation
  is HA-side scoping and revocation, not on-device crypto.
- **Physical access is root.** Serial provisioning and flashing are unauthenticated by design; the
  device lives in the owner's home.
- **No device-side audit log.** Events are RAM-only and unattributed; there is no tamper-evident
  history. Accepted for a single-user panel (D05).
- **A hostile agent with the token can control whatever HA permits.** The device is a proxy; it does
  not add an authorization layer beyond naming the target. Scope the HA token to the entities the
  panel needs.

## Mitigations that must not regress

1. The bearer gate wraps **every** non-`/health` route; a route added outside it is a defect (I8).
2. The JSON parser has **no field** that can carry a credential into the model or a log (I3/I9).
3. `ha_call` builds its URL from `domain`/`service` and passes `entity_id` in the body. **Gap:** those
   fields need charset validation; today they are length-bounded only (AUDIT).
4. Tokens are read from NVS at use time and never printed after first-boot provisioning;
   `check:secrets` runs in CI.
5. Blocking prompts must not wedge the server (I10). **Gap:** v1 holds one HTTP worker for the ≤25 s
   wait instead of using the async handler; the worker pool keeps other requests alive (AUDIT).

## Open questions

- **HA token scope.** The exact HA user/permissions for the long-lived token are a deployment choice;
  the docs recommend the narrowest set that covers the bound entities.
- **Rate limiting.** There is no request budget beyond the worker pool; whether to add one is a
  post-M6 question, and it must not cost DRAM the model needs.
- **Secure boot on a future board.** Out of scope here; a PSRAM/S3 variant would reopen D07 and this
  model together.
</content>
