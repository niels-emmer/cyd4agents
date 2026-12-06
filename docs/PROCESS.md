# Process

The standing rules for **every work session** in this repository: implementation, CI recovery, review
follow-up, a documentation change, or a hardware bring-up. A session is not finished when the code
works; it is finished when the documentation is true and the audit below has been recorded.

This file is itself subject to the rules in it.

## Documentation split

- **`README.md` is the human manual** — build, flash, provision, operate, troubleshoot. A newcomer
  must be able to go from clone to working device with it alone.
- **`AGENTS.md` and `docs/` are the agent contract and governance** — architecture, invariants, wire
  contract, decisions, threat model, and this process.

A fact needed to *operate* the device belongs in the README. A fact needed to *change* it correctly
belongs in `AGENTS.md` or `docs/`.

## Gate 1 — documentation lands in the same commit

Every behaviour change updates the docs it invalidates **in the same commit**. A doc that contradicts
the code is a defect, not a follow-up ticket.

| If the change… | Update |
|---|---|
| is visible to an operator (build, flash, provision, URL, config) | `README.md` |
| changes a contract, trap, convention or safety rule | `AGENTS.md` |
| changes a route, tool, row field, limit or error shape | [`MCP-API.md`](MCP-API.md) |
| changes a rule that must always hold | [`INVARIANTS.md`](INVARIANTS.md) |
| makes a choice with a rejected alternative | a new [`decisions/D<n>-…md`](decisions/) plus [`DECISIONS.md`](DECISIONS.md) |
| moves a milestone or its acceptance check | [`PLAN.md`](PLAN.md) |
| adds a symptom, cause or fix worth remembering | [`DEBUGGING.md`](DEBUGGING.md) |
| changes a pinned dependency or license | [`THIRD_PARTY.md`](THIRD_PARTY.md) |
| moves a trust boundary or an asset | [`threat-models/device.md`](threat-models/device.md) and [`SECURITY.md`](../SECURITY.md) |

Docs-only sessions still run the last two rows where relevant, re-check links and anchors, and remove
claims that are no longer true. Planned behaviour is marked `planned (Mx)`; it is never written as if
it works.

## Gate 2 — security and code audit

Run this before the final report or PR. Each row is concrete; a row that does not apply is marked
**N/A with a reason**, not skipped silently.

| # | Check | Pass condition | How to verify |
|---|---|---|---|
| 1 | **No secrets** | No credential, token, key, SSID or password in the diff, docs, logs or fixtures. Placeholders only: `<ssid>`, `<ha-token>`, `<device-token>`. | `npm run check:secrets` (planned) or `git diff` plus a targeted grep |
| 2 | **Bearer gate** | Every route except `GET /health` passes the one gate; `GET /mcp` is `405`. | Route-table review or the test that enumerates routes and asserts `401` without a token |
| 3 | **Secrets only in NVS** | HA long-lived token and device API token are read from NVS at use time; never in the repo, a screen document, an event, a log line or a prompt. | Grep the diff; review every log statement that touches config |
| 4 | **Bounded JSON** | Request body ≤ 4 KB, screen ≤ 3 KB, in-place parse, no `malloc` in the model or protocol path; malformed input is rejected whole. | `npm run fw:test`; code review of the parser |
| 5 | **No full framebuffer** | Partial draw buffers only, ≤ 15 KB; no 320×240×2 allocation. | Code review; build-time assert where available |
| 6 | **Async asks** | `ask` and `wait_for_answer` use `httpd_req_async_handler_begin()` and a semaphore; the HTTP worker is never stalled. | Code review; concurrent `ask` + `device_status` check at M4 |
| 7 | **Per-entity HA** | Polls use `GET /api/states/<entity>` only, ≤ 8 entities, 5 s, staggered; never the full dump. | `net/ha.c` review; request-line test |
| 8 | **Tests and simulator** | `npm run fw:test` green; `npm run sim:check` green for UI changes. | The commands, or an explicit N/A for a docs-only session |
| 9 | **Docs integrity** | `npm run check:docs` green: links, anchors, decision index, README script coverage. | The command, or the link/anchor check used before M0 |
| 10 | **Threat model current** | New route, asset, credential or trust boundary is reflected in the threat model. | Diff review against [`threat-models/device.md`](threat-models/device.md) |

### Static checks are always in scope

A docs-only session does not get to skip rows 1, 2, 3 and 9. Rows 4–8 are runtime checks and may be
N/A with a reason such as “no firmware in this commit”; row 10 is in scope whenever wording,
routes or secrets change.

## Recording the outcome

Paste this block into the session report and the PR body (or the review summary for a review-only
session). A failed row blocks “done”.

```text
Docs: updated <files> | no behaviour change
Audit:
- secrets: pass
- bearer gate: pass | n/a (<reason>)
- tokens in NVS only: pass
- bounded JSON: pass | n/a (<reason>)
- no full framebuffer: pass | n/a (<reason>)
- async asks: pass | n/a (<reason>)
- HA per-entity: pass | n/a (<reason>)
- tests/simulator: <commands and result> | n/a (<reason>)
- docs links/index: pass
- threat model current: pass | n/a (<reason>)
```

The audit is evidence, not ceremony: “checked” without the command, file or reasoning is not a pass.

## Two rules that outrank convenience

1. **A doc that contradicts the code is a defect.** Fix it in the same commit or do not claim done.
2. **A route registered outside the bearer gate is a security defect.** There is no “temporary” open
   endpoint, and `GET /health` is the only public one.

## Related

- [`INVARIANTS.md`](INVARIANTS.md) — the rules the audit is checking against.
- [`PLAN.md`](PLAN.md) — when each runtime check becomes available.
- [`../CONTRIBUTING.md`](../CONTRIBUTING.md) — the contribution workflow this process closes.
- [`../SECURITY.md`](../SECURITY.md) — reporting and accepted risks.
</content>
