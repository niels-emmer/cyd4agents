## What

<!-- What does this change, in one or two sentences? -->

## Why

<!-- The problem it solves and any linked issue: Fixes #123 -->

## How

<!-- The approach, the trade-offs, and any docs/INVARIANTS.md rule this touches. -->

## Checklist

- [ ] `npm run fw:test` passes (host tests of the pure modules and sim fixtures)
- [ ] `npm run sim:check` passes; any change under `sim/reference/*.png` is deliberate and explained
- [ ] `npm run check:docs` passes (local Markdown links, heading anchors, decision index)
- [ ] `npm run check:secrets` passes
- [ ] Docs are updated in the same commit as the behaviour they describe
- [ ] No secrets, tokens, private IPs, SSIDs or other instance data are added to tracked files
- [ ] A UI change was confirmed on the physical panel by a human, not only in the simulator
- [ ] A protocol, tool-shape or row-type change updates `docs/MCP-API.md`, the firmware and the tests together

## Notes

<!-- Hardware used, anything deferred, and anything a reviewer must know. -->
