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

**I3 — JSON parse and write are bounded; transport buffers are bounded and transient.** The request
body is capped at 4 KB and the screen document at 3 KB; parsing is an in-place cursor over the receive
buffer with strict bounds; replies are streamed from small bounded pieces rather than built in one
whole-response buffer. Malformed or oversized input is rejected whole, never partially applied. The
JSON parser and writer allocate nothing. Two checked, bounded transient allocations are accepted: the
HTTP/MCP transport's one body per request (≤ 4 KB) and its 4 KB tool result
([D13](decisions/D13-bounded-transient-allocations.md)), and the model write path's one
`cyd_screen_t` scratch copy (5,808 B), taken under the model lock for `screen_set`/`screen_edit` and
freed before the call returns; a failed allocation returns `ESP_ERR_NO_MEM` and leaves the live
screen untouched (H3).
*Kept by:* `model_json.c` is the only screen-document parser; host tests feed truncated, oversized,
wrong-typed and unknown-field documents and assert rejection with no model change, and
`tests/test_model_oom.c` asserts the write path's allocation-failure mapping. `httpd.c`/`mcp.c`
allocate `BODY_MAX` (4096) per request and stream the reply (`tools/list` from rodata, a tool result
through an emit callback), check every allocation, and fail with `500`/`-32603` rather than
truncating. Every transient allocation is freed on every path; a leak or an unbounded allocation is a
defect.

**I4 — One pending prompt at a time.** There is exactly one `ask` slot. A new `ask` replaces the
pending one; the replaced call resolves as replaced and emits an event. There is no queue of prompts,
because a 320×240 panel cannot present two questions at once.
*Kept by:* `events/events.c` holds a single `cyd_prompt_t` and a `s_waiting` guard; a second waiter
is refused and a new `ask` marks the old one replaced. The device check drives ask → ask → answer;
the host tests cover the event ring, not the blocking prompt (it needs FreeRTOS semaphores).

**I5 — Event history never silently loses order or renumbers.** `seq` is monotonic — across a reboot
too, continuing after the last journal record. The retained history is a 64-record SPIFFS journal
(`events/event_log.c`, D19) with a 16-entry RAM ring as the hot copy, the staging buffer and the
no-journal fallback. `cyd_events_add()` writes only the ring; `cyd_events_flush()` (the 500 ms
housekeeping tick, D24) appends un-journaled ring events in `seq` order, and `events_get` merges
un-flushed ring events so a read is immediate. Eviction (journal compaction, or ring overflow when
no journal is attached) increments `dropped`; a reader that falls behind sees `dropped`/`more`,
never a silently reordered or skipped stream. A power cut loses at most the last ~500 ms (≤ 16
events; the ring is the staging bound). `events_get {afterSeq}` is an exclusive cursor; a `since`
filter only matches events that carry a wall-clock `at`.
*Kept by (M14):* `events/events.c` owns the only `seq` counter and the flush cursor
(`s_journal_seq`); host tests cover the ring fallback (20 writes, `dropped` 4), deferred flush
(visible before flush, journaled after), journal replay across a re-init, `at`/`since`, pagination
across a full 64-record history and compaction on the 65th event. `events/event_log.c` validates
the header and record count on open and refuses a record without a NUL inside each field.

## State and storage

**I6 — Screen revisions are monotonic; each write is atomic, and persistence catches up within a
second.** `screen_set` assigns `rev = previous + 1`; `row_update` bumps `rev` only on a real change.
The store keeps **two slots** in SPIFFS: a write writes the inactive slot, reads it back to verify,
then commits an NVS pointer naming it, so each individual write is atomic and a power cut leaves the
previous slot intact. A **structural** change is written before `screen_set`/`screen_edit` returns; a
**value-only** change (`row_update` value/on/tone, live climate or item values) is held in one bounded
RAM copy and written by a 1 s timer, so at most about one second of value updates can be lost to a
power cut, and the last written screen is always a complete, consistent slot. A load flushes a
pending document first, so a restore never observes a stale slot.
*Kept by:* `store/screen_store.c` is the only writer; the monotonic `rev`, the content classification
and the write action are host-tested (`tests/test_store.c`); boot falls back to the other slot, then
to the compiled welcome screen.

**I7 — The device boots and renders offline.** Before WiFi starts, the cached screen is restored and
rendered; if no cache exists, the compiled-in default screen is shown. No agent and no network are
required for the panel to be useful, and HA rows render `-` rather than blocking boot.
*Kept by:* `app_main.c` mounts the store and restores the cached screen before `wifi_start()`; the
boot log says `restored cached screen rev=N` or shows the welcome screen; a no-WiFi boot still renders.

