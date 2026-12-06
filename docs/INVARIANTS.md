# Invariants

Rules that must hold in every commit. They are stated so a reviewer — human or agent — can check
them without reading the whole system, and each names the mechanism that keeps it true. Breaking one
requires an accepted decision in [`decisions/`](decisions/) that supersedes it; "the test passed" is
not sufficient, because most of these are properties no single test can see.

**These are the target invariants for a repo with no firmware yet.** The mechanism column names the
module that will enforce each rule and the milestone at which the enforcement lands. Until that
milestone, the rule is a design constraint on what may be written, not a test that exists.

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
fields) with a `400` naming the field; `ui/rows.c` is the only code that lays out a row.

**I3 — JSON parse and write are bounded and never malloc.** The request body is capped at 4 KB and
the screen document at 3 KB; parsing is an in-place cursor over the receive buffer with strict bounds;
responses go into one static 4 KB buffer. Malformed or oversized input is rejected whole, never
partially applied.
*Kept by (M2):* `model_json.c` is the only JSON code on the device; host tests (M0/M2) feed
truncated, oversized, wrong-typed and unknown-field documents and assert a `400` with no model change.

**I4 — One pending prompt at a time.** There is exactly one `ask` slot. A new `ask` replaces the
pending one; the replaced call resolves as replaced and emits an event. There is no queue of prompts,
because a 320×240 panel cannot present two questions at once.
*Kept by (M4):* `events/prompt.c` holds a single `cyd_prompt_t` and a state enum; tests drive
ask → ask → answer and assert the first resolves replaced, the second answerable.

**I5 — Event-ring overflow drops the oldest and counts it.** The ring is 16 entries. On overflow the
oldest is discarded and a `dropped` counter increments; `seq` stays monotonic and is the cursor for
`events_get {afterSeq}`. A reader that falls behind sees the counter, never a silently reordered
stream.
*Kept by (M4):* `events/events.c` owns the only write index; host tests fill 17 and assert the first
is gone, the last 16 remain in order, and `dropped == 1`.

## State and storage

**I6 — Screen revisions are monotonic and persisted atomically.** `screen_set` assigns
`rev = previous + 1`; `row_update` keeps the rev and patches in place. The store writes the inactive
SPIFFS slot, reads it back, and only then commits the NVS slot pointer, so a power cut costs the new
screen and never both.
*Kept by (M2):* `store/screen_store.c` is the only writer; a boot with a corrupt active slot falls
back to the other slot and logs which one; host tests simulate a torn write.

**I7 — The device boots and renders offline.** Before WiFi starts, the cached screen is restored and
rendered; if no cache exists, the compiled-in default screen is shown. No agent and no network are
required for the panel to be useful, and HA rows render `—` rather than blocking boot.
*Kept by (M1/M2):* `app_main.c` restores the store before `wifi_start()`; the boot log says
`renderer ready (cached rev N)` or `renderer ready (default)`; the M1 check boots with WiFi
provisioning removed.

**I8 — Every route except `/health` passes the bearer gate.** The gate compares
`Authorization: Bearer <device-token>` before any route dispatch. `GET /mcp` is `405`, not an open
listing. A route registered outside the gate is a security defect.
*Kept by (M1/M3):* `net/httpd.c` registers every handler through one router that runs the gate;
a host test enumerates the route table and asserts each non-`/health` route answers `401` without a
token.

**I9 — HA and device secrets live only in NVS.** The HA long-lived token, the device API token and
the WiFi password are written by the serial console into NVS. They are never compiled in, never
written to SPIFFS, never included in a screen document, event or log line, and never required in the
repository.
*Kept by (M1):* `net/wifi.c` and `ha.c` read NVS at use time; `scripts/check-secrets.sh` in CI; the
JSON parser has no field that could carry a credential; review of any log statement touching config.

## Server behaviour

**I10 — Blocking asks use async handlers and never stall the HTTP worker.** `ask` and
`wait_for_answer` call `httpd_req_async_handler_begin()` and park on a semaphore. The worker keeps
serving `/health` and other requests while one client waits. The per-call window is ≤ 25 s; the prompt
itself lives ≤ 5 min.
*Kept by (M4):* `net/mcp.c` and `httpd.c` use the async API for exactly these two paths; the M4 check
runs `ask` concurrently with `device_status` and asserts the second answers immediately.

**I11 — HA polling uses per-entity reads only.** Every poll is `GET /api/states/<entity_id>`, at most
8 bound entities, staggered every 5 s. The full `/api/states` dump and template endpoints are never
called: they do not fit the 2 KB response buffer and stall the poller.
*Kept by (M5):* `net/ha.c` builds the URL from the row's validated `entity`; host tests assert the
request line and that the buffer cap rejects an oversized response rather than truncating it.

**I12 — Firmware updates are USB-only.** There is no OTA partition and no network update path.
Flashing is `esptool` on the host or the browser installer; nothing in the code may assume it can
update itself.
*Kept by (M0):* `partitions.csv` (2.0 MB factory + SPIFFS, no `ota_*`); review of any endpoint or
tool named "update".

**I13 — `tools/list` is a static flash string.** The 15-tool listing is a `const char[]` compiled
into the image. It is not generated per request, not stored in RAM, and not assembled from a table at
runtime.
*Kept by (M3):* `net/mcp.c` returns the constant; a host test asserts the JSON is valid, lists exactly
15 tools and is byte-identical across calls.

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
