# MCP + REST API

The complete wire contract for the on-device server. **Status: implemented in firmware v1 and
verified over WiFi**, except where a section marks a known deviation. The shapes below are the ones
the firmware actually returns; where the plan's target differed, the implemented shape wins and the
difference is called out in [Known implementation deviations](#known-implementation-deviations).

Two surfaces, one gate, one model:

- **`POST /mcp`** — MCP Streamable HTTP, JSON-RPC 2.0, stateless, no SSE. This is the agent surface.
- **`/api/*`** — a thin REST mirror. Same handlers, same auth, friendlier for `curl` and scripts.
- **Public:** `GET /health` (liveness), `GET /` (landing page) and `GET /.well-known/mcp.json`
  (discovery). See [Public routes](#public-routes).

Everything a screen needs is in the model described in [Screen document](#screen-document). There is
no second state store and no session.

---

## Base URL and auth

The device prints its URL at boot:

```
joined "<ssid>" ip=192.168.1.50 http://192.168.1.50/mcp
```

Every request except the three public routes must carry:

```
Authorization: Bearer <device-token>
```

The token is provisioned with `CYDTOKEN <device-token>` (or the `device_token` member of a `CYDPROV` line) and lives only in NVS (I9). A missing or
wrong token is `401` with `{"error":"missing or invalid bearer token"}` and **no** JSON-RPC body —
authentication happens before JSON-RPC parsing. There are no cookies, no sessions, no
`Mcp-Session-Id`, and no per-client state. The compare is constant-time (`cyd_ct_equal`).

HTTP is plain, on the LAN, by design (D07). Do not expose the device to the internet.

---

## MCP transport

| Property | Value |
|---|---|
| Method | `POST /mcp` only |
| Content type | `application/json` |
| Protocol version | `2025-06-18` |
| Session | none (stateless) |
| Streaming | no SSE/event stream; a reply may use chunked framing (`tools/list` and a tool call stream in pieces) |
| Body limit | 4096 bytes |
| Response buffer | `RESP_MAX` = 4 KB, the largest tool result; replies stream in pieces and `tools/list` uses no buffer |
| `GET /mcp` | `405 Method Not Allowed`, `Allow: POST` |

The JSON-RPC envelope is the standard one:

```json
{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"screen_get","arguments":{}}}
```

`id` may be a string or a number and is echoed unchanged. A notification (no `id`) gets `202 Accepted`
with an empty body.

### Methods

| Method | Result | Notes |
|---|---|---|
| `initialize` | `{protocolVersion, capabilities, serverInfo}` | Echoes `2025-06-18`; the server does not negotiate down in v1 |
| `notifications/initialized` | — | Notification; `202`, empty body |
| `ping` | `{}` | Liveness inside an authenticated connection |
| `tools/list` | `{tools:[{name,description,inputSchema}]}` | The 21 tools, from a static flash string (I13) |
| `tools/call` | `{content:[{type:"text",text:"<json>"}], isError?}` | `text` is the tool's JSON result |
| anything else | error `-32601` | `Method not found` |

`initialize` result:

```json
{
  "protocolVersion": "2025-06-18",
  "capabilities": { "tools": {} },
  "serverInfo": { "name": "cyd4agents", "version": "0.3.0" }
}
```

Each tool in `tools/list` has a model-actionable `description` and an `inputSchema`. `screen_set`
describes the whole screen document (title + typed rows), `screen_edit` the small-body edit
document, and `ask.options` the option objects, so an agent does not need this document to form a
valid call. The listing is ~14.8 KB and is streamed in chunks straight from the static string, so it
allocates nothing and imposes no size ceiling on a new tool; the response framing is chunked
(`Transfer-Encoding: chunked`), which an MCP client reads transparently.

`tools/call` result wraps the tool's JSON as text, which is what MCP clients expect:

```json
{
  "content": [ { "type": "text", "text": "{\"rev\":7}" } ],
  "isError": false
}
```

A tool-level failure (bad argument, unknown row id, HA down) sets `isError: true` and puts a
structured `{"error":"...","detail":"..."}` in `text`. A protocol-level failure uses the JSON-RPC
`error` object. The split matters: a client can retry a tool error with different arguments, but a
`-32602` means the call was malformed.

---

## The 21 tools

Names, argument shapes and result shapes are exactly these. There are 21; `tools/list` and
`/.well-known/mcp.json` share one count (`CYD_MCP_TOOL_COUNT`), so a mismatch is a defect (I13).

| Group | Tool | Arguments | Result |
|---|---|---|---|
| Screen | `screen_get` | — | `{rev,title,theme,rows[]}` |
| | `screen_set` | `{screen}` | `{rev}` |
| | `screen_edit` | `{title?,theme?,clear?,set?:[row],delete?:[id]}` | `{rev,changed,rows}` |
| | `row_update` | `{id,value?,on?,tone?,label?}` | `{rev}` |
| Attention | `alert` | `{agent?,title,body?,tone,sticky?,timeoutMs?,at?}` | `{id}` |
| | `dismiss` | `{id}` | `{ok}` |
| Ask | `ask` | `{agent?,question,options[{id,label,tone?}],timeoutMs?,urgent?}` | `{promptId,option}` \| `{promptId,timeout:true}` \| `{promptId,replaced:true}` |
| | `wait_for_answer` | `{promptId,timeoutMs?}` | same union; tool error if no longer pending |
| | `cancel_prompt` | `{promptId}` | `{ok}` |
| Observe | `events_get` | `{afterSeq,since?}` | `{events[],nextSeq,dropped,more?}` |
| | `presence` | `{agent,state,detail?}` | `{ok}` |
| HA | `ha_states` | `{entity?,domain?}` | `[{entity,state,attrs}]` |
| | `ha_call` | `{domain,service,entity_id?,data?}` | `{ok}` |
| | `ha_scenes` | — | `[{entity,name}]` |
| | `ha_entities` | `{domain,limit?}` | `[{entity,name,state}]` |
| | `ha_config_get` | — | `{url,configured,hasToken}` |
| | `ha_config_set` | `{url?,token?}` | `{url,configured,hasToken}` |
| System | `device_status` | — | `{fw,ip,hostname,ssid,uptimeSec,heap,freeBlock,wifi,ha,haUrl,rev,pendingPrompt,time,synced,tzOffsetMin}` |
| | `set_brightness` | `{percent}` | `{ok}` |
| | `display_config` | `{tzOffsetMin?,quiet?,quietFrom?,quietTo?,quietBrightness?,themeSchedule?,dayTheme?,nightTheme?}` | the resulting policy (see below) |
| Meta | `help` | `{section?}` | `{section,guide}` |

### Screen

#### `screen_get`

No arguments. Returns the current model.

```json
{"rev":7,"title":"Home","theme":"slate","rows":[{"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"}]}
```

#### `screen_set`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `screen` | object | yes | `{title?, theme?, rows[]}`; see [Screen document](#screen-document) |

`theme` (inside the screen document) is the visual preset — `slate` (default, dark), `paper` (light)
or `contrast` (black, larger type). It is applied by `screen_set` and persisted with the screen;
`screen_get` returns it. It selects a preset only: an agent still cannot supply colours or
coordinates (I2).

Returns `{"rev":N}` where `N` is the new monotonic revision. Replaces the whole screen and rebuilds
the rows. The device owns `rev` (see the resolved contract questions). **Posting the same document
again is a no-op:** if the parsed screen (ignoring `rev`) equals the current one, `rev` is not bumped
and the current `rev` is returned, so a poller or an idempotent agent cannot force needless rebuilds.

#### `screen_edit`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `title` | string | no | New title (≤ 32); omit to keep the current one |
| `theme` | string | no | `slate` \| `paper` \| `contrast`; omit to keep the current one |
| `clear` | boolean | no | `true` empties the rows (only the rows; `title`/`theme` still apply) |
| `set` | array of row | no | ≤ 8 rows in the [`screen_set` row shape](#rows); each is inserted by `id` |
| `delete` | array of string | no | ≤ 8 row ids to remove; an id that is not on the screen is an error |

The **small-body** screen change, for a client that cannot post a whole screen. Applying is fixed and
independent of member order: `clear`, then `delete`, then `set`, then `title`/`theme`.

- **`set` inserts or replaces by id.** An `id` already on the screen replaces that row **in its
  current position**; a new `id` is appended at the end. Every row is parsed by the same validator as
  `screen_set`, so the types, field caps, entity rules and `divider` (id omitted) behave identically.
  Ids in one `set` array must be unique.
- **`delete` removes ids** and closes the gap. An edit may never leave more than 8 rows; a document
  that would (or that names an unknown id) is a `400` and nothing is applied, because the edit runs
  against a scratch copy of the screen.
- **A `divider`** carries no id in the document, so it takes the private id of the position it lands
  in (`divider-<index>`), exactly as `screen_set` does.
- **No-op.** If the resulting screen equals the current one (same title, theme, rows), `rev` is not
  bumped, the UI is not rebuilt and SPIFFS is not rewritten; the result says `"changed":false`.
- **Persistence.** A real change bumps `rev`, redraws and writes the screen document to the two-slot
  store exactly like `screen_set`, so an edit survives a reboot.

```json
{"rev":9,"changed":true,"rows":5}
```

Why it exists: esp_http_server answers **any** `Transfer-Encoding: chunked` request with `501`
(`httpd_parse.c`: "Transfer-Encoding is not supported"), and some HTTP clients switch to chunked
bodies above ~975 bytes. A 1,144-byte `Content-Length` POST works; the same body sent chunked does
not. One edit row is far below that threshold, so `screen_edit` is how such a client changes a screen
at all. See [Client notes](#client-notes).

#### `row_update`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `id` | string | yes | Row id to patch |
| `value` | string \| number | no | New value text (≤ 24; on a `message` row it replaces `text` and re-stamps `ts`; use `screen_edit` for a longer note) |
| `on` | boolean | no | New toggle state |
| `tone` | string | no | `ok` \| `warn` \| `err` \| `muted` |
| `label` | string | no | New label (≤ 24) |

Returns `{"rev":N}` (unchanged revision). Patches one row **in place**: no screen rebuild, no
flicker. This is what the HA poller uses. It cannot change a row's `type`, `entity`, `unit`, range or
action — those need `screen_set` (whole document) or `screen_edit` (one row by id).

### Attention

#### `alert`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `agent` | string | no | Who raised it (≤ 24) |
| `title` | string | yes | Banner headline (≤ 48) |
| `body` | string | no | One line (≤ 96) |
| `tone` | string | no | `ok` \| `warn` \| `err` \| `muted`; default `warn` |
| `sticky` | boolean | no | Stays until `dismiss`; default `false` |
| `timeoutMs` | integer | no | Non-sticky lifetime, `1000..60000`; else `6000` |
| `at` | integer | no | UTC epoch seconds to show the banner later; ≤ 24 h ahead and requires a synchronised clock (`400` otherwise). A time already due shows now |

Returns `{"id":3}` (an integer). Draws a banner over the current screen. `err`/`warn` drive the status
colour; an urgent `ask` drives the LED escalation. Non-sticky alerts auto-dismiss; the status strip
counts active alerts.

**Scheduled alerts (`at`).** The slot is reserved and `{"id":N}` returned immediately, but the alert
stays invisible — absent from `GET /api/alert`, `cyd_alerts_active`, the strip badge and the banner —
until the device wall clock reaches `at`; it then lives `timeoutMs` from that moment. `dismiss` with
its id cancels it before or after it appears. A scheduled alert is RAM-only: a reboot forgets it.
The 4-slot alert table counts scheduled entries; a new alert evicts the oldest visible expiring one
first, then the earliest scheduled one.

#### `dismiss`

| Argument | Type | Required |
|---|---|---|
| `id` | integer | yes |

Returns `{"ok":true}` or `{"ok":false}` for an unknown id. (It is not a tool error.)

### Ask

#### `ask`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `agent` | string | no | Shown as “`<agent>` asks:” (≤ 24) |
| `question` | string | yes | ≤ 128; the modal wraps |
| `options` | array | yes | 1–4 `{id,label,tone?}`; ids ≤ 16, labels ≤ 24 |
| `timeoutMs` | integer | no | Per-call wait, `1..25000`; default `25000` |
| `urgent` | boolean | no | Marks the prompt urgent (LED/backlight escalation) |

Blocks until a tap or the per-call window expires. This is the primary interaction: the answer comes
back **inside the same tool call**.

```json
{"promptId":7,"option":"yes"}
```

`promptId` is an **integer** (the firmware's prompt counter). The other two outcomes:

```json
{"promptId":7,"timeout":true}
{"promptId":7,"replaced":true}
```

After a timeout the prompt is held for a 10 s grace; continue with `wait_for_answer` within it. With
no waiter for 10 s it is dismissed, the modal clears, and a `prompt_expired` event is appended. A new
`ask` while a prompt is pending and **no call is waiting** replaces it and resolves
`{promptId,replaced:true}` with a `replaced` event. While an `ask`/`wait_for_answer` call is actively
waiting (the single waiter slot is held), a second blocking call is refused with `503` and does not
replace the prompt; `cancel_prompt` is synchronous and still works. The prompt is also auto-cancelled
after 5 minutes. If a waiter loses a race to a cancellation, the tool returns an `isError` result
with `"prompt was cancelled"`.

The **client's** HTTP timeout must still be ≥ 30 s.

> **Async dispatch.** An MCP `tools/call` for `ask` or `wait_for_answer` is cloned with
> `httpd_req_async_handler_begin()` and runs on a short-lived task, exactly like the REST mirror
> (`POST /api/ask`, `POST /api/ask/{id}/wait`). While it waits, `/health`, `tools/list` and a second
> call stay reachable (and `/debug/*` too in a development build), and the JSON-RPC response is built
> by the same `cyd_mcp_tool_response()` as the synchronous path, so the envelope is unchanged. Every
> other MCP method and tool remains synchronous. **One blocking wait may be in flight at a time:** a
> second MCP `ask`/`wait_for_answer` (or REST wait) is refused with
> `503 {"error":"another blocking wait is in progress"}`. See [PLAN.md](PLAN.md) G13/G16 and
> [AUDIT.md](AUDIT.md) F16.

#### `wait_for_answer`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `promptId` | integer | yes | The pending prompt |
| `timeoutMs` | integer | no | `1..25000`; default `25000` |

Returns the same union: `{"promptId":7,"option":"no"}`, `{"promptId":7,"timeout":true}`, or
`{"promptId":7,"replaced":true}`. If the prompt is no longer pending, it is a tool error
(`"prompt N is no longer pending"`).

#### `cancel_prompt`

| Argument | Type | Required |
|---|---|---|
| `promptId` | integer | yes |

Returns `{"ok":true}` if a matching pending prompt was cancelled, else `{"ok":false}`. Removes the
modal; a waiter on that prompt resolves as cancelled.

### Observe

#### `events_get`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `afterSeq` | integer | yes | Return events with `seq > afterSeq`; `0` means “from the start of the retained history” |
| `since` | integer | no | Wall-clock filter: return only events with `at >= since` (UTC epoch seconds). Events without an `at` (recorded while the clock was unsynchronised) **never** match a `since` filter — read them with `afterSeq` (unfiltered) instead; `since` filters can be combined with `afterSeq` but a cursor that only advances by `since` will never see pre-sync events |

Returns:

```json
{"events":[{"seq":41,"ts":912340,"at":1798272303,"row":"klight","kind":"toggle","data":"on"}],"nextSeq":42,"dropped":0}
```

The event key is **`row`** (not `rowId`), and the response always includes `dropped`. Emitted kinds:
`tap`, `step`, `toggle`, `timer` (data `start` / `pause` / `reset`), `timer_done` (data: the timer's
label), `answer`, `cancelled`, `replaced`, `user_call`. `ts` is milliseconds since boot (monotonic,
not wall time). `at` is the event's
device-stamped UTC epoch seconds, present only once SNTP has synchronised the clock — the same
honesty rule as `message.ts` (an unsynced event carries no `at`, never a guessed one).

**Durable history.** Events persist across reboots: the firmware keeps a journal (`/spiffs/events.log`)
of the newest **64** events on SPIFFS and replays it at boot, so an agent that was offline can call
`events_get {afterSeq:0, since:<last-seen-epoch>}` and see what the human did while it was away.
Journal writes are deferred to the 500 ms housekeeping tick (never the renderer, I17/D24):
`cyd_events_add` only appends to the 16-entry RAM ring and `events_get` merges any un-flushed ring
events, so a read is immediate; a power cut loses at most the last ~500 ms (≤ 16 events, the ring is
the staging buffer), and a burst above 16 events within one tick keeps only the newest 16 in RAM.
`seq` continues after the last journal record across a reboot (it does not restart at 1). A 16-entry
RAM ring is the hot copy and the fallback when the journal is unavailable; its overflow is only a loss
when no journal is attached. When the journal fills, the oldest 32 records are compacted away and
`dropped` counts them.

**Pagination.** One reply is bounded by the 4 KB response buffer. If not every matching event fits, the
reply carries `"more":true`, events stop at the last one that fits, and `nextSeq` is **that event's
`seq`** (the `afterSeq` cursor is exclusive): call again with `afterSeq=nextSeq` to continue. When
`more` is absent the reply is complete and `nextSeq` is the next sequence number to be assigned (the
device's counter, not an echo of `afterSeq`; a client whose cursor is ahead of it should keep the
larger value). If `afterSeq` is older than the oldest retained event, the response starts at the
oldest and the gap is visible in the sequence numbers. The REST mirror `GET /api/events` accepts
`after` and `since` as plain non-negative decimal integers and answers `400` for anything else.

#### `presence`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `agent` | string | yes | ≤ 24 |
| `state` | string | yes | `thinking` \| `idle` \| `error` |
| `detail` | string | no | ≤ 40, shown in the status strip |

Returns `{"ok":true}`. Renders “Claude · thinking…” in the strip; `idle` clears it, and any presence
older than 60 s without a keepalive is cleared automatically.

### Home Assistant

#### `ha_states`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `entity` | string | no | One entity, e.g. `sensor.living_temperature` — read directly, bound or not |
| `domain` | string | no | All bound rows in a domain, e.g. `light` |

Returns an array of `{"entity","state","attrs"}` entries. With `entity`, the device reads that entity
directly through `GET /api/states/<entity>`; with `domain`, it reads the current screen's bound rows
in that domain; with neither, every bound entity. It never fetches the full `/api/states` dump (I11).

```json
[{"entity":"sensor.living_temperature","state":"21.5","attrs":{"friendly_name":"Living","unit_of_measurement":"°C"}}]
```

`attrs` is a **fixed subset** that fits the device buffer: `friendly_name`, `unit_of_measurement`,
`current_temperature`, `brightness`, `temperature`, `min_temp`, `max_temp`, `target_temp_step`.
Other HA attributes are not returned. When HA is unconfigured the tool returns `503` / `isError`
with `"home assistant is not configured"`. A bound-entity read needs a transient snapshot of the
screen's bound rows; if that snapshot cannot be allocated the tool returns a distinct
`503` / `isError` with `"out of memory reading bound entities"` rather than an empty array (M8), so
"no bound entities" and "could not read them" are never confused. (A directly requested `entity` that
cannot be read is the separate `503` "home assistant unreachable…" path.)

#### `ha_call`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `domain` | string | yes | `[a-z0-9_]+`, e.g. `light` |
| `service` | string | yes | `[a-z0-9_]+`, e.g. `toggle` |
| `entity_id` | string | no | `[a-z0-9_.]+` |
| `data` | object | no | Service data, e.g. `{"brightness":128}` |

Returns `{"ok":true}`. Proxies `POST /api/services/<domain>/<service>` with `{"entity_id":…, ...data}`.
`domain`/`service`/`entity_id` are charset-validated before they are placed in the URL/body (F1). A
transport failure is a tool error (`"home assistant call failed"`, HTTP `500`); an unconfigured HA is
`503`.

#### `ha_scenes`

No arguments. Returns every Home Assistant scene as
`[{"entity":"scene.good_night","name":"Good night"}]`. The list is read on demand through one
**fixed** server-side `POST /api/template` (no caller input, a 4 KB capture, at most 48 scenes), so an
agent can discover scenes without guessing entity ids; it never fetches the full `/api/states` dump
(I11, [D15](decisions/D15-ha-scenes-fixed-template.md)). A transport failure, non-2xx or malformed
body is `503`; an empty `200` body is a valid empty list. Unconfigured HA is `503`.

#### `ha_entities`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `domain` | string | yes | One of the entity-row domains: `light`, `switch`, `fan`, `cover`, `lock`, `media_player`, `vacuum`, `scene`, `select`, `input_select`, `number`, `input_number` |
| `limit` | integer | no | `1..48`, default `48` |

Returns every Home Assistant entity in that domain as
`[{"entity":"light.desk","name":"Desk lamp","state":"on"}]`. Use it to find real entity ids before a
`screen_set` with `entity` rows.

The list is read on demand through one **fixed** server-side `POST /api/template` per domain (a
compile-time template with the domain literal embedded; no caller text is interpolated, a 4 KB
capture, at most 48 entries), so it never fetches the full `/api/states` dump (I11, D15's rule). The
`state` rides along on the same request.

An unsupported or missing `domain` is `400` before any request is made. A transport failure or
non-2xx is `503`; an empty `200` body is a valid empty list. Unconfigured HA is `503`.

#### `ha_config_get`

No arguments. Returns the effective endpoint configuration:

```json
{"url":"http://homeassistant.local:8123","configured":true,"hasToken":true}
```

The long-lived token is **write-only**: it is never returned, echo'd in an error, or logged (I9).
`hasToken` is the only signal that one is stored. Works (HTTP `200`) even when HA is unconfigured
(`{"url":"","configured":false,"hasToken":false}`).

#### `ha_config_set`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `url` | string | no | Plain `http://` LAN base URL, ≤ 96 chars; omitted = unchanged |
| `token` | string | no | HA long-lived token, ≤ 256 chars; omitted = unchanged; **never returned** |

Stores the values in the same NVS keys the serial `CYDHA` line uses (`cyd` namespace: `ha_url`,
`ha_token`) and re-initialises the client, starting the poller if it was not running. Omitted values
are unchanged, **except** that changing `url` while a token is stored requires the token in the same
call — a stored token is never forwarded to a new host. Returns the same shape as `ha_config_get` on
success. Invalid input (an `https://` URL, a missing host, a control character, an over-long value) is
`400` with a reason and changes nothing. This is a device configuration change; it should only be
called when the human asked for it.

### System

#### `device_status`

No arguments.

```json
{"fw":"0.3.0","ip":"192.168.1.42","hostname":"cyd4agents","ssid":"home","uptimeSec":3600,
 "heap":79120,"freeBlock":57344,"wifi":true,"ha":false,"haUrl":"http://192.168.1.10:8123",
 "rev":7,"pendingPrompt":null,"time":1798272303,"synced":true,"tzOffsetMin":60}
```

`heap` is free heap and `freeBlock` the largest free block, both in bytes. `ssid` is the configured
WiFi network name (never the password). `hostname` is the DHCP hostname announced on the STA netif
(`cyd4agents`; see D08) — the lease name, not a live mDNS record. `uptimeSec` is whole seconds since
boot. `haUrl` is the configured Home Assistant base URL; the HA token is **never** included. `wifi`
and `ha` are JSON **booleans** (`ha` is `false` when unconfigured *or* the most recent HA HTTP call
failed; `ha_states`' `503` distinguishes "not configured"). `pendingPrompt` is `null` or
`{"id":<integer>}` (the full question is not included). `time` is the device's wall clock in UTC
epoch seconds (`0` while SNTP has not synced), `synced` is a JSON boolean (`true` once the clock is
plausible), and `tzOffsetMin` is the display policy's fixed UTC offset — the same time source and
offset the `clock` row and the quiet-hours window use.

#### `set_brightness`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `percent` | integer | yes | `0..100` |

Returns `{"ok":true}`. Sets the backlight PWM immediately and **persists the percent in NVS**, so a
reboot restores it (F7). Both the REST route and the MCP tool persist.

#### `display_config`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `tzOffsetMin` | integer | no | Fixed UTC offset in minutes, `-720..840` (no DST rules; default `0`) |
| `quiet` | boolean | no | Enable/disable quiet hours. Enabling alone uses the stored window (the `22:00`–`07:00` default on a fresh device); disabling keeps the stored window |
| `quietFrom` / `quietTo` | string `HH:MM` | together | Local-time quiet window, `00:00..23:59`, start inclusive / end exclusive, may wrap past midnight; both must differ. Given together they enable quiet hours |
| `quietBrightness` | integer | no | Backlight percent during quiet hours, `0..100` (default `10`) |
| `themeSchedule` | boolean | no | Use `dayTheme`/`nightTheme` by time (default `false`) |
| `dayTheme` / `nightTheme` | string | no | `slate` \| `paper` \| `contrast` used outside / inside the quiet window with `themeSchedule` |

Empty arguments read the policy; any field sets it (the others are unchanged) and the resulting
policy is returned. `quietFrom`/`quietTo` given together also enable quiet hours, even if `quiet:false`
was sent in the same call (the window fields win — they are the last quiet state applied):

```json
{"tzOffsetMin":60,"quiet":true,"quietFrom":"22:00","quietTo":"07:00","quietBrightness":5,
 "themeSchedule":true,"dayTheme":"paper","nightTheme":"contrast"}
```

The policy is persisted in NVS (best-effort, like the brightness key; NVS allocation means the
tool is heap-guarded like `ha_config_set`) and applied from the 2 s heartbeat: with a synchronised
clock the local minute is `(UTC epoch + tzOffsetMin) mod 24 h`; inside the quiet window the
backlight is set to `quietBrightness`, otherwise to the user's `set_brightness` percent, and with
`themeSchedule` the renderer uses `nightTheme` in the window and `dayTheme` outside it (the screen
document's `theme` is untouched; without a synced clock the schedule and quiet hours do nothing).
**A pending prompt always shows at the user brightness** so an `ask` is never hidden; an explicit
`set_brightness` during quiet hours wakes the panel to the new brightness for the rest of that
window (the override clears when the window ends); a banner at quiet time shows at quiet
brightness. A window boundary can take up to the 2 s tick to apply. Invalid input — out-of-range
values, malformed `HH:MM`, half a window, equal times, an unknown theme, or a field with the wrong
JSON type — is `400` and changes nothing. This is device configuration: only change it when the
human asked.

### Meta

#### `help`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `section` | string | no | `screen` \| `rows` \| `actions` \| `tools` \| `client` \| `auth` \| `all` (default `all`) |

Returns `{"section":"all","guide":"…"}` with a compact, accurate usage guide: the screen JSON shape,
row types, action kinds, limits, the tool list, client connection recipes and auth. It is a static
string, so it works before any other call and does not depend on the screen state.

`section=rows` returns the **full 12-row-type reference**: one line per type, shaped
`name | fields | what a tap does`, covering `status`, `action`, `toggle`, `stepper`, `divider`,
`climate` (whole-row tap opens the thermostat sheet), `multi_status` (up to 3 polled cells),
`scene_bar` (up to 4 scene buttons), `timer` (countdown with a Start/Pause/Reset sheet), `clock`
(local HH:MM from SNTP + the policy offset) and `message` (chat-like card whose text `row_update`
patches in place and whose tap opens the full-text sheet) and `entity` (a generic Home Assistant
control whose tap opens a domain sheet), plus the shared id/label/value limits. `section=all` summarises the types and points at
`rows`, so an agent asking "what can I draw?" gets the whole table from the device. The rows guide is
~3.5 KB (3,555 chars measured), which fits the 4096-byte MCP tool-result buffer with ~500 bytes to
spare; an unknown `section` falls back to `all` rather than erroring.

---

## Public routes

Exactly three routes are public, by decision [D14](decisions/D14-intentional-public-routes.md). None
returns state or a credential.

| Route | Returns |
|---|---|
| `GET /health` | `{"ok":true,"uptime":<seconds>}` — liveness only; firmware/IP/heap/WiFi detail is behind the gate (`device_status`) |
| `GET /` | a minimal HTML landing page describing the device and pointing at `/mcp`, `/health`, `/.well-known/mcp.json` |
| `GET /.well-known/mcp.json` | `{"name":"cyd4agents","mcp":"/mcp","protocol":"2025-06-18","auth":"bearer","health":"/health","hostname":"cyd4agents","tools":21}` |

Every other route, including the catch-all, passes the bearer gate. Unknown paths therefore return
`401` without a token and `404` only when authenticated.

---

## REST mirror

Same handlers, same bearer gate, same limits. The MCP `tools/call` wrapper is dropped: bodies are the
tool arguments directly, except `screen_set`, where `POST /api/screen` takes the **screen document
itself**, not `{"screen": …}`.

| Method & path | Body / query | Maps to |
|---|---|---|
| `GET /health` | — | Public liveness |
| `GET /` | — | Public landing page |
| `GET /.well-known/mcp.json` | — | Public discovery |
| `GET /api/device` | — | `device_status` |
| `GET /api/screen` | — | `screen_get` |
| `POST /api/screen` | screen document (or `{"screen":…}`) | `screen_set` |
| `POST /api/screen/edit` | edit document | `screen_edit` |
| `PATCH /api/screen/row/{id}` | `{value?,on?,tone?,label?}` | `row_update` |
| `GET /api/events?after=<seq>&since=<epoch>` | query (non-negative integers; else `400`) | `events_get` |
| `POST /api/events/wait` | `{afterSeq, timeoutMs?}` | block until a new event or timeout (async) |
| `GET /api/alert` | — | list active alerts |
| `POST /api/alert` | alert arguments | `alert` |
| `DELETE /api/alert/{id}` | — | `dismiss` (`{ok:false}` for unknown id) |
| `POST /api/ask` | ask arguments | `ask` (async) |
| `POST /api/ask/{id}/wait` | `{timeoutMs?}` | `wait_for_answer` (async) |
| `DELETE /api/ask/{id}` | — | `cancel_prompt` |
| `POST /api/presence` | presence arguments | `presence` |
| `GET /api/ha/states?entity=&domain=` | query | `ha_states` |
| `POST /api/ha/call` | `{domain,service,entity_id?,data?}` | `ha_call` |
| `GET /api/scenes` | — | `ha_scenes` |
| `GET /api/ha/entities?domain=&limit=` | query | `ha_entities` |
| `GET /api/ha/config` | — | `ha_config_get` |
| `POST /api/ha/config` | `{url?,token?}` | `ha_config_set` |
| `POST /api/brightness` | `{percent}` | `set_brightness` (persisted) |
| `GET /api/display` | — | `display_config` (read the policy) |
| `POST /api/display` | `{tzOffsetMin?,quiet?,quietFrom?,quietTo?,quietBrightness?,themeSchedule?,dayTheme?,nightTheme?}` | `display_config` (persist and return the policy) |
| `GET /debug/screen.ppm` | — | **dev build only** (`CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y`): stream a 320×240 PPM (bearer-gated). Absent from a release image. |
| `POST /debug/click` | `{"id":"<row>"}` | **dev build only**: replay a tap from the LVGL task (bearer-gated); a pending prompt's option id answers it. Absent from a release image. |

`GET /api/events?after=0` and `POST /api/events/wait` exist so a script can follow taps without an
MCP client. `POST /api/events/wait` uses the same async-handler pattern as the REST `ask` mirror, so
it does not hold a worker for its ≤ 25 s window.

Unknown paths are gated: unauthenticated → `401`, authenticated → `404`. `GET /mcp` is `405` with
`Allow: POST`.

---

## Screen document

A screen is a title (optional), a `theme` preset (optional, default `slate`) and up to **8 rows**. It
carries values and bindings; it never carries pixels, colours, coordinates or images (I2).

```json
{
  "title": "Home",
  "theme": "slate",
  "rows": [
    {"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"},
    {"id":"klight","type":"toggle","label":"Kitchen light","on":true,"entity":"light.kitchen"},
    {"id":"setp","type":"stepper","label":"Setpoint","value":21.0,"min":16,"max":28,"step":0.5,
     "unit":"°C","entity":"climate.living","service":"climate.set_temperature","field":"temperature"},
    {"id":"scene","type":"action","label":"Good night","action":{"kind":"ha_scene","entity":"scene.good_night"}},
    {"id":"yes","type":"action","label":"Yes","action":{"kind":"event","event":"reply","data":"yes"}}
  ]
}
```

`screen_get` returns the same shape plus `rev`. A document read from `screen_get` can be posted back
to `screen_set` unchanged; `rev` is ignored on write (device-owned). The title bar is an opt-in
compile-time option (`CYD_UI_TITLE_BAR`, off by default), so the rows get the height and the bottom
status strip is the only chrome. The strip shows, left to right: the connection dot, the local
date-time (`dd-mmm-yy hh:mm am/pm`, for example `26-Dec-26 01:51 pm`, from SNTP plus the display
policy `tzOffsetMin`; blank while the clock is unsynced; refreshed by the 1 Hz repaint tick and
only re-written when the minute changes),
the screen title, and the WiFi/HA/alert/presence cluster on the right.

The dashboard row types are ordinary rows in the same document:

```json
{
  "title": "Office",
  "rows": [
    {"id":"living","type":"climate","label":"Living","entity":"climate.living"},
    {"id":"today","type":"multi_status","label":"Today","items":[
      {"label":"Battery","entity":"sensor.phone_battery","unit":"%"},
      {"label":"Coffee","value":"2 cups"}]},
    {"id":"scenes","type":"scene_bar","label":"Scenes","items":[
      {"label":"Work","entity":"scene.office_work"}]},
    {"id":"note","type":"message","sender":"Claude","text":"Build finished"},
    {"id":"lamp","type":"entity","label":"Desk lamp","entity":"light.office_desk"},
    {"id":"mode","type":"entity","label":"Mode","entity":"input_select.office_mode",
     "options":["Work","Movie","Off"]},
    {"id":"volume","type":"entity","label":"Volume","entity":"number.office_volume",
     "min":0,"max":100,"step":5}
  ]
}
```

### Rows

| `type` | Fields | Tap behaviour |
|---|---|---|
| `status` | `id`, `label`, `value`, `unit?`, `tone?`, `entity?`, `attr?` | Emits an event (or no-op). If `entity` is present, the poller keeps `value` current from the entity state; `attr` is accepted but ignored by the poller. |
| `action` | `id`, `label`, `action{kind,…}` | Runs the action, then emits an event |
| `toggle` | `id`, `label`, `on`, `entity`, `service?` | Calls the service (default `homeassistant.toggle`) and emits an event |
| `stepper` | `id`, `label`, `value`, `min`, `max`, `step`, `unit?`, `entity`, `service`, `field` | `−`/`+` clamp to `min`/`max`, call the service, emit an event |
| `divider` | no id, no fields | None; a visual separator |
| `climate` | `id`, `label`, `entity` (`climate.*`), `current_value?`, `current_unit?`, `target_value?`, `unit?`, `min?`, `max?`, `step?` | Whole-row tap opens the on-device thermostat sheet. Apply clamps the chosen target to `min`/`max`/`step`, calls `climate.set_temperature`, and updates the target optimistically; the poller reconciles it. The poller fills `current_value`/`current_unit` from `current_temperature` + `unit_of_measurement`, `target_value`/`unit` from `temperature`, and `min`/`max`/`step` from `min_temp`/`max_temp`/`target_temp_step`. Defaults until the first poll: 5–30, step 0.5. |
| `multi_status` | `id`, `label`, `items[1–3]` of `{label, value?, entity?, attr?, unit?, tone?}` | None. An item with `entity` is polled (the named `attr`, else the state); an item without one shows its static `value`. Rendered as up to three cells with a small label above the value and thin dividers. |
| `scene_bar` | `id`, `label`, `items[1–4]` of `{label, entity}` (`scene.*`) | Each item runs `scene.turn_on` for its entity with pressed feedback; an HA failure raises a brief toast. Item labels are ≤ 10 chars; no runtime state. |
| `clock` | `id`, `label?`, `showDate?` (default `true`) | Local `HH:MM` from SNTP plus the display policy `tzOffsetMin` on the right; the optional label and a short date line (`Sat 26 Dec`, when `showDate` is true) on the left. Repainted once a second from the wall clock (no `rev` change); shows `--:--` and no date while the clock is unsynced. No tap. |
| `timer` | `id`, `label`, `seconds` (1–86400) | Whole-row tap opens the timer sheet: Start / Pause / Reset. The countdown renders as `M:SS` (`H:MM:SS` from an hour) and repaints once a second from RAM state; completion sets DONE, raises a non-sticky `ok` "Timer done" alert (6 s) and appends a `timer_done` event (data: the label). Each control emits a `timer` event with data `start` / `pause` / `reset`. Runtime state is RAM-only: a reboot returns the timer to IDLE at its full duration. |
| `entity` | `id`, `label`, `entity`, `domain?`, `options?`, `min?`, `max?`, `step?` | Whole-row tap opens a domain-appropriate sheet. `domain` is inferred from the entity prefix (and must match if supplied). The poller keeps the live state current and maps the tone (`on`/`open`/`unlocked`/`playing`/`cleaning` → ok, `off`/`closed`/`locked`/`docked` → muted, `unavailable`/`unknown` → err). Sheet controls per domain: `light`/`switch`/`fan` On/Off (`homeassistant.turn_on`/`turn_off`); `cover` Open/Stop/Close (`cover.*`); `lock` Lock/Unlock; `media_player` Play-Pause/Next/Previous; `vacuum` Start/Pause/Dock; `scene` Activate (`scene.turn_on`); `select`/`input_select` one button per `options` entry (1–4, `select_option`); `number`/`input_number` a `min`/`max`/`step` stepper (`set_value`). Every action updates the row optimistically and is queued off the LVGL task (I16); a failure toasts and the poller reconciles. |
| `message` | `id`, `sender`, `text` (`value` is a text alias), `ts` (device-owned, optional in input) | Whole-row tap opens a message detail sheet: header with sender and the device-stamped UTC timestamp, the full text in a scrollable body, and a close icon (a backdrop tap also closes). The row itself is a 12 px two-line preview (sender in the accent colour, text in the text colour, ellipsis beyond two lines) with a tap arrow. `sender` ≤ 16 and `text` ≤ 120 chars. A `row_update` with `value` (≤ 24 chars, the `value` limit) replaces the displayed text in place and re-stamps it, with no rebuild and no height change; use `screen_edit` `set` for a longer note. |

`climate`, `multi_status`, `scene_bar`, `message`, `entity`, `timer` and `clock` are the dashboard row types.
`climate` keeps its own row for the thermostat sheet; `entity` is the generic control for every other
whitelisted domain (it deliberately rejects `climate.*`). Existing rows are
unchanged; a screen still holds at most 8 rows with unique ids. Numeric runtime values are JSON
numbers; the firmware stores them as thousandths internally (the same representation as `stepper`).

**Message timestamps.** A `message` row carries a device-owned `ts`: Unix epoch seconds when its
content was set or changed, formatted as `YYYY-MM-DD HH:MM UTC` in the detail sheet (omitted while
the clock is unset). The device has no battery-backed RTC; it starts SNTP (`pool.ntp.org`) once
WiFi has an IP, so a new or edited message is stamped once the clock has synchronised. `screen_get`
writes `ts` so a cached screen keeps it across a reboot, and `screen_set`/`screen_edit` preserve an
existing timestamp while `sender`/`text` are unchanged (re-posting the same document or a
`screen_get` round-trip is still a no-op); `row_update` of `value` (≤ 24 chars) re-stamps. An incoming
`ts` is accepted for round-trips but is not authoritative: on a synced device a new or changed
message is re-stamped with the device clock, and with no synced clock a parsed/cached `ts` is
preserved (offline boot restore). A `ts` above `UINT32_MAX` is rejected.

Tapping the bottom-right status-strip cluster (the WiFi/HA/alert area) opens a device status sheet
with SSID, the DHCP hostname and IP together on one Network line, firmware, uptime, free heap/largest
block, HA status and URL, the screen revision and the pending prompt. It reads the same facts as
`device_status`; the HA token is never shown. Close and a backdrop tap both dismiss it. The panel
redraws only when the model, the status strip or the interaction state changes, so a static screen
(and a message row) does not flicker on the heartbeat.

`tone` is `ok` (green), `warn` (amber), `err` (red) or `muted` (grey). Unknown `tone` is a `400`.
`multi_status` items accept `tone` too.

`attr` is a named HA attribute. A `multi_status` item with both `entity` and `attr` follows that
attribute; with `entity` only it follows the entity state. `status.attr` is accepted (≤ 24 chars) but
**not used by the poller**, which displays the entity `state` string only. Entity ids must match
`[a-z0-9_.]+` and attribute names `[a-z0-9_]+` (HA's own charset); a value outside them is rejected.

### Action kinds

| Kind | Shape | Effect |
|---|---|---|
| HA service | `{"kind":"ha","domain":"light","service":"toggle","entity":"light.kitchen"}` | `POST /api/services/light/toggle` |
| HA scene | `{"kind":"ha_scene","entity":"scene.good_night"}` | `POST /api/services/scene/turn_on` |
| HA event | `{"kind":"ha_event","event":"cyd_trigger","data":"start_build"}` | `POST /api/events/cyd_trigger` with `{"data":"start_build"}` (or `{}` when `data` is empty) — an HA automation can react or wake an agent |
| Event only | `{"kind":"event","event":"reply","data":"yes"}` | Emits into the ring; no external call |
| Nothing | `{"kind":"none"}` | Visual affordance only (an `action` row still needs a real action) |

Action `data` is capped at 40 bytes; the event-ring `data` field is also capped at 40 bytes.
`ha_event` requires `event` ≤ 24 chars matching `[a-z0-9_]+` (it becomes the URL path) and rejects
`domain`/`service`/`entity`; its tap is queued on the HA worker like every other tap-initiated HA
call, raises the existing "Event failed" toast when HA is unconfigured or the queue is full, and
appends a `tap` event (data: the event name) to the journal.

### Limits

These are the firmware's actual field buffers (`cap - 1`).

| Limit | Value | Enforced by |
|---|---|---|
| Rows per screen | 8 | parser |
| `title` | ≤ 32 chars | parser |
| `theme` | `slate` \| `paper` \| `contrast` (default `slate`) | parser |
| `label` | ≤ 24 chars | parser |
| `multi_status` item label | ≤ 16 chars | parser |
| `scene_bar` item label | ≤ 10 chars | parser |
| `message` `sender` / `text` | ≤ 16 / ≤ 120 chars | parser |
| `timer` `seconds` | integer 1–86400 (runtime state is RAM-only, not in the document) | parser + model |
| `clock` `showDate` | boolean (default `true`); `label` optional; no other fields | parser |
| `alert` `at` | UTC epoch seconds, ≤ 24 h ahead (needs a synced clock) | api |
| Display policy | `tzOffsetMin` -720..840; `quietFrom`/`quietTo` `HH:MM` < 24 h, distinct; `quietBrightness` 0..100; themes slate/paper/contrast | api + policy |
| `message` `ts` | non-negative integer, device-owned (UTC epoch seconds; omitted while 0) | parser + model |
| `multi_status` / `scene_bar` items | 1–3 / 1–4 | parser |
| `entity` `options` | 1–4 entries, each ≤ 24 chars (select/input_select only; no quotes/backslashes) | parser |
| `ha_entities` result | ≤ 48 entries | device |
| `value` | ≤ 24 chars | parser |
| `unit` | ≤ 9 chars | parser |
| `entity` | ≤ 63 chars, `[a-z0-9_.]+` | parser |
| `service` | ≤ 32 chars | parser |
| `field` / `attr` / event name | ≤ 24 chars; `attr` and an `ha_event` event name `[a-z0-9_]+` | parser |
| Action `data` | ≤ 40 chars | parser |
| Row `id` | `[a-z0-9][a-z0-9-]{0,31}`, unique | parser |
| Internal `domain` (action) | ≤ 19 chars | parser |
| Request body | ≤ 4096 bytes | HTTP layer |
| Screen document | ≤ 3072 bytes | parser |
| Edit document (`screen_edit`) | ≤ 3072 bytes; `set`/`delete` ≤ 8 entries each | parser |
| Response buffer | 4 KB (`RESP_MAX`, one tool result); replies otherwise stream | transport |
| Bound HA entities polled | ≤ 8 (status/toggle/climate rows + entity-bound `multi_status` items) | poller |
| Event history | 64 journal records on SPIFFS (16-entry RAM ring hot copy/fallback); compaction evicts the oldest 32 | events |
| Event `at` | UTC epoch seconds; omitted when 0 (clock unsynchronised) | events |
| Event journal flush | deferred to the 500 ms housekeeping tick (D24, I17); ≤ ~500 ms / ≤ 16 events at risk on a power cut; a larger burst in one tick journals only the newest 16 | events |
| Event `data` | ≤ 40 chars | ring entry |
| Prompt lifetime | 5 minutes; 10 s grace with no waiter | events |
| Per-call block | ≤ 25 000 ms | handler |
| Alert title / body | ≤ 48 / ≤ 96 | parser (`alert` args) |
| Question / agent / presence detail | ≤ 128 / ≤ 24 / ≤ 40 | args |
| Option label / option count | ≤ 24 / 1–4 | `parse_options` |
| HA config `url` / `token` | ≤ 96 / ≤ 256 | `ha.c` |
| `ha_scenes` result | ≤ 48 scenes, 4 KB capture | `ha.c` |

Anything over a limit is rejected with `400` and a message naming the field or the byte count. A
partial screen is never applied.

---

## Errors

### HTTP

| Status | Body | When |
|---|---|---|
| `400` | `{"error":"unknown field \"colour\""}` | Invalid JSON, over a limit, unknown field, bad enum, bad argument, invalid HA config |
| `401` | `{"error":"missing or invalid bearer token"}` | Missing/wrong bearer token on a gated route (including an unknown path) |
| `404` | `{"error":"no such route"}` | Authenticated request to an unknown path |
| `405` | empty body + `Allow: POST` | `GET /mcp` |
| `500` | `{"error":"home assistant call failed"}` | HA service call failed |
| `503` | `{"error":"home assistant is not configured"}` | `ha_states`/`ha_call`/`ha_scenes` with no `CYDHA` |
| `503` | `{"error":"home assistant unreachable or returned an invalid response"}` | `ha_states`/`ha_scenes` when configured HA cannot be read |
| `503` | `{"error":"out of memory reading bound entities"}` | `ha_states` when the bound-entity screen snapshot cannot be allocated (M8) |
| `503` | `{"error":"insufficient memory (heap guard)"}` | A heavy tool (`screen_set`, `screen_edit`, `row_update`, `ha_*`, `display_config`) or, in a dev build, `/debug/screen.ppm` when free heap/largest block is below the guard floor. The guard is checked on the **decoded** MCP tool name, so an escaped name cannot skip it |
| `503` | `{"error":"another blocking wait is in progress"}` | A second concurrent `ask`, `wait_for_answer` or `/api/events/wait`; only one waiter is allowed |

The error body is a single `error` string; the firmware does not emit a separate `detail` field on
REST. `/health` always answers `200` when the HTTP server is up, even if WiFi is down or HA is
unconfigured; it reports only `{ok,uptime}` publicly, so read WiFi/HA state with the authenticated
`device_status`.

### JSON-RPC

Delivered as HTTP `200` with an `error` object (standard JSON-RPC), **except** auth failures, which
are HTTP `401`.

| Code | Meaning |
|---|---|
| `-32700` | Parse error (malformed JSON / bad id / bad params span) |
| `-32600` | Invalid request (e.g. missing `method`) |
| `-32601` | Method not found |
| `-32602` | Invalid params (missing `params`/`params.name`) |
| `-32603` | Internal error (e.g. a bounded buffer was too small) |

The error object is `{"jsonrpc":"2.0","id":…,"error":{"code":…,"message":"…"}}`; it does not carry a
separate `data` field in v1. Tool-level failures are different: they are HTTP `200` with
`result.content[0].text` holding `{"error":"…","detail":"…"}` and `isError:true`.

---

## Worked examples

### Health and discovery (public)

```sh
curl -s http://<ip>/health
# {"ok":true,"uptime":93}

curl -s http://<ip>/.well-known/mcp.json
# {"name":"cyd4agents","mcp":"/mcp","protocol":"2025-06-18","auth":"bearer","health":"/health","hostname":"cyd4agents","tools":21}
```

### Set a screen over REST

```sh
curl -s -X POST http://<ip>/api/screen \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"title":"Home","rows":[{"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"}]}'
# {"rev":8}
```

### Edit one row over REST (small body, safe with a chunking client)

```sh
curl -s -X POST http://<ip>/api/screen/edit \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"set":[{"id":"living","type":"status","label":"Living","value":"22.1","unit":"\u00b0C","tone":"ok"}]}'
# {"rev":9,"changed":true,"rows":5}
```

### Patch one row

```sh
curl -s -X PATCH http://<ip>/api/screen/row/living \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"value":"22.1","tone":"warn"}'
# {"rev":8}
```

### Ask and receive the tap

```sh
curl -s -X POST http://<ip>/api/ask \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' --max-time 30 \
  -d '{"agent":"Claude","question":"Deploy to production?","options":[{"id":"yes","label":"Yes"},{"id":"no","label":"No"}]}'
# {"promptId":7,"option":"yes"}
```

### Configure Home Assistant (never prints the token back)

```sh
curl -s -X POST http://<ip>/api/ha/config \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"url":"http://homeassistant.local:8123","token":"<ha-token>"}'
# {"url":"http://homeassistant.local:8123","configured":true,"hasToken":true}
```

### MCP: initialize

```sh
curl -s -X POST http://<ip>/mcp \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"curl","version":"0"}}}'
```

### MCP: list tools, then call one

```sh
curl -s -X POST http://<ip>/mcp \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":2,"method":"tools/list"}'
```

```sh
curl -s -X POST http://<ip>/mcp \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"screen_get","arguments":{}}}'
# {"jsonrpc":"2.0","id":3,"result":{"content":[{"type":"text","text":"{\"rev\":8,\"title\":\"Home\",\"rows\":[...]}"}]}}
```

### MCP: an ask through a real client

```sh
npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer <device-token>"
```

Then call `ask`. The client's HTTP timeout must be **≥ 30 s**, because the tool can block for 25 s
and the response is a normal POST body, not a stream.

---

## Client notes

- **Claude Code.** `claude mcp add --transport http cyd4agents http://<ip>/mcp --header
  "Authorization: Bearer <device-token>"`.
- **OpenCode** — in `opencode.json` (or `~/.config/opencode/opencode.json`):

  ```json
  {
    "$schema": "https://opencode.ai/config.json",
    "mcp": {
      "cyd4agents": {
        "type": "remote",
        "url": "http://<cyd-ip>/mcp",
        "headers": { "Authorization": "Bearer <device-token>" },
        "enabled": true
      }
    }
  }
  ```

- **Cursor** — in `.cursor/mcp.json`:

  ```json
  {
    "mcpServers": {
      "cyd4agents": {
        "url": "http://<cyd-ip>/mcp",
        "headers": { "Authorization": "Bearer <device-token>" }
      }
    }
  }
  ```

- **MCP clients that insist on HTTPS, or stdio-only clients.** A plain-HTTP remote is refused by
  some desktop clients. `npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer
  <device-token>"` is the per-client bridge; it runs **on the agent side** and is not a product
  dependency.
- **Client HTTP timeout.** Set it to **≥ 30 s**: `ask` blocks for up to 25 s and the reply is a
  normal POST body, not a stream.
- **A client that only does SSE.** `GET /mcp` is `405` on purpose: there is no event stream. Use a
  client that supports Streamable HTTP POST, or `mcp-remote`.
- **Retries.** An `ask` that returns `{"timeout":true}` is not an error; call `wait_for_answer` or
  `cancel_prompt`. Do not re-issue `ask`, which would replace the pending prompt.
- **Token handling.** Pass the token in an `Authorization` header. Do not put it in a URL, a screen
  document, or a chat message.
- **Chunked request bodies are refused.** esp_http_server rejects **any** `Transfer-Encoding:
  chunked` request with `501` — `httpd_parse.c` has no chunk decoder, so this is not a buffer-size
  limit. Some clients switch to chunked bodies at roughly 975 bytes (Node's `fetch`/undici does for a
  request body it cannot measure up front), so a large `screen_set` from such a client cannot work,
  while the same bytes with `Content-Length` succeed. Workarounds: force a measurable body
  (`Content-Length`, a string or `Buffer` body), or — the supported path — use `screen_edit` with one
  small row at a time (`POST /api/screen/edit` on REST).

---

## Resolved contract questions (as implemented)

The plan left these open; v1 decided them, and this document now records the decision rather than
listing an open question.

1. **`rev` ownership.** The device owns it. An incoming `rev` is parsed and ignored; `screen_set`
   assigns `previous + 1`. `row_update` bumps `rev` only when a value actually changes.
2. **Replaced `ask`.** A new `ask` while one is pending resolves the first as
   `{"promptId":<id>,"replaced":true}` and emits a `replaced` event. Options are **1–4**.
3. **`POST /api/events/wait` timeout.** Default 25 000 ms; values ≤0 or >25 000 are clamped to 25 000.
4. **`alert.tone`.** A tone name parsed by the same `ok`/`warn`/`err`/`muted` parser, default
   `"warn"`. There is no separate `info`/`urgent` enum; only `ask` has an `urgent` boolean.
5. **Modal/alert limits.** The limits table above is the implementation, not a proposal.
6. **`status.attr`.** Accepted (≤ 24) but ignored by the poller; a `multi_status` item's `attr` **is**
   polled. `ha_states` attributes are a separate, fixed eight-key subset.
7. **`row_update` scope.** Confirmed: it patches `value`/`on`/`tone`/`label` only; type, entity,
   range and action changes need `screen_set` or a `screen_edit` `set` row.
8. **Event kinds.** `tap`, `step`, `toggle`, `answer`, `cancelled`, `replaced`, `user_call`.
9. **HA error mapping.** Unconfigured → `503`; configured-but-failed `ha_call` → `500`; a failed poll
   marks `device_status.ha` false and renders the row `-`.
10. **`wait_for_answer` on an unknown/expired prompt.** A tool error, not `404`.
11. **`dropped`.** Returned by `events_get` and printed in the serial heartbeat. It counts events
    evicted from the retained history (journal compaction; or ring overflow when no journal is
    attached).
12. **HA configuration ownership.** Serial `CYDHA` and `ha_config_set` write the same NVS keys; the
    last write wins. The token is write-only on every surface.
13. **`screen_edit` apply order.** `clear` → `delete` → `set` → `title`/`theme`, independent of member
    order in the document. `set` replaces by id in place and appends a new id; ids in one `set` array
    must be unique; an unknown `delete` id is a tool error. A document whose result equals the current
    screen is a no-op (no `rev` bump, no rebuild, no store write).
14. **Message `ts` ownership.** Device-owned Unix epoch seconds (UTC), stamped by SNTP when the
    content is set/changed; preserved across an unchanged round-trip or reboot, re-stamped by
    `row_update` of `value`, and omitted while the clock is unsynchronised. The detail sheet is
    opened by a tap and is read-only.
15. **Display policy ownership.** Quiet hours and the day/night theme schedule belong to the
    device (`display_config`), not to a screen document: a `screen_set` cannot wipe them. A pending
    prompt overrides quiet brightness; the screen document's `theme` is never rewritten by the
    schedule (only the rendered preset is overridden). See D22.
16. **Timer and scheduled-alert ownership.** A timer row's `seconds` is document content; its
    running state is RAM-only and a reboot returns it to IDLE (no event is emitted for the reset).
    Completion is device-owned (DONE + "Timer done" alert + `timer_done` event within the 500 ms
    tick). A `screen_set` during a run is a no-op and does not reset the timer; `row_update` on a
    timer row accepts `label` only (value and tone are refused). A `timer` event is emitted only for
    a control that actually changed state. `alert {at}` needs a synchronised clock, refuses more
    than 24 h ahead, shows immediately when already due, is RAM-only (a reboot forgets a pending
    schedule), and is cancelled by `dismiss`. Both decisions are in D20.

## Known implementation deviations

These are real differences between the plan/target and the built firmware. They are fixes for a
future change, not contract; they are recorded here (and in [`AUDIT.md`](AUDIT.md)) so nobody reads
the target as already true.

| Area | Target | v1 reality |
|---|---|---|
| Request/response buffers | one static buffer | bounded, checked per-request allocation (4 KB body) plus a streamed reply and one 4 KB tool-result buffer, accepted by [D13](decisions/D13-bounded-transient-allocations.md) |
| HA attributes | full `attrs` object | fixed subset of eight keys so the 2 KB HA buffer holds it; `status.attr` reserved, `multi_status` item `attr` polled |
| HA scene list | derived from bound screen rows | all scenes via one fixed, caller-input-free `/api/template` on demand (4 KB capture, ≤48), amending I11 by [D15](decisions/D15-ha-scenes-fixed-template.md) |
| Offline/HA placeholder | em dash `—` | ASCII `-`, because the baked Montserrat fonts do not carry the em dash; a missing sensor value reads `-` |
| Request body framing | any HTTP client | `Transfer-Encoding: chunked` is refused with `501` by esp_http_server (no chunk decoder in `httpd_parse.c`), so a body must carry `Content-Length`. Clients that chunk above ~975 bytes cannot post a whole screen; `screen_edit` is the small-body path (see [Client notes](#client-notes)) |
| Event history | durable | **now durable** (D19): the newest 64 events persist in a SPIFFS journal and replay at boot; a 16-entry RAM ring remains the hot copy and fallback |
| Timer/scheduled-alert state | persisted | RAM-only by design (D20): a timer returns to IDLE on reboot and a scheduled alert is forgotten; neither is a document field |
| Public surface | `/health` only | three designed public routes (`/health`, `/`, `/.well-known/mcp.json`), by [D14](decisions/D14-intentional-public-routes.md); `/health` is liveness only (`{ok,uptime}`) |
| Debug endpoints | always present | `/debug/screen.ppm` and `/debug/click` are compiled only when `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y`; a release image has no `/debug/*` route |