**I8 — Exactly three public routes; every other route passes the bearer gate.** The public routes are
`GET /health` (liveness), `GET /` (human landing page) and `GET /.well-known/mcp.json` (machine
discovery). Everything else — every `/api/*`, `POST /mcp` and `/debug/*`, plus the catch-all — passes
the gate, which compares `Authorization: Bearer <device-token>` before route dispatch. `GET /mcp` is
`405`, not an open listing. An unauthenticated unknown path gets `401`, so route existence is not
exposed; an authenticated unknown path gets `404`. A route registered outside the gate is a security
defect. `/debug/*` exists only in a development build: `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS` (default
`n`) compiles its handlers, gates and routes out of a release image.
*Kept by:* `net/httpd.c` wraps every non-public handler in the `GATED` macro; [D14](decisions/D14-intentional-public-routes.md)
records why these three are public. Public routes return no state or credential (the landing page is
static; `/health` is `{ok,uptime}`; discovery names paths, the DHCP hostname and the tool count only).

**I9 — HA and device secrets live only in NVS.** The HA long-lived token, the device API token and
the WiFi password are written by the serial console into NVS. They are never compiled in, never
written to SPIFFS, never included in a screen document, event or log line, and never required in the
repository. The HA token can also be set at runtime through `ha_config_set`, but it is **write-only**:
no tool, REST route or log ever returns it (`ha_config_get` reports only `hasToken`).
*Kept by (M1):* `net/wifi.c` and `ha.c` read NVS at use time; `scripts/check-secrets.sh` in CI; the
JSON parser has no field that could carry a credential; `ha_config_set` validates fixed-shape strings
and `ha_config_get` has no token field; review of any log statement touching config.

## Server behaviour

**I10 — Blocking waits never stall an HTTP worker.** `ask` and `wait_for_answer` park on a semaphore;
`/api/events/wait` parks on the event sequence. Every surface that can start one clones the request
with `httpd_req_async_handler_begin()`, hands it to a short-lived task, and returns the worker
immediately: the three **REST** routes and an **MCP** `tools/call` for `ask` or `wait_for_answer`. The
per-call window is ≤ 25 s; the prompt itself lives ≤ 5 min. **At most one blocking wait runs at a
time:** the handlers take a single atomic waiter slot and a second wait is refused with
`503 {"error":"another blocking wait is in progress"}` rather than parking another 6 KB task.
*Kept by:* `events.c` owns the one semaphore; `httpd.c`'s `run_tool_async()`, `events_wait_async()`
and `mcp_defer()` own the clone and always call `httpd_req_async_handler_complete()`, and each takes
and releases the slot from `httpd_helpers.h` (`cyd_wait_slot_take/release`). The async task sends
exactly one response, success or error. Concurrent `ask`s no longer consume the worker pool on
either surface.

**I11 — HA polling uses per-entity reads only.** Every poll is `GET /api/states/<entity_id>`, at most
8 bound entities, staggered every 5 s. The poller never fetches the full `/api/states` dump or a
template: they do not fit the 2 KB polling buffer and stall the poller. An explicit `ha_states
{entity}` reads one entity directly; it still never fetches the dump. `ha_scenes` and `ha_entities` are the
deliberate, on-demand exceptions: each uses a single **fixed** `POST /api/template` (no caller input,
a 4 KB capture, ≤ 48 entries) to list scenes or one entity domain, and neither runs on a timer
([D15](decisions/D15-ha-scenes-fixed-template.md)).
*Kept by:* `net/ha.c` builds `/api/states/<entity>` from the requested entity or a bound row (never
the dump) and caps the response at 2 KB; `ha_scenes` sends one compile-time template body and caps
its capture at 4 KB. `ha_call`'s `domain`/`service` are validated against
`[a-z0-9_]+` and `entity_id` against `[a-z0-9_.]+` before they reach a URL or body; host tests cover
the parsers and validators (`tests/test_ha.c`).

**I12 — Firmware updates are USB-only.** There is no OTA partition and no network update path.
Flashing is `esptool` on the host or the browser installer; nothing in the code may assume it can
update itself.
*Kept by (M0):* `partitions.csv` (2.0 MB factory + SPIFFS, no `ota_*`); review of any endpoint or
tool named "update".

