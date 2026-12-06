# D13 — Bounded transient allocations in the HTTP/MCP layer

**Date:** 2026-12-06
**Status:** accepted — amends I3

## Context

I3 says the JSON parse and write are bounded and "never malloc". The parser and writer are: the body
is parsed in place and the screen model is fixed arrays. The *transport* layer around them is not.
`httpd.c` and `mcp.c` take a per-request `malloc` for the request body (≤ 4096 bytes) and for the
response (now ≤ 16 KB, because `tools/list` carries self-describing schemas). Those allocations are
checked, bounded and freed before the handler returns, but they are not a static buffer, so the I3
wording was false as written (reported as F2 in [`../AUDIT.md`](../AUDIT.md)).

Why the buffers are dynamic rather than static:

- `esp_http_server` may run several handlers concurrently on different workers. One static response
  buffer shared between them would be a data race; one per worker would permanently cost
  `workers × 16 KB` of DRAM.
- The device has ~79 KB free heap at boot. A transient 16 KB allocation fits; permanently reserving
  it does not, and the largest free block is the real constraint, not total heap.
- The self-describing `tools/list` payload is ~11.2 KB. An 8 KB static buffer could not hold it, and
  truncating a tool listing is not acceptable (a client cannot call what it cannot see).

## Decision

Accept **bounded, checked, per-request transient allocations** in the HTTP/MCP transport layer, and
amend I3 to say so explicitly:

- Request body ≤ 4096 bytes and response buffer ≤ `RESP_MAX` (16 KB) are allocated per request and
  freed before the response completes.
- Every allocation is checked; failure is a clean `500` / JSON-RPC `-32603`, never a panic and never a
  partial response.
- No allocation is unbounded, and nothing allocates per model row or inside the JSON parser/writer.
- The bound is a compile-time constant in one place (`httpd.c`), documented with its memory cost.

## Rejected alternatives

- **One static response buffer.** Races between concurrent HTTP workers; corrupts replies under load.
- **One static buffer per worker.** Reserves `workers × 16 KB` permanently — more DRAM than the
  transient design and it must fit at link time.
- **Keep `RESP_MAX` at 8 KB.** Cannot hold the self-describing tool listing; would force truncation or
  a second, non-static path just for `tools/list`.
- **Stream `tools/list` from flash.** Viable, but adds chunked-response handling and a second write
  path for one static document; the transient allocation is simpler and already bounded.
- **Remove tool descriptions/schemas to fit 8 KB.** Defeats the purpose: an agent cannot discover the
  screen document or option shapes without them.

## Consequences

- I3 now distinguishes the **model/protocol parse path** (no allocation, in place) from the
  **transport buffers** (bounded transient allocation, documented).
- Heap fragmentation is a real, monitored risk: `free_block` can be smaller than `heap`, so a 16 KB
  allocation can fail on an otherwise healthy device. `device_status` and the serial heartbeat expose
  both numbers; allocation failure is reported, not hidden.
- If the listing grows again, raise `RESP_MAX` deliberately and record the new cost here — never
  truncate.
- Tests/audit check the bound and the free-on-every-path behaviour; a leak in the transport path is a
  defect, not a tuning issue.
