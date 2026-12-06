# MCP + REST API

The complete wire contract for the on-device server. **Status: implemented in firmware v1 and
verified over WiFi**, except where a section marks a known gap. The shapes below are the ones the
firmware actually returns; where the plan's target differed, the implemented shape wins and the
difference is called out in [Known implementation deviations](#known-implementation-deviations).

Two surfaces, one gate, one model:

- **`POST /mcp`** — MCP Streamable HTTP, JSON-RPC 2.0, stateless, no SSE. This is the agent surface.
- **`/api/*`** — a thin REST mirror. Same handlers, same auth, friendlier for `curl` and scripts.
- **`GET /health`** — the public liveness route. `GET /` returns the same body (public alias).

Everything a screen needs is in the model described in [Screen document](#screen-document). There is
no second state store and no session.

---

## Base URL and auth

The device prints its URL at boot:

```
joined "<ssid>" ip=192.168.1.50 http://192.168.1.50/mcp
```

Every request except `GET /health` must carry:

```
Authorization: Bearer <device-token>
```

The token is provisioned with `CYDTOKEN <device-token>` and lives only in NVS (I9). A missing or
wrong token is `401` with `{"error":"unauthorized"}` and **no** JSON-RPC body — authentication
happens before JSON-RPC parsing. There are no cookies, no sessions, no `Mcp-Session-Id`, and no
per-client state.

HTTP is plain, on the LAN, by design (D07). Do not expose the device to the internet.

---

## MCP transport

| Property | Value |
|---|---|
| Method | `POST /mcp` only |
| Content type | `application/json` |
| Protocol version | `2025-06-18` |
| Session | none (stateless) |
| Streaming | none; no SSE, no chunked event stream |
| Body limit | 4096 bytes (I3) |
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
| `tools/list` | `{tools:[{name,description,inputSchema}]}` | The 15 tools, from a static flash string (I13) |
| `tools/call` | `{content:[{type:"text",text:"<json>"}], isError?}` | `text` is the tool's JSON result |
| anything else | error `-32601` | `Method not found` |

`initialize` result:

```json
{
  "protocolVersion": "2025-06-18",
  "capabilities": { "tools": {} },
  "serverInfo": { "name": "cyd4agents", "version": "0.1.0" }
}
```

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

## The 15 tools

Names, argument shapes and result shapes are exactly these. There are 15; `tools/list` returning a
different number is a failing test (I13).

| Group | Tool | Arguments | Result |
|---|---|---|---|
| Screen | `screen_get` | — | `{rev,title,rows[]}` |
| | `screen_set` | `{screen}` | `{rev}` |
| | `row_update` | `{id,value?,on?,tone?,label?}` | `{rev}` |
| Attention | `alert` | `{agent?,title,body?,tone,sticky?,timeoutMs?}` | `{id}` |
| | `dismiss` | `{id}` | `{ok}` |
| Ask | `ask` | `{agent?,question,options[{id,label,tone?}],timeoutMs?,urgent?}` | `{promptId,option}` \| `{promptId,timeout:true}` \| `{promptId,replaced:true}` |
| | `wait_for_answer` | `{promptId,timeoutMs?}` | same union; tool error if no longer pending |
| | `cancel_prompt` | `{promptId}` | `{ok}` |
| Observe | `events_get` | `{afterSeq}` | `{events[],nextSeq,dropped}` |
| | `presence` | `{agent,state,detail?}` | `{ok}` |
| HA | `ha_states` | `{entity?,domain?}` | `[{entity,state,attrs}]` |
| | `ha_call` | `{domain,service,entity_id?,data?}` | `{ok}` |
| | `ha_scenes` | — | `[{entity,name}]` |
| System | `device_status` | — | `{fw,ip,heap,freeBlock,wifi,ha,rev,pendingPrompt}` |
| | `set_brightness` | `{percent}` | `{ok}` |

### Screen

#### `screen_get`

No arguments. Returns the current model.

```json
{"rev":7,"title":"Home","rows":[{"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"}]}
```

#### `screen_set`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `screen` | object | yes | `{title, rows[]}`; see [Screen document](#screen-document) |

Returns `{"rev":N}` where `N` is the new monotonic revision. Replaces the whole screen and rebuilds
the rows. The device owns `rev` (see the open questions).

#### `row_update`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `id` | string | yes | Row id to patch |
| `value` | string | no | New value text (≤ 24) |
| `on` | boolean | no | New toggle state |
| `tone` | string | no | `ok` \| `warn` \| `err` \| `muted` |
| `label` | string | no | New label (≤ 24) |

Returns `{"rev":N}` (unchanged revision). Patches one row **in place**: no screen rebuild, no
flicker. This is what the HA poller uses. It cannot change a row's `type`, `entity`, `unit`, range or
action — those are `screen_set` territory.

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

Returns `{"id":3}` (an integer). Draws a banner over the current screen. `err`/`warn` drive the status
colour; an urgent `ask` drives the LED escalation. Non-sticky alerts auto-dismiss; the status strip
counts active alerts.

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

The prompt remains pending after a timeout; continue with `wait_for_answer`. A new `ask` while one is
pending replaces it and the replaced call resolves `{promptId,replaced:true}` with a `replaced` event.
The prompt is auto-cancelled after 5 minutes. If a waiter loses a race to a cancellation, the tool
returns an `isError` result with `"prompt was cancelled"`.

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
| `afterSeq` | integer | yes | Return events with `seq > afterSeq`; `0` means “from the start of the ring” |

Returns:

```json
{"events":[{"seq":41,"ts":912340,"row":"klight","kind":"toggle","data":"on"}],"nextSeq":42,"dropped":0}
```

The event key is **`row`** (not `rowId`), and the response always includes `dropped`. `ts` is
milliseconds since boot (monotonic, not wall time). Emitted kinds: `tap`, `step`, `toggle`, `answer`,
`cancelled`, `replaced`, `user_call`. Ring capacity is 16; overflow drops the oldest and increments
`dropped`. If `afterSeq` is older than the oldest retained event, the response starts at the oldest
and the gap is visible in the sequence numbers.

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
| `entity` | string | no | One entity, e.g. `sensor.living_temperature` |
| `domain` | string | no | All bound/known entities in a domain, e.g. `light` |

Returns an array of `{"entity","state"}` entries for **entity-bound rows in the current screen**:

```json
[{"entity":"sensor.living_temperature","state":"21.5"}]
```

`attrs` are not parsed in v1. `entity` filters to one bound entity; `domain` filters the bound set by
`<domain>.`; both omitted returns every bound entity. An arbitrary unbound entity therefore returns
`[]` — the read is always per bound row, never the full HA dump (I11). When HA is unconfigured the tool
returns `503` / `isError` with `"home assistant is not configured"`.

#### `ha_call`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `domain` | string | yes | e.g. `light` |
| `service` | string | yes | e.g. `toggle` |
| `entity_id` | string | no | Target entity |
| `data` | object | no | Service data, e.g. `{"brightness":128}` |

Returns `{"ok":true}`. Proxies `POST /api/services/<domain>/<service>` with
`{"entity_id":…, ...data}`. A transport failure is a tool error (`"home assistant call failed"`, HTTP
`500`); an unconfigured HA is `503`. **Known gap:** `domain`/`service`/`entity_id` are length-bounded
but not charset-validated before being placed in the URL/body (see AUDIT.md).

#### `ha_scenes`

No arguments. Returns `[{"entity":"scene.good_night","name":"Good night"}]`, derived from the
`ha_scene` action rows in the current screen (no HA call).

### System

#### `device_status`

No arguments.

```json
{"fw":"0.1.0","ip":"192.168.101.220","heap":79120,"freeBlock":57344,
 "wifi":true,"ha":false,"rev":7,"pendingPrompt":null}
```

`heap` is free heap and `freeBlock` the largest free block, both in bytes. `wifi` and `ha` are JSON
**booleans** (`ha` is `false` when unconfigured *or* currently unreachable; `ha_states`' `503`
distinguishes "not configured"). `pendingPrompt` is `null` or `{"id":<integer>}` (the full question is
not included).

#### `set_brightness`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `percent` | integer | yes | `0..100` |

Returns `{"ok":true}`. Sets the backlight PWM immediately. **Not persisted** in v1: a reboot returns
the backlight to 100%.

---

## REST mirror

Same handlers, same bearer gate, same limits. The MCP `tools/call` wrapper is dropped: bodies are the
tool arguments directly, except `screen_set`, where `POST /api/screen` takes the **screen document
itself**, not `{"screen": …}`.

| Method & path | Body / query | Maps to |
|---|---|---|
| `GET /health` (and `GET /`) | — | Public: `{fw, ip, heap, wifi:bool, uptime}` |
| `GET /api/device` | — | `device_status` |
| `GET /api/screen` | — | `screen_get` |
| `POST /api/screen` | screen document (or `{"screen":…}`) | `screen_set` |
| `PATCH /api/screen/row/{id}` | `{value?,on?,tone?,label?}` | `row_update` |
| `GET /api/events?after=<seq>` | query | `events_get` |
| `POST /api/events/wait` | `{afterSeq, timeoutMs?}` | block until a new event or timeout |
| `GET /api/alert` | — | list active alerts |
| `POST /api/alert` | alert arguments | `alert` |
| `DELETE /api/alert/{id}` | — | `dismiss` (`{ok:false}` for unknown id) |
| `POST /api/ask` | ask arguments | `ask` |
| `POST /api/ask/{id}/wait` | `{timeoutMs?}` | `wait_for_answer` |
| `DELETE /api/ask/{id}` | — | `cancel_prompt` |
| `POST /api/presence` | presence arguments | `presence` |
| `GET /api/ha/states?entity=&domain=` | query | `ha_states` |
| `POST /api/ha/call` | `{domain,service,entity_id?,data?}` | `ha_call` |
| `GET /api/scenes` | — | `ha_scenes` |
| `POST /api/brightness` | `{percent}` | `set_brightness` |
| `GET /debug/screen.ppm` | — | dev: stream a 320×240 PPM (bearer-gated) |
| `POST /debug/click` | `{"id":"<row>"}` | dev: replay a tap from the LVGL task (bearer-gated) |

`GET /api/events?after=0` and `POST /api/events/wait` exist so a script can follow taps without an
MCP client. `POST /api/events/wait` is bounded by the same 25 s ceiling as `ask`.

Every route above except `GET /health` and `GET /` passes the bearer gate. Unknown paths fall through
to an **unauthenticated** `404` (`{"error":"no such route"}`) — a minor information leak, noted in
AUDIT.md. `GET /mcp` is `405` with `Allow: POST`.

---

## Screen document

A screen is a title and up to **8 rows**. It carries values and bindings; it never carries pixels,
colours, coordinates or images (I2). The title is part of the document (and `screen_get`), but the
device's title bar is an opt-in build option that is **off by default**; the bottom status strip is
the only chrome.

```json
{
  "title": "Home",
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
to `screen_set` unchanged; `rev` is ignored on write (device-owned).

### Rows

| `type` | Fields | Tap behaviour |
|---|---|---|
| `status` | `id`, `label`, `value`, `unit?`, `tone?`, `entity?`, `attr?` | Emits an event (or no-op). If `entity`/`attr` are present, the poller keeps `value` current. |
| `action` | `id`, `label`, `action{kind,…}` | Runs the action, then emits an event |
| `toggle` | `id`, `label`, `on`, `entity`, `service?` | Calls the service (default `homeassistant.toggle`) and emits an event |
| `stepper` | `id`, `label`, `value`, `min`, `max`, `step`, `unit?`, `entity`, `service`, `field` | `−`/`+` clamp to `min`/`max`, call the service, emit an event |
| `divider` | no id, no fields | None; a visual separator |

`tone` is `ok` (green), `warn` (amber), `err` (red) or `muted` (grey). Unknown `tone` is a `400`.

`attr` is accepted by the parser (≤ 24 chars) but **not used by the v1 poller**, which displays the
entity `state` string only. Treat it as reserved.

### Action kinds

| Kind | Shape | Effect |
|---|---|---|
| HA service | `{"kind":"ha","domain":"light","service":"toggle","entity":"light.kitchen"}` | `POST /api/services/light/toggle` |
| HA scene | `{"kind":"ha_scene","entity":"scene.good_night"}` | `POST /api/services/scene/turn_on` |
| Event only | `{"kind":"event","event":"reply","data":"yes"}` | Emits into the ring; no external call |
| Nothing | `{"kind":"none"}` | Visual affordance only |

Action `data` is capped at 40 bytes; the event-ring `data` field is also capped at 40 bytes.

### Limits

These are the firmware's actual field buffers (`cap - 1`).

| Limit | Value | Enforced by |
|---|---|---|
| Rows per screen | 8 | parser |
| `title` | ≤ 32 chars | parser |
| `label` | ≤ 24 chars | parser |
| `value` | ≤ 24 chars | parser |
| `unit` | ≤ 9 chars | parser |
| `entity` | ≤ 63 chars | parser |
| `service` | ≤ 32 chars | parser |
| `field` / `attr` / event name | ≤ 24 chars | parser |
| Action `data` | ≤ 40 chars | parser |
| Row `id` | `[a-z0-9][a-z0-9-]{0,31}`, unique | parser |
| Internal `domain` (action) | ≤ 19 chars | parser |
| Request body | ≤ 4096 bytes | HTTP layer |
| Screen document | ≤ 3072 bytes | parser |
| Bound HA entities | ≤ 8 | poller |
| Event ring | 16 entries | events |
| Event `data` | ≤ 40 chars | ring entry |
| Prompt lifetime | 5 minutes | events |
| Per-call block | ≤ 25 000 ms | handler |
| Alert title / body | ≤ 48 / ≤ 96 | parser (`alert` args) |
| Question / agent / presence detail | ≤ 128 / ≤ 24 / ≤ 40 | args |
| Option label / option count | ≤ 24 / 1–4 | `parse_options` |

Anything over a limit is rejected with `400` and a message naming the field or the byte count. A
partial screen is never applied.

---

## Errors

### HTTP

| Status | Body | When |
|---|---|---|
| `400` | `{"error":"unknown field \"colour\""}` | Invalid JSON, over a limit, unknown field, bad enum, bad argument |
| `401` | `{"error":"missing or invalid bearer token"}` | Missing/wrong bearer token on a gated route |
| `404` | `{"error":"no such route"}` | Unknown path (unauthenticated) |
| `405` | empty body + `Allow: POST` | `GET /mcp` |
| `500` | `{"error":"home assistant call failed"}` | HA service call failed |
| `503` | `{"error":"home assistant is not configured"}` | `ha_states`/`ha_call`/`ha_scenes` with no `CYDHA` |

The error body is a single `error` string; the firmware does not emit a separate `detail` field on
REST. `/health` (and `/`) always answers `200` when the HTTP server is up, even if WiFi is down or HA
is unconfigured; it reports those in its body.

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

### Health (public)

```sh
curl -s http://<ip>/health
# {"fw":"0.1.0","ip":"192.168.101.220","heap":79120,"wifi":true,"uptime":93}
```

### Set a screen over REST

```sh
curl -s -X POST http://<ip>/api/screen \
  -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"title":"Home","rows":[{"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"}]}'
# {"rev":8}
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

- **MCP clients that insist on HTTPS.** A plain-HTTP remote is refused by some desktop clients.
  `npx -y mcp-remote http://<ip>/mcp` is the per-client bridge; it runs **on the agent side** and is
  not a product dependency. Add `--header "Authorization: Bearer <device-token>"` for auth.
- **A client that only does SSE.** `GET /mcp` is `405` on purpose: there is no event stream. Use a
  client that supports Streamable HTTP POST, or `mcp-remote`.
- **Retries.** An `ask` that returns `{"timeout":true}` is not an error; call `wait_for_answer` or
  `cancel_prompt`. Do not re-issue `ask`, which would replace the pending prompt.
- **Token handling.** Pass the token in an `Authorization` header. Do not put it in a URL, a screen
  document, or a chat message.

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
6. **`status.attr`.** Accepted (≤ 24) but ignored by the poller in v1.
7. **`row_update` scope.** Confirmed: it patches `value`/`on`/`tone`/`label` only; type, entity,
   range and action changes require `screen_set`.
8. **Event kinds.** `tap`, `step`, `toggle`, `answer`, `cancelled`, `replaced`, `user_call`.
9. **HA error mapping.** Unconfigured → `503`; configured-but-failed `ha_call` → `500`; a failed poll
   marks `device_status.ha` false and renders the row `-`.
10. **`wait_for_answer` on an unknown/expired prompt.** A tool error, not `404`.
11. **`dropped`.** Returned by `events_get` and printed in the serial heartbeat.

## Known implementation deviations

These are real gaps between the plan/target and the built firmware. They are fixes for a future
change, not contract; they are recorded here (and in [`AUDIT.md`](AUDIT.md)) so nobody reads the
target as already true.

| Area | Target | v1 reality |
|---|---|---|
| Screen persistence | two-slot SPIFFS + read-back + NVS slot pointer (I6) | one file `/spiffs/screen.json`, overwritten; a torn write can lose the cache |
| Request/response buffers | static fixed buffers, no malloc (I3) | bounded per-request `malloc` of the ≤4 KB body and ≤8 KB response, freed after each request |
| Blocking `ask` | `httpd_req_async_handler_begin()` (I10) | synchronous semaphore wait on one HTTP worker, up to 25 s |
| HA service args | entity/domain/service validated before URL/body | length-bounded only, not charset-validated |
| Brightness | persisted in NVS | applied only; resets to 100% on reboot |
| Public routes | `/health` only | `/health` and `/` return the health body; unknown paths return an unauthenticated `404` |
| Token compare | constant-time | `strcmp` (non-constant-time; low risk on a trusted LAN) |
| Visual gate | simulator pixel diff in CI | no simulator; panel + human only |
| Event history | durable | RAM-only ring, lost on reboot |
| HA attributes | `attrs` returned / `attr` bound | `state` string only; `attr` reserved |
</content>
