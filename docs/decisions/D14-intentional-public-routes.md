# D14 — Three intentional public routes: health, landing and discovery

**Date:** 2026-12-06
**Status:** accepted — supersedes the "/health is the only public route" wording of I8 and resolves F6

## Context

I8 said every route except `GET /health` passes the bearer gate. The built v1 also served the health
body at `GET /` and returned an unauthenticated `404` for unknown paths (F6). Both were accidents of
convenience, not decisions.

Two needs are real and cannot be met behind the token:

1. **A human who has just flashed the board** needs a page that says what it is and where the API
   lives, before they have copied a token off the serial console.
2. **An agent given only an IP address** needs a machine-readable entry point that names the MCP
   endpoint and protocol. Requiring the token to discover `/mcp` inverts the bootstrap order.

At the same time, an unauthenticated `404` that distinguishes existing from missing routes is a small
information leak with no compensating value.

## Decision

Exactly three routes are public, and each is deliberate:

| Route | Method | Returns | Why public |
|---|---|---|---|
| `/health` | GET | `{ok,uptime}` | Liveness; no state or credential. **Amended (security quick wins):** the body was trimmed from `{fw,ip,heap,wifi,uptime}` so an unauthenticated host cannot fingerprint the build/IP/heap; detail moved to the gated `device_status`. |
| `/` | GET | minimal HTML landing page | Human onboarding; points at `/mcp`, `/health`, `/.well-known/mcp.json` |
| `/.well-known/mcp.json` | GET | `{name,mcp,protocol,auth,health,hostname,tools}` | Machine discovery of the MCP endpoint before auth |

Everything else — every `/api/*`, `POST /mcp`, `/debug/*`, and the catch-all — passes the bearer
gate. Unknown paths now return `401` without a token and `404` only when authenticated, so route
existence is not exposed to an unauthenticated caller. `/debug/*` is a development-build extra
(`CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS`, default `n`), not part of a release image.

The discovery document is static and contains only public facts: the service name, the MCP path, the
protocol version, that auth is bearer, the health path, the DHCP hostname (D08) and the tool count. It
never contains a token, a URL credential, screen data or event data.

## Rejected alternatives

- **Keep `/health` as the only public route.** An agent cannot discover `/mcp` without being told out
  of band; a human cannot confirm what the device is before provisioning. This was F6's status quo.
- **Serve the health body at `/`.** Confuses a browser, exposes liveness at a second path, and gives a
  human nothing useful. Replaced with a real landing page.
- **Keep the unauthenticated `404`.** Leaks route existence and contradicts the one-gate rule for no
  benefit; the catch-all is now gated like every other route.
- **Put discovery behind the token.** Inverts bootstrap; a discovery document that requires the secret
  it describes is not discovery.
- **Advertise tool details in discovery.** Duplicates `tools/list`, grows the public surface, and can
  drift. Discovery names the endpoint; `tools/list` describes the tools.

## Consequences

- I8 is amended: `/health`, `/` and `/.well-known/mcp.json` are the intentional public routes; all
  other routes, including the catch-all, are gated.
- F6 is superseded (see [`../AUDIT.md`](../AUDIT.md)): the "public alias" is now a designed landing
  page, and the open `404` is gone.
- [`../threat-models/device.md`](../threat-models/device.md), [`../../SECURITY.md`](../../SECURITY.md)
  and [`../MCP-API.md`](../MCP-API.md) must describe exactly these three routes.
- The tool count in discovery and `tools/list` is one macro (`CYD_MCP_TOOL_COUNT`); a mismatch is a
  defect.
