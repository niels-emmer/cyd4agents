# D04 — Home Assistant via a device-side REST proxy

**Date:** 2026-12-06 · **Status:** accepted

## Context

The panel must show live HA values and control HA entities. Three placements were possible: the
device calls HA's REST API directly; the device is an MCP **client** to some HA MCP server; or the
agent is the only thing that talks to HA.

The constraint is that the panel has to work **with no agent connected**: a bound temperature must
update and a toggle must fire while nobody is chatting.

## Decision

The device is a **REST proxy to Home Assistant**:

- `GET /api/states/<entity_id>` per bound row, every 5 s, staggered, at most 8 bound entities.
- `POST /api/services/<domain>/<service>` with `{"entity_id": …}` plus optional data.
- A long-lived HA token in NVS, provisioned with `CYDHA <base-url> <ha-token>`.
- Plain HTTP on the LAN only; TLS is not attempted (D07).

## Why

- **The panel is useful without an agent.** The poller and the tap handlers run on the device, so a
  sensor keeps updating and a toggle keeps working with no chat session alive.
- **HA is already the source of truth.** Proxying its REST API does not duplicate state, invent an
  entity model, or require a per-entity mapping file; the screen row names the entity.
- **Per-entity reads are small.** `/api/states/<entity>` fits the 2 KB response buffer; the full
  `/api/states` dump does not, and would stall the poller (I11).
- **The agent does not need HA credentials.** A `ha_call` tool goes through the device, so the token
  stays in NVS and out of prompts and client configs.
- **It is one client, not a stack.** `esp_http_client` is already in ESP-IDF; no MQTT broker, no
  Home Assistant integration to install, no second protocol.

## Rejected alternatives

- **The device as an MCP client to HA.** Would add an MCP client, a second JSON-RPC implementation,
  session handling and discovery to a device that just recovered 27 KB. HA's REST API is simpler and
  already running.
- **Agent-side HA only.** The panel would be dead without an agent: no polling, no tap-to-toggle,
  and every interaction would need a live model in the loop.
- **MQTT.** A broker to run and secure, a second state path, and retained-message semantics; more
  moving parts than the problem needs.
- **Home Assistant's WebSocket API.** Needs a persistent connection and message framing; the same
  DRAM objection as SSE (D03).

## Consequences

- **HA must be reachable over plain HTTP on the LAN.** If HA is TLS-only internally, M5 is blocked;
  the documented response is to stop and revisit, not to bolt on TLS or disable verification.
- The HA token's HA-side permissions are the real blast radius of a compromised device. Issue a
  token scoped to the entities the panel uses and revoke it if the device is lost.
- Polling is bounded: 8 entities, 5 s. More entities need a different design (a bound-set bump is a
  DRAM decision).
- A failed poll marks HA `down`, rows render `—`, and retries back off; the panel never blocks on HA.
</content>
