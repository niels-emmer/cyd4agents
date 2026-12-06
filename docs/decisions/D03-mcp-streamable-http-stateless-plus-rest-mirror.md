# D03 — MCP Streamable HTTP, stateless, no SSE, plus a REST mirror

**Date:** 2026-12-06 · **Status:** accepted

## Context

The device must be reachable by the MCP clients agents already use (Claude Code, Claude Desktop,
OpenCode, Cursor, scripts) on a board with 4 MB flash, no PSRAM and ~35 KB of free heap. MCP has a
Streamable HTTP transport that can use SSE for server-to-client messages, and it can be stateful via
`Mcp-Session-Id`.

At the same time, a human debugging the panel needs something simpler than JSON-RPC framing, and the
simulator/CI needs deterministic request-response.

## Decision

- **`POST /mcp`** speaks JSON-RPC 2.0, protocol `2025-06-18`, **stateless**: no `Mcp-Session-Id`, no
  server-initiated messages, no SSE. Methods: `initialize`, `notifications/initialized`, `ping`,
  `tools/list` (a static flash string), `tools/call`. Unknown method → `-32601`. `GET /mcp` → `405`.
- **`/api/*`** mirrors the same handlers as plain REST: screen, events, alert, ask, presence, HA,
  device.
- **One bearer gate** in front of both; `/health` is the only public route.

## Why

- **SSE costs a held connection and buffers.** Serving an event stream means keeping a socket, a
  retry/reconnect model and per-stream state alive on a device whose free block is ~24 KB. None of
  the 15 tools needs server push: `ask` returns its answer as a normal POST response.
- **Statelessness is cheap and robust.** Every request is independent; a dropped connection costs
  one call, not a session. There is no session table to exhaust or leak.
- **A static `tools/list` is nearly free.** The 15-tool schema is a `const char[]` in flash; it is
  not assembled per request and cannot drift between calls (I13).
- **The REST mirror is the debugging surface.** `curl /api/screen` and `/api/device` make the device
  inspectable without an MCP client, and they share the dispatcher, so a bug is never “REST works,
  MCP does not”.
- **`405` on `GET /mcp` is a statement.** It tells a client that this server does not offer a
  stream, instead of leaving it to hang.

## Rejected alternatives

- **SSE / a persistent event stream.** The DRAM and connection-management cost buys nothing for the
  in-turn interaction model (D05); an always-on subscriber is a future host, not the device.
- **Stateful sessions with `Mcp-Session-Id`.** A session table, expiry and per-session state, for
  clients that already work statelessly.
- **stdio transport.** Requires a host process to own the pipe — a direct violation of D01.
- **WebSocket.** The prior protocol, and its buffers were ~25 KB of the DRAM we just recovered.
- **MCP only, no REST.** Agents would be fine; humans, `curl`, CI and the simulator would not.

## Consequences

- Clients that require SSE or HTTPS need a bridge on the agent side (`npx -y mcp-remote
  http://<ip>/mcp`), not a firmware change.
- There is no server-initiated notification. Out-of-turn `alert`/`user_call` reaches an agent only
  when something polls the event ring; in-turn `ask` is the reliable path.
- Every tool call must be expressible as one request and one response. A future streaming tool would
  reopen this decision.
- The REST mirror is a second spelling of the same contract; [`MCP-API.md`](../MCP-API.md) must list
  both, and a change to one is a change to the other.
</content>
