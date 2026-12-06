# Invariants

Rules that must hold in every commit. They are stated so a reviewer — human or agent — can check
them without reading the whole system, and each names the mechanism that keeps it true. Breaking one
requires an accepted decision in [`decisions/`](decisions/) that supersedes it; "the test passed" is
not sufficient, because most of these are properties no single test can see.

These are the rules the built v1 is checked against. The mechanism names the module that enforces
each rule. Where the built firmware does **not** yet meet a rule, the entry says so and points at
[`AUDIT.md`](AUDIT.md); a known gap is still a defect to fix, not a licence to break the rule.

## Rendering

**I1 — No full-screen framebuffer.** The board has no PSRAM; 320×240 RGB565 is 150 KB, and usable
DRAM is ~320 KB. LVGL draws through partial buffers of one-tenth of a frame or smaller (≤ 15 KB;
20 lines = 12,800 bytes). Every new screen is designed for partial redraw.
*Kept by (M1):* `main/display/` owns buffer sizing; a build-time assert fails if the configured
buffer exceeds the bound. Review: any code allocating a 320×240×2 array is rejected.

**I2 — Screens carry geometry and values, never pixels.** A screen document is a title and up to
eight typed rows with labels, values, tones and entity bindings. The firmware computes every
rectangle. An agent can never place anything at absolute coordinates, supply a colour, or ship an
image.
*Kept by (M2):* the schema in `model_json.c` rejects unknown fields (including coordinate/colour
fields) with a `400` naming the field; `ui/ui.c` is the only code that lays out a row.

**I3 — JSON parse and write are bounded and never malloc.** The request body is capped at 4 KB and
the screen document at 3 KB; parsing is an in-place cursor over the receive buffer with strict bounds;
responses go into one static 4 KB buffer. Malformed or oversized input is rejected whole, never
partially applied.
*Kept by:* `model_json.c` is the only screen-document parser; host tests feed truncated, oversized,
wrong-typed and unknown-field documents and assert rejection with no model change. **Known gap:** the
HTTP/MCP layer takes bounded per-request heap buffers for the body/response (`httpd.c`, `mcp.c`),
not one static buffer — see AUDIT.md.

**I4 — One pending prompt at a time.** There is exactly one `ask` slot. A new `ask` replaces the
pending one; the replaced call resolves as replaced and emits an event. There is no queue of prompts,
because a 320×240 panel cannot present two questions at once.
*Kept by:* `events/events.c` holds a single `cyd_prompt_t` and a `s_waiting` guard; a second waiter
is refused and a new `ask` marks the old one replaced. The device check drives ask → ask → answer;
the host tests cover the event ring, not the blocking prompt (it needs FreeRTOS semaphores).

**I5 — Event-ring overflow drops the oldest and counts it.** The ring is 16 entries. On overflow the
oldest is discarded and a `dropped` counter increments; `seq` stays monotonic and is the cursor for
`events_get {afterSeq}`. A reader that falls behind sees the counter, never a silently reordered
stream.
*Kept by (M4):* `events/events.c` owns the only write index; host tests fill 17 and assert the first
is gone, the last 16 remain in order, and `dropped == 1`.

## State and storage

**I6 — Screen revisions are monotonic; persistence is best-effort in v1.** `screen_set` assigns
`rev = previous + 1`; `row_update` bumps `rev` only on a real change. **Known gap:** the store is a
single file, `/spiffs/screen.json`, overwritten on save. It does **not** write an inactive slot, read
it back, or commit an NVS pointer, so a power cut mid-write can lose the cache (the device then shows
the compiled welcome screen). The target is the two-slot/read-back design.
*Kept by:* `store/screen_store.c` is the only writer; the monotonic `rev` is host-tested; torn-write
atomicity is **not** implemented.