**I13 — `tools/list` is a static flash string.** The 21-tool listing is a `const char[]` compiled
into the image. It is not generated per request, not stored in RAM, and not assembled from a table at
runtime. The transport streams it in chunks straight from the constant, so listing the tools allocates
nothing on the heap and cannot fail for want of a 16 KB block.
*Kept by:* `net/mcp.c` returns the `TOOLS_JSON` constant; `CYD_MCP_TOOL_COUNT` (21) is shared with
`/.well-known/mcp.json`. A device check (`tools/list`) returns 21 tools and the same bytes each call.
`tests/test_mcp.c` (run by `scripts/fw-test.sh`) covers the dispatcher on the host with no HTTP stack:
`initialize`, a 21-name `tools/list`, the screen/options schemas, the `tools/call`
envelope and `-32601`.

**I14 — The device is the authoritative state owner; there is no host daemon.** The screen, prompt,
event history (ring + journal), display policy, HA poller and presence all live on the device. No runtime process on another machine is part of
the product, and no doc or tool may imply one.
*Kept by (M0–M7):* repository review — anything that reintroduces a daemon, a shadow model or an
authoritative host file is an architecture change requiring a superseding decision (D01).

## Boot

**I15 — The TCP/IP stack is initialised unconditionally, before anything that can open a socket.**
`esp_netif_init()` and the default event loop come up on every boot, whether or not credentials are
stored. Missing WiFi credentials is the normal first-boot state, not a reason to leave lwIP absent:
`httpd_start()` opens a listening socket immediately, and an lwIP call with no stack asserts in
`tcpip_send_msg_wait_sem` ("invalid mbox"), which panics and reboots the board every ~2.6 s. The
station and the HA poller still require credentials.
*Kept by:* `net/wifi.c`'s idempotent `cyd_net_init()` is called from `app_main()` before
`cyd_wifi_start()`/`cyd_httpd_start()` and again (a no-op) from inside `cyd_wifi_start()`, so no
ordering can skip it; `cyd_httpd_start()` refuses with a logged `ESP_ERR_INVALID_STATE` instead of
opening the socket when `cyd_boot_net_ok(cyd_net_ready(), true)` fails, and `app_main()` starts the HA
poller only when the station started. `tests/test_status_wifi.c` pins the boot-order rule on the host.
Device evidence: an NVS-erased board boots once and stays up 60 s+ (`docs/DEBUGGING.md`, F17).

## Interaction

**I16 — A tap never blocks the LVGL task on the network.** Every UI-initiated Home Assistant call
(`toggle`, HA `action`/`ha_scene`/`ha_event`, `stepper`, scene button, thermostat Apply, every
`entity`-sheet button, timer sheet controls) is queued to the HA worker and returns to the renderer immediately; the LVGL lock is never held across an
`esp_http_client` request. The optimistic model update and the event-ring record happen first, a
transport failure is reported by a deferred toast, and the poller reconciles the value. The blocking
HA path stays only for the MCP/REST surfaces, which run on non-LVGL tasks.
*Kept by ([D17](decisions/D17-tap-ha-dispatch-off-lvgl-task.md)):* `app.c` uses
`cyd_ha_call_async()` / `cyd_ha_event_async()`, which copy the intended call into a fixed-size job on a bounded FIFO drained
by the 8 KB `ha_http` worker (`net/ha.c`). The job owns its strings, so a screen change while it is
queued cannot dangle, and `cyd_ui_toast_async()` defers any failure toast to the LVGL task. Host
tests (`tests/test_ha.c`) prove enqueue performs no HTTP, the bound is enforced, and a failure maps
to the caller's toast.

**I17 — No SPIFFS write runs on the LVGL task.** The two-slot screen cache is written by the HTTP
worker (a structural save) or by the store's own 1 s `esp_timer` tick (a coalesced value write);
the event journal is appended (and compacted) only by `cyd_events_flush()` from the 500 ms
housekeeping tick task — never from the renderer. `cyd_events_add()` writes the RAM ring only
(D24). A flash erase/program is a long, unpredictable stall; running it on the LVGL task would
freeze the panel and can trip the task watchdog.
*Kept by:* `store/screen_store.c` owns the screen-slot writes and the flush timer
(`dispatch_method = ESP_TIMER_TASK`); the only caller of `cyd_screen_store_save` is `api.c`'s
`persist_screen` (HTTP/REST task), and a tap handler updates the model without persisting;
`events/events.c` calls `cyd_event_log_append` only from `cyd_events_flush()` (the events tick
task, 500 ms) — `cyd_events_add` has no file I/O. `ui/ui.c` never calls either write path.

## How to use this file

A reviewer checks the invariant that the change touches, not all seventeen. A change that requires
breaking one opens a decision first; a change that quietly bends one is a defect even if every test
is green. Where a mechanism says "host test", that test is part of the same milestone's acceptance
check in [`PLAN.md`](PLAN.md).
</content>
