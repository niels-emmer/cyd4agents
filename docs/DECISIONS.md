# Decision log

One file per decision in [`decisions/`](decisions/), listed newest first. Each entry:
**Date / Status / Context / Decision / Why / Rejected alternatives / Consequences**. Never rewrite an
accepted entry — supersede it with a new one and mark the old one `superseded by Dn`.

`decisions/` is a directory rather than one growing file so parallel branches each add a file instead
of appending to the same tail. New decision: `decisions/D<n>-<slug>.md` plus one row below.

| # | Date | Decision |
|---|---|---|
| [D24](decisions/D24-journal-flush-off-lvgl-task.md) | 2026-12-26 | Event-journal appends are flushed by the 500 ms housekeeping tick, never on the LVGL task (amends D19, restores I17) |
| [D23](decisions/D23-clock-row.md) | 2026-12-26 | A `clock` row (local HH:MM + optional date from SNTP and the policy offset) and `device_status` `time`/`synced`/`tzOffsetMin` |
| [D22](decisions/D22-display-policy.md) | 2026-12-26 | Persisted display policy (quiet hours + day/night theme schedule) applied from the heartbeat via `display_config` |
| [D21](decisions/D21-ha-event-action.md) | 2026-12-26 | `ha_event` action: a tap fires a Home Assistant event (`POST /api/events/<event>`) to wake an automation/agent |
| [D20](decisions/D20-timer-row-scheduled-alerts.md) | 2026-12-26 | A `timer` row (RAM-only runtime, device-owned completion) and scheduled `alert {at}` (UTC epoch, ≤24 h) |
| [D19](decisions/D19-event-journal.md) | 2026-12-26 | Events are a durable, wall-clock-stamped SPIFFS journal (64 records, paginated `events_get` with `since`) |
| [D18](decisions/D18-message-detail-sheet-sntp.md) | 2026-12-26 | Message rows open a full-text detail sheet; timestamps are device-stamped via SNTP (UTC) |
| [D17](decisions/D17-tap-ha-dispatch-off-lvgl-task.md) | 2026-12-07 | Tap-path HA calls are queued to the HA worker, off the LVGL task (fixes H2) |
| [D16](decisions/D16-lvgl-clib-malloc.md) | 2026-12-07 | LVGL allocates from the ESP-IDF heap, not a fixed 64 KB built-in pool |
| [D15](decisions/D15-ha-scenes-fixed-template.md) | 2026-12-06 | `ha_scenes` lists all scenes via one fixed `/api/template` request (amends I11 for on-demand listing) |
| [D14](decisions/D14-intentional-public-routes.md) | 2026-12-06 | Three intentional public routes: `/health`, `/` landing and `/.well-known/mcp.json` discovery |
| [D13](decisions/D13-bounded-transient-allocations.md) | 2026-12-06 | Accept bounded, checked per-request allocations in the HTTP/MCP transport (amends I3) |
| [D12](decisions/D12-no-free-text-input-in-v1.md) | 2026-12-06 | No free-text input in v1: options, steppers and toggles only |
| [D11](decisions/D11-partition-is-2mb-app-plus-spiffs-no-ota.md) | 2026-12-06 | Re-partition to 2.0 MB app + ~1.94 MB SPIFFS, no OTA |
| [D10](decisions/D10-verification-is-the-screen-model-not-a-screenshot.md) | 2026-12-06 | No on-device screenshots; verify via model, simulator and human |
| [D09](decisions/D09-fresh-repo-copying-reusable-firmware.md) | 2026-12-06 | Fresh repo, copying reusable firmware; Node tooling is build-time only |
| [D08](decisions/D08-provision-over-serial-no-captive-portal-no-mdns.md) | 2026-12-06 | Provision over the serial console; no captive portal; no mDNS in v1 — discovery is a DHCP hostname plus a reservation |
| [D07](decisions/D07-plain-http-and-bearer-no-tls.md) | 2026-12-06 | Plain HTTP + bearer token; no TLS |
| [D06](decisions/D06-one-shared-screen-last-writer-wins.md) | 2026-12-06 | One shared screen, last-writer-wins; no multi-agent sessions |
| [D05](decisions/D05-interaction-is-blocking-ask-plus-event-ring.md) | 2026-12-06 | Interaction is a blocking `ask` + `wait_for_answer` + an event ring |
| [D04](decisions/D04-home-assistant-via-device-side-rest.md) | 2026-12-06 | Home Assistant via a device-side REST proxy |
| [D03](decisions/D03-mcp-streamable-http-stateless-plus-rest-mirror.md) | 2026-12-06 | MCP Streamable HTTP, stateless, no SSE, plus a REST mirror |
| [D02](decisions/D02-hybrid-row-based-screen-model.md) | 2026-12-06 | Hybrid row-based screen model, not a grid or free-form canvas |
| [D01](decisions/D01-the-device-is-the-server.md) | 2026-12-06 | The device is the server; the host daemon is deleted |

---

## Resolved during implementation

The v1 firmware decided these; the contract in [`MCP-API.md`](MCP-API.md) records the actual shapes:

- **`rev` ownership** — the device owns it; an incoming `rev` is ignored.
- **Replaced `ask`** — `{"promptId":<id>,"replaced":true}`; options are 1–4.
- **`events/wait` timeout** — 25 000 ms default/max.
- **`alert.tone`** — a tone name (`ok`/`warn`/`err`/`muted`), default `warn`; not `info`/`urgent`.

## Still open

- **An always-on subscriber** (for out-of-turn alerts and `user_call`) — will it exist, and on which
  host? The event ring is designed so it can be added without a protocol change (D05).
- **Icons** — deferred until a PSRAM (ESP32-S3) board is on the table (D12 is about text input, but
  the same panel and DRAM constrain icons).
- **I6/I3** are no longer open gaps: I6 is met by the two-slot store and I3's transport wording is
  amended by D13. **I10** is met by the async handler (including `/api/events/wait`). Remaining
  deviations are listed in [`MCP-API.md`](MCP-API.md#known-implementation-deviations).

No entry here is rewritten once accepted; a changed choice is a new `D<n>` that supersedes it.
</content>