**I7 — The device boots and renders offline.** Before WiFi starts, the cached screen is restored and
rendered; if no cache exists, the compiled-in default screen is shown. No agent and no network are
required for the panel to be useful, and HA rows render `-` rather than blocking boot.
*Kept by:* `app_main.c` mounts the store and restores the cached screen before `wifi_start()`; the
boot log says `restored cached screen rev=N` or shows the welcome screen; a no-WiFi boot still renders.

**I8 — Every route except `GET /health` passes the bearer gate.** The gate compares
`Authorization: Bearer <device-token>` before route dispatch. `GET /mcp` is `405`, not an open
listing. A route registered outside the gate is a security defect.
*Kept by:* `net/httpd.c` wraps every `/api/*`, `/mcp` POST and `/debug/*` handler in the `GATED`
macro. **Known gaps:** `GET /` also serves the health body and is public (a convenience alias), and
unknown paths hit an unauthenticated `404` handler. Neither exposes more than `/health` plus route
existence, but they are departures from "/health is the only public route". See AUDIT.md.

**I9 — HA and device secrets live only in NVS.** The HA long-lived token, the device API token and
the WiFi password are written by the serial console into NVS. They are never compiled in, never
written to SPIFFS, never included in a screen document, event or log line, and never required in the
repository.
*Kept by (M1):* `net/wifi.c` and `ha.c` read NVS at use time; `scripts/check-secrets.sh` in CI; the
JSON parser has no field that could carry a credential; review of any log statement touching config.

## Server behaviour

**I10 — Blocking asks must not permanently stall the server.** `ask` and `wait_for_answer` park on a
semaphore; the per-call window is ≤ 25 s; the prompt itself lives ≤ 5 min.
*Kept by:* `events.c` owns the one semaphore; `httpd.c` bounds the wait. **Known gap:** v1 does **not**
use `httpd_req_async_handler_begin()`; it holds one HTTP worker for the wait, so a concurrent request
is served by a *different* worker. This works with the default worker pool but is not the async
design, and enough concurrent `ask`s can exhaust the pool. See AUDIT.md.

**I11 — HA polling uses per-entity reads only.** Every poll is `GET /api/states/<entity_id>`, at most
8 bound entities, staggered every 5 s. The full `/api/states` dump and template endpoints are never
called: they do not fit the 2 KB response buffer and stall the poller.
*Kept by:* `net/ha.c` builds `/api/states/<entity>` from the row's own `entity` (never the dump) and
caps the response at 2 KB. **Known gap:** entities come from validated screens, but `ha_call`'s
`domain`/`service` are not charset-validated; there is no host test of `ha.c` (it needs
`esp_http_client`). See AUDIT.md.

**I12 — Firmware updates are USB-only.** There is no OTA partition and no network update path.
Flashing is `esptool` on the host or the browser installer; nothing in the code may assume it can
update itself.
*Kept by (M0):* `partitions.csv` (2.0 MB factory + SPIFFS, no `ota_*`); review of any endpoint or
tool named "update".

**I13 — `tools/list` is a static flash string.** The 15-tool listing is a `const char[]` compiled
into the image. It is not generated per request, not stored in RAM, and not assembled from a table at
runtime.
*Kept by:* `net/mcp.c` returns the `TOOLS_JSON` constant; a device check (`tools/list`) returns 15
tools and the same bytes each call. There is no host test for `mcp.c` (it needs the HTTP stack).

**I14 — The device is the authoritative state owner; there is no host daemon.** The screen, prompt,
ring, HA poller and presence all live on the device. No runtime process on another machine is part of
the product, and no doc or tool may imply one.
*Kept by (M0–M7):* repository review — anything that reintroduces a daemon, a shadow model or an
authoritative host file is an architecture change requiring a superseding decision (D01).

## How to use this file

A reviewer checks the invariant that the change touches, not all fourteen. A change that requires
breaking one opens a decision first; a change that quietly bends one is a defect even if every test
is green. Where a mechanism says "host test", that test is part of the same milestone's acceptance
check in [`PLAN.md`](PLAN.md).
</content>
