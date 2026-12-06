/**
 * Render one fixture through the host simulator and write a PNG.
 *
 * The simulator emits raw RGB565 (the bytes a panel flush carries); this converts it with the same
 * `rgb565ToRgb`/`encodePng` path `sim:check` uses, so a visual difference is never two encoders
 * disagreeing.
 *
 * Usage: node sim/render.mjs <fixture.json> <out.png>
 */
import { writeFileSync } from "node:fs";
import { resolve } from "node:path";

import { ROOT, buildSimulator, renderFixture } from "./lib.mjs";

const [fixture, out] = process.argv.slice(2);
if (!fixture || !out) {
  console.error("usage: node sim/render.mjs <fixture.json> <out.png>");
  process.exit(2);
}

buildSimulator();
writeFileSync(out, renderFixture(resolve(ROOT, fixture)));
console.log(`${out} written`);
