# MCP + REST API

The complete wire contract for the on-device server. **Status: target contract (M3 for MCP, M2 for
REST); nothing is implemented yet.** Where the plan left a detail undefined it is called out in
[Open contract questions](#open-contract-questions) rather than silently decided.

Two surfaces, one gate, one model:

- **`POST /mcp`** — MCP Streamable HTTP, JSON-RPC 2.0, stateless, no SSE. This is the agent surface.
- **`/api/*`** — a thin REST mirror. Same handlers, same auth, friendlier for `curl` and scripts.
- **`GET /health`** — the only public route.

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
| Ask | `ask` | `{agent?,question,options[{id,label,tone?}],timeoutMs?,urgent?}` | `{promptId,option}` \| `{promptId,timeout:true}` |
| | `wait_for_answer` | `{promptId,timeoutMs?}` | `{promptId,option}` \| `{timeout:true}` |
| | `cancel_prompt` | `{promptId}` | `{ok}` |
| Observe | `events_get` | `{afterSeq}` | `{events[],nextSeq}` |
| | `presence` | `{agent,state,detail?}` | `{ok}` |
| HA | `ha_states` | `{entity?,domain?}` | `[{entity,state,attrs}]` |
| | `ha_call` | `{domain,service,entity_id?,data?}` | `{ok}` |
| | `ha_scenes` | — | `[{entity,name}]` |
| System | `device_status` | — | `{fw,ip,heap,wifi,ha,rev,pendingPrompt}` |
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
| `agent` | string | no | Who raised it (≤ 16) |
| `title` | string | yes | Banner headline (≤ 32) |
| `body` | string | no | One line (≤ 96) |
| `tone` | string | yes | `info` \| `urgent` (see open questions) |
| `sticky` | boolean | no | Stays until `dismiss`; default `false` |
| `timeoutMs` | integer | no | Non-sticky lifetime; default `6000` |

Returns `{"id":"a3"}`. Draws a banner over the current screen; `urgent` also pulses the backlight and
drives the LED red. Non-sticky alerts auto-dismiss; the status strip counts active alerts.

#### `dismiss`

| Argument | Type | Required |
|---|---|---|
| `id` | string | yes |

Returns `{"ok":true}`. Unknown id is a tool error (`isError: true`).

### Ask

#### `ask`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `agent` | string | no | Shown as “`<agent>` asks:” (≤ 16) |
| `question` | string | yes | ≤ 96; the modal wraps at two lines |
| `options` | array | yes | 2–5 `{id,label,tone?}`; ids are slugs, labels ≤ 16 |
| `timeoutMs` | integer | no | Per-call wait, `1..25000`; default `25000` |
| `urgent` | boolean | no | Marks the prompt urgent (LED/backlight escalation) |

Blocks until a tap or the per-call window expires. This is the primary interaction: the answer comes
back **inside the same tool call**.

```json
{"promptId":"p7","option":"yes"}
```

or, when the human has not answered within `timeoutMs`:

```json
{"promptId":"p7","timeout":true}
```

The prompt remains pending after a timeout; continue with `wait_for_answer`. A new `ask` while one is
pending replaces it; the replaced call resolves with a replaced outcome (exact shape is an open
question). The prompt is auto-cancelled after 5 minutes.

#### `wait_for_answer`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `promptId` | string | yes | The pending prompt |
| `timeoutMs` | integer | no | `1..25000`; default `25000` |

Returns `{"promptId":"p7","option":"no"}` or `{"timeout":true}`. If the prompt was answered between
calls, it returns the recorded answer; if it was cancelled or replaced, it is a tool error.

#### `cancel_prompt`

| Argument | Type | Required |
|---|---|---|
| `promptId` | string | yes |

Returns `{"ok":true}`. Removes the modal; a waiter on that prompt resolves as cancelled.

### Observe

#### `events_get`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `afterSeq` | integer | yes | Return events with `seq > afterSeq`; `0` means “from the start of the ring” |

Returns:

```json
{"events":[{"seq":41,"ts":912340,"rowId":"klight","kind":"toggle","data":"on"}],"nextSeq":41}
```

`ts` is milliseconds since boot (monotonic, not wall time). Ring capacity is 16; overflow drops the
oldest and increments a `dropped` counter, which the serial heartbeat prints (exposing it to agents
is an open question). If `afterSeq` is older than the oldest retained event, the response starts at
the oldest and the gap is visible in the sequence numbers.

#### `presence`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `agent` | string | yes | ≤ 16 |
| `state` | string | yes | `thinking` \| `idle` \| `error` |
| `detail` | string | no | ≤ 32, shown in the status strip |

Returns `{"ok":true}`. Renders “Claude · thinking…” in the strip; `idle` clears it, and any presence
older than 60 s without a keepalive is cleared automatically.

### Home Assistant

#### `ha_states`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `entity` | string | no | One entity, e.g. `sensor.living_temperature` |
| `domain` | string | no | All bound/known entities in a domain, e.g. `light` |

Returns an array:

```json
[{"entity":"sensor.living_temperature","state":"21.5","attrs":{"unit_of_measurement":"°C"}}]
```

Exactly one of `entity`/`domain` should be supplied; both omitted returns the bound rows' entities.
Reads are per-entity internally; a `domain` query fans out over the bound set, not the full HA dump
(I11).

#### `ha_call`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `domain` | string | yes | e.g. `light` |
| `service` | string | yes | e.g. `toggle` |
| `entity_id` | string | no | Target entity |
| `data` | object | no | Service data, e.g. `{"brightness":128}` |

Returns `{"ok":true}`. Proxies `POST /api/services/<domain>/<service>` with
`{"entity_id":…, ...data}`. HA errors are tool errors with HA's status and message; they are never
silently swallowed.

#### `ha_scenes`

No arguments. Returns `[{"entity":"scene.good_night","name":"Good night"}]`, derived from the bound
scene entities or a cached scene list.

### System

#### `device_status`

No arguments.

```json
{"fw":"0.1.0","ip":"192.168.1.50","heap":41200,"wifi":"up","ha":"up","rev":7,"pendingPrompt":null}
```

`wifi`: `up` \| `connecting` \| `down`. `ha`: `up` \| `down` \| `unconfigured`. `pendingPrompt` is
`null` or `{promptId, question, options[]}`. `heap` is free heap in bytes; `free_block` is in the
serial heartbeat, not here.

#### `set_brightness`

| Argument | Type | Required | Notes |
|---|---|---|---|
| `percent` | integer | yes | `0..100` |

Returns `{"ok":true}`. Sets the backlight PWM; persisted in NVS so a reboot keeps it.

---

## REST mirror

Same handlers, same bearer gate, same limits. The MCP `tools/call` wrapper is dropped: bodies are the
tool arguments directly, except `screen_set`, where `POST /api/screen` takes the **screen document
itself**, not `{"screen": …}`.

| Method & path | Body / query | Maps to |
|---|---|---|
| `GET /health` | — | Public: `{fw, ip, heap, wifi, uptime}` |
| `GET /api/device` | — | `device_status` |
| `GET /api/screen` | — | `screen_get` |
| `POST /api/screen` | screen document | `screen_set` |
| `PATCH /api/screen/row/{id}` | `{value?,on?,tone?,label?}` | `row_update` |
| `GET /api/events?after=<seq>` | query | `events_get` |
| `POST /api/events/wait` | `{afterSeq, timeoutMs?}` | block until a new event or timeout |
| `GET /api/alert` | — | list active alerts |
| `POST /api/alert` | alert arguments | `alert` |
| `DELETE /api/alert/{id}` | — | `dismiss` |
| `POST /api/ask` | ask arguments | `ask` |
| `POST /api/ask/{id}/wait` | `{timeoutMs?}` | `wait_for_answer` |
| `DELETE /api/ask/{id}` | — | `cancel_prompt` |
| `POST /api/presence` | presence arguments | `presence` |
| `GET /api/ha/states?entity=&domain=` | query | `ha_states` |
| `POST /api/ha/call` | `{domain,service,entity_id?,data?}` | `ha_call` |
| `GET /api/scenes` | — | `ha_scenes` |

`GET /api/events?after=0` and `POST /api/events/wait` exist so a script can follow taps without an
MCP client. `POST /api/events/wait` is bounded by the same 25 s ceiling as `ask` (the exact default
is an open question).

---

## Screen document

A screen is a title and up to **8 rows**. It carries values and bindings; it never carries pixels,
colours, coordinates or images (I2).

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

`attr` names a Home Assistant attribute to display instead of the entity state (e.g.
`current_temperature`). Its exact syntax is an open question.

### Action kinds

| Kind | Shape | Effect |
|---|---|---|
| HA service | `{"kind":"ha","domain":"light","service":"toggle","entity":"light.kitchen"}` | `POST /api/services/light/toggle` |
| HA scene | `{"kind":"ha_scene","entity":"scene.good_night"}` | `POST /api/services/scene/turn_on` |
| Event only | `{"kind":"event","event":"reply","data":"yes"}` | Emits into the ring; no external call |
| Nothing | `{"kind":"none"}` | Visual affordance only |

The event `data` field is capped at 32 bytes by the ring entry (plan §8).

### Limits

| Limit | Value | Enforced by |
|---|---|---|
| Rows per screen | 8 | parser |
| `title` | ≤ 32 chars | parser |
| `label` | ≤ 24 chars | parser |
| `value` | ≤ 24 chars | parser |
| `unit` | ≤ 8 chars (proposed) | parser |
| Row `id` | `[a-z0-9][a-z0-9-]{0,31}`, unique | parser |
| Request body | ≤ 4096 bytes | HTTP layer |
| Screen document | ≤ 3072 bytes | parser |
| Bound HA entities | ≤ 8 | model |
| Event ring | 16 entries | events |
| Prompt lifetime | 5 minutes | prompt |
| Per-call block | ≤ 25 000 ms | handler |
| Alert title / body | ≤ 32 / ≤ 96 (proposed) | parser |
| Question / option label / option count | ≤ 96 / ≤ 16 / 2–5 (proposed) | parser |

Anything over a limit is rejected with `400` and a `detail` naming the field or the byte count. A
partial screen is never applied.

---

## Errors

### HTTP

| Status | Body | When |
|---|---|---|
| `400` | `{"error":"bad_request","detail":"unknown field rows[2].colour"}` | Invalid JSON, over a limit, unknown field, bad enum |
| `401` | `{"error":"unauthorized"}` | Missing/wrong bearer token (all non-`/health` routes) |
| `404` | `{"error":"not_found"}` | Unknown route, row id or prompt id |
| `405` | `{"error":"method_not_allowed"}` + `Allow` | e.g. `GET /mcp` |
| `503` | `{"error":"unavailable","detail":"ha down"}` | HA call while HA is unreachable (see open questions) |

`/health` always answers `200` when the HTTP server is up, even if WiFi is down or HA is
unconfigured; it reports those in its body.

### JSON-RPC

Delivered as HTTP `200` with an `error` object (standard JSON-RPC), **except** auth failures, which
are HTTP `401`.

| Code | Meaning |
|---|---|
| `-32700` | Parse error (malformed JSON) |
| `-32600` | Invalid request (not a JSON-RPC 2.0 envelope) |
| `-32601` | Method not found |
| `-32602` | Invalid params (missing/typed-wrong tool argument) |
| `-32603` | Internal error (bounded failure, e.g. model full) |

`-32602` carries `data: {"tool":"row_update","detail":"unknown row id \"kitchen\""}` so an agent can
correct itself without guessing.

---

## Worked examples

### Health (public)

```sh
curl -s http://<ip>/health
# {"fw":"0.1.0","ip":"192.168.1.50","heap":41200,"wifi":"up","uptime":93}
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
# {"promptId":"p7","option":"yes"}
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

## Open contract questions

These are places where the build plan is silent, ambiguous or self-contradictory. They are listed here
so they are decided deliberately at the named milestone, not resolved silently by an implementation.

1. **Who owns `rev`?** The plan's screen example includes `"rev":7`, while `screen_set {screen}`
   returns `{rev}`. This document treats the device as owner and ignores `rev` on write; confirm at
   M2, and decide whether a stale client `rev` should be rejected (`409`) or ignored.
2. **The replaced-`ask` result shape.** Plan §8 says a replaced pending `ask` resolves with
   `{replaced:true}`, but the tool's documented result union is `{promptId, option}` |
   `{promptId, timeout:true}`. One of the two needs to change.
3. **`POST /api/events/wait` timeout.** The route exists in the plan but has no stated default or
   maximum. This document bounds it at 25 s by analogy with `ask`; confirm at M4.
4. **`alert.tone` values.** Plan §8 describes “info amber, urgent red”, but the argument has no enum.
   This document uses `info` \| `urgent`; confirm at M4.
5. **Modal limits.** The plan caps `title`, `label`, `value` and ids, but not `question`, `agent`,
   alert `body`, option count or option label. The proposed values in the limits table are a 320×240
   fit, not a plan fact.
6. **`status.attr` syntax.** A string attribute name is assumed; whether it is a plain key
   (`current_temperature`) or a path is undecided.
7. **`row_update` scope.** It cannot change `unit`, `entity`, `min`/`max` or actions. Confirm that
   this is intended (it keeps patching cheap and non-flickering), or extend the argument set at M2.
8. **Event `kind` vocabulary.** The ring stores a `kind`, but the plan does not enumerate values.
   This document assumes `tap`, `toggle`, `stepper`, `action`, `answer`, `user_call`, `replaced`.
9. **HA error mapping.** HA failures are specified as “HA down → rows show —”; the HTTP/REST error
   shape for a failed `ha_call` (503 vs 502 vs tool error only) is not fixed.
10. **`wait_for_answer` on an unknown/expired prompt.** `404`/tool error is the obvious answer, but
    the plan does not say.
11. **Where the `dropped` count surfaces.** The ring counts drops, but no tool or route returns it in
    the plan. This document prints it in the heartbeat; exposing it in `device_status` or
    `events_get` is a contract addition to decide at M4.
</content>
