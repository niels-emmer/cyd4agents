# Threat model — the on-device server

Scope: the v1 device as a network service. Design-time model; the point-in-time review counterpart is
[`../DEBUGGING.md`](../DEBUGGING.md) plus the audit in [`../AUDIT.md`](../AUDIT.md). **Status:
implemented v1** (Home Assistant is configured on the accepted reference unit; the design is unchanged
by that, it only exercises the HA path).

The product has no host daemon and no cloud component. The only runtime system is the ESP32, the
agent that talks to it, and Home Assistant. The device makes one outbound internet request of its
own: SNTP to `pool.ntp.org` (UDP 123) to set the wall clock (message/event timestamps, the clock row
and footer, quiet hours and scheduled alerts).

## Data flow

```
agent / MCP client ──HTTP :80 + bearer──► device ──HTTP + HA token──► Home Assistant
        (LAN)                              │  ▲
                                           │  ├── UDP 123 SNTP ──► pool.ntp.org (internet)
                                           │  ├── SPIFFS: screen (two slots) + event journal
                                           │  └── NVS: WiFi, HA URL, HA token, device token,
                                           │           brightness, display policy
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
| **Event data** | What the human tapped and when (newest 64 + `at`) | RAM ring + SPIFFS journal |
| **Display policy config** | Quiet window, brightness, UTC offset, theme schedule (non-secret) | NVS |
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
| B6 | **device → NTP (internet)** | Unauthenticated UDP 123 to `pool.ntp.org`; a spoofed reply can shift displayed timestamps (message `ts`, event `at`, the clock row and footer), when quiet hours / the night theme apply, and when a scheduled `alert {at}` shows — all UX metadata; timeouts, prompt expiry and timer deadlines use the monotonic boot clock |

## STRIDE

| # | STRIDE | Threat | Control | Status |
|---|---|---|---|---|
| 1 | Spoofing | A LAN host calls the API as if it were the agent | Bearer token on every route except `/health`, `/` and `/.well-known/mcp.json`; `401` before JSON-RPC. Compare is constant-time. The catch-all is gated, so unknown paths are not enumerable | mitigated (I8, D14) |
| 2 | Spoofing | A rogue device answers at the expected IP and receives screen data | Device token; worst case is screen disclosure, no HA capability | accepted (residual) |
| 3 | Tampering | A screen document carries pixels, coordinates or a credential-like field to alter behaviour | Parser rejects unknown fields with `400`; model has no such fields (I2/I3) | mitigated |
| 4 | Tampering | A request or response is altered in transit | None — plain HTTP | accepted (LAN) |
| 5 | Repudiation | “Who changed the screen / toggled the light?” | No audit log on device; the durable event history (newest 64, D19) carries `row`/kind/`at` but no authenticated identity and is not tamper-evident | accepted (single user) |
| 6 | Info disclosure | A LAN sniffer reads screen data, events or the bearer token | None at transport; token is the main exposure | accepted (D07) |
| 7 | Info disclosure | A stolen/lost device leaks the HA token from NVS | No flash encryption; HA-side token scoping and revocation is the mitigation | accepted (residual) |
| 8 | Info disclosure | Tokens appear in logs, a screen document or an agent prompt | Tokens read from NVS at use time; never serialised; secret scan in CI; no credential field in the schema (I9) | mitigated |
| 9 | DoS | A LAN host floods requests and starves the HTTP worker | HTTP worker pool + a 25 s cap on blocking calls + **one atomic waiter slot** (a second wait gets `503`); outcome is dropped requests or a reboot, not data loss | accepted |
| 10 | DoS | An oversized/malformed JSON body exhausts memory | 4 KB body cap, 3 KB screen cap, in-place parse; one checked bounded transport buffer (D13) freed on every path; reject whole, never partial | mitigated |
| 11 | DoS | A flood of `ask` calls keeps replacing the prompt | One pending prompt (I4); replacement is bounded and evented; no queue | mitigated |
| 12 | EoP | A compromised agent calls `ha_call` to unlock a door or change a thermostat | The device proxies only what the request names; the **HA token's scope** is the real boundary. Scope the token narrowly and do not give the panel `lock`/`alarm` domains | mitigated by deployment |
| 13 | EoP | Path traversal or injection through a row id, entity, service, label or an HA scene query | Screen ids validated by slug regex; labels/data never interpolate into a request. `ha_call` `domain`/`service` use `[a-z0-9_]+` and `entity_id` `[a-z0-9_.]+` before the URL/body. `ha_scenes` uses one **fixed compile-time** template body with no caller input, so there is no template-injection surface; host-tested | mitigated |
| 14 | EoP | An attacker on the LAN uses the device as a proxy to reach HA services it should not | Same as #12: the token's HA authorization is the limit; there is no device-side privilege escalation | accepted (residual) |
| 15 | EoP | Physical USB access reflashes the device or rewrites credentials | None — USB is root by design; no secure boot, no flash encryption | accepted (B4) |
| 16 | DoS | HA is slow/down and the poller blocks the renderer | HA on its own task, bounded timeouts, rows render `-`, retries back off (I11) | mitigated |
| 17 | Tampering | A torn SPIFFS write leaves a half-screen | Two slots + read-back + NVS pointer commit; boot falls back to the other slot (I6) | mitigated |
| 18 | EoP | A token holder uses `/debug/click` to impersonate a human tap and answer its own `ask` | Release images compile `/debug/*` out (`CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS`, default `n`); only a development build has the route | mitigated (F-2) |
| 19 | DoS | An escaped MCP tool name (`screen\u005fset`) skips the heap guard | Guard re-checked on the decoded name in `mcp.c`; the transport also returns `503` after parsing | mitigated (F-1) |
| 20 | Spoofing | A LAN host (or path) spoofs the SNTP reply | The clock is UX metadata only: it changes displayed timestamps, the clock row/footer, quiet-hours/theme timing and when a scheduled `alert {at}` appears; no auth, expiry, timeout, timer deadline (monotonic) or routing decision reads it. The server is a fixed compile-time `pool.ntp.org`, not caller-configurable | accepted (residual) |
| 21 | DoS | A token holder floods `display_config` / `set_brightness` (or `alert`) to wear flash, or floods taps so the 16-entry ring/JOURNAL staging loses events | Every NVS write is behind the bearer gate and the worker pool (no per-token budget, same as #9); the event journal stages through the 16-entry ring and compacts at 64 (D19/D24) — a burst beyond 16 events in one 500 ms tick is retained in RAM only. Outcome is flash wear or dropped history, not data loss of credentials | accepted |

## Accepted risks

- **Plaintext HTTP on the LAN.** The token and all data are visible to a passive sniffer. Rationale:
  no PSRAM, TLS handshake does not fit; home LAN; the HA token is the real capability and is scoped
  separately (D07).
- **Three public routes.** `/health`, `/` and `/.well-known/mcp.json` return liveness, a static page
  and endpoint/protocol/tool-count discovery. `/health` returns only `{ok,uptime}` (no firmware, IP
  or heap fingerprint). They expose no state or credential, and they are needed to bootstrap a human
  or an agent before the token is available (D14). The catch-all stays gated.
- **HA token is write-only but stored in plaintext NVS.** `ha_config_set` accepts it; no read path or
  log returns it. A flash read still yields it, mitigated HA-side by scoping and revocation.
- **No flash encryption / secure boot.** A stolen device yields the HA token and firmware. Mitigation
  is HA-side scoping and revocation, not on-device crypto.
- **Physical access is root.** Serial provisioning and flashing are unauthenticated by design; the
  device lives in the owner's home.
- **Event history is durable but unattributed and not tamper-evident.** The newest 64 events persist
  in `/spiffs/events.log` with a wall-clock `at` once SNTP has synced (D19). Any holder of the device
  token can read them (same gate as the screen); a tap is anonymous and flash contents are not
  signed. The stored data is row ids, kinds, short data and timestamps — never a credential or token
  (I9 unaffected). Accepted for a single-user panel (D05).
- **Outbound HA event fires on a tap (D21).** An `ha_event` action row fires a fixed-name HA event
  (`POST /api/events/<event>`, `[a-z0-9_]+`, <=40-char data) on the configured HA endpoint with the
  stored HA token - the same host and credential as every other HA call. Who may react and what an
  event triggers is HA's authorization layer (D04); the device offers no URL or credential choice.
- **Display policy is device configuration behind the same gate.** `display_config` can dim or blank
  the backlight (quietBrightness 0) and switch the rendered theme; a pending prompt always shows at
  the user brightness, and the screen document's `theme` is untouched. No secret is stored or
  returned. The set path is heap-guarded and writes NVS (best-effort, like brightness).
- **Unauthenticated SNTP.** The wall clock comes from plain UDP SNTP; a spoofed reply can change
  displayed timestamps (message/event `ts`/`at`, clock row, footer), quiet-hours/theme timing and
  when a scheduled `alert {at}` shows — display/UX metadata, not used for any security decision
  (timer deadlines and lifetimes use the monotonic clock). The single fixed time source keeps the
  outbound surface to one hostname.
- **A hostile agent with the token can control whatever HA permits.** The device is a proxy; it does
  not add an authorization layer beyond naming the target. Scope the HA token to the entities the
  panel needs. A token holder can also write NVS repeatedly (`display_config`/`set_brightness`) and
  fire fixed-name HA events (`ha_event` actions it writes to the screen); neither grants new
  capability beyond that token.

## Mitigations that must not regress

1. The bearer gate wraps **every route except the three designed public ones**; a route added
   outside it is a defect (I8/D14).
2. The JSON parser has **no field** that can carry a credential into the model or a log (I3/I9).
3. `ha_call` builds its URL from `domain`/`service` and passes `entity_id` in the body; all three are
   charset-validated before use, with host tests (`tests/test_ha.c`).
4. Tokens are read from NVS at use time and never printed after first-boot provisioning;
   `ha_config_set` is write-only; `check:secrets` runs in CI.
5. Blocking waits must not wedge the server (I10). `ask`, `wait_for_answer` and `/api/events/wait` use
   `httpd_req_async_handler_begin()` and a short-lived task, so the HTTP worker is released.
6. `ha_scenes` and `ha_entities` use **one fixed** template body with no caller input, a 4 KB
   capture and a 48-entry cap (I11/D15); a caller-supplied template, or polling the template
   endpoint, is a defect.
7. `ha_event` fires only a validated `[a-z0-9_]+` event name on the configured HA endpoint with a
   JSON-escaped ≤ 40-char string payload; no caller-chosen URL, host or header (D21).
8. No SPIFFS write runs on the LVGL task (I17): the event journal is appended/compacted only by
   `cyd_events_flush` from the housekeeping tick (D24), and the journal file is treated as untrusted
   input on load (header magic/size, record count cap, NUL-checked fields, seq != 0).

## Open questions

- **HA token scope.** The exact HA user/permissions for the long-lived token are a deployment choice;
  the docs recommend the narrowest set that covers the bound entities.
- **Rate limiting.** There is no request budget beyond the worker pool; whether to add one is a
  post-M6 question, and it must not cost DRAM the model needs.
- **Secure boot on a future board.** Out of scope here; a PSRAM/S3 variant would reopen D07 and this
  model together.
</content>
