# Contributing

Read [`AGENTS.md`](AGENTS.md) first — it is the contract, and it applies to humans too. The rules in
[`docs/INVARIANTS.md`](docs/INVARIANTS.md) are numbered so a reviewer can check them without reading
the whole system; a change that breaks one is rejected regardless of tests. The session ritual and
the audit checklist are in [`docs/PROCESS.md`](docs/PROCESS.md). Participation is covered by
[`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md); security issues go to [`SECURITY.md`](SECURITY.md), never
a public issue.

## Getting set up

[`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) covers the toolchain: Docker for the ESP-IDF build,
`esptool.py` on the host for flashing, Node only to run the `npm run` aliases, `clang` for host tests,
and `python3` for the docs check. The simulator (`npm run sim` / `npm run sim:check`) renders the
firmware's own UI against LVGL on the host, so a visual change can be checked without a board.

## Working agreement

- Small changes on a branch. The default branch is protected once CI exists.
- Commit messages: imperative subject, body explaining **why**. AI-authored commits carry `[ai]` in
  the body.
- **A decision gets a file.** New decisions are `docs/decisions/D<n>-<slug>.md` plus a row in
  [`docs/DECISIONS.md`](docs/DECISIONS.md). Never rewrite an accepted entry — supersede it and mark
  the old one `superseded by D<n>`.
- **Docs land with the behaviour.** A doc that contradicts the code is a defect. Protocol changes
  touch [`docs/MCP-API.md`](docs/MCP-API.md), the firmware and the tests in one commit.
- **Do not invent implemented behaviour.** If a piece is planned, say "planned (Mx)". The repo is
  allowed to be honest about what does not exist.

## Ending a session

Every work session — implementation, CI recovery, review follow-up, docs — closes with both gates in
[`docs/PROCESS.md`](docs/PROCESS.md):

1. **Docs in the same commit** as the behaviour they describe. A doc that contradicts the code is a
   defect.
2. **The security and code audit**, with its ten concrete checks, recorded in the session report or PR
   body. A failed row blocks “done”; an inapplicable row is marked N/A with a reason.

This applies to documentation-only and review-only sessions too: the static checks (secrets, bearer
gate, docs integrity) are always in scope.

## Verification before requesting review

The gate is:

```sh
npm run fw:test        # pure-module host tests (clang, no board)
npm run sim:check      # host render + pixel diff (the CI visual gate)
npm run check:secrets
npm run check:docs     # local Markdown links, heading anchors and the decision index
npm run check:readme   # README structure, links and script coverage
npm run fw:build       # the image must build in the pinned container (Docker/network)
```

A UI change additionally must be confirmed on the panel by a human (the README screenshots are
simulator-rendered). Any reference
change in `sim/reference/*.png` must be deliberate — attach the updated references or a
`/debug/screen.ppm` render and describe the panel result, rather than letting a diff pass unnoticed.
A server change needs a real request against a board or a scripted JSON-RPC fixture. "It compiles"
is not verification.

## Adding a dependency

Justify it in the PR: what the standard library or an existing dependency cannot do, the license
(OSI-approved; no AGPL), maintenance status, and the exact pinned version. Record it in
[`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md). Remember that the product itself has **no Node runtime
dependency** — adding one to `dependencies` is an architecture change, not a convenience.

## Hardware

If your change touches display, touch, WiFi or HA, read [`docs/DEBUGGING.md`](docs/DEBUGGING.md)
before you start. Several of its entries are hardware facts that cost an evening to rediscover, and
the panel's MADCTL is inert — a register sweep is not a fix (D10).
</content>
