/**
 * Shared plumbing for the simulator's Node helpers: build the C binary, render a fixture to a PNG
 * buffer. Kept separate from the CLIs so `check.mjs` can import it without running `render.mjs`'s
 * argument handling.
 */
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { encodePng, rgb565ToRgb } from "./png.mjs";

export const SIM = dirname(fileURLToPath(import.meta.url));
export const ROOT = resolve(SIM, "..");
export const BUILD = join(SIM, "build");
export const WIDTH = 320;
export const HEIGHT = 240;

export function buildSimulator() {
  execFileSync("sh", [join(SIM, "build.sh")], { cwd: ROOT, stdio: "inherit" });
}

export function renderFixture(fixturePath) {
  const dir = mkdtempSync(join(tmpdir(), "cyd4agents-sim-"));
  const raw = join(dir, "frame.rgb565");
  execFileSync(join(BUILD, "cyd-sim"), [fixturePath, raw], { cwd: ROOT, stdio: "inherit" });
  const bytes = readFileSync(raw);
  if (bytes.length !== WIDTH * HEIGHT * 2) {
    throw new Error(`simulator wrote ${bytes.length} bytes, expected ${WIDTH * HEIGHT * 2}`);
  }
  return encodePng(rgb565ToRgb(bytes, WIDTH, HEIGHT), WIDTH, HEIGHT);
}
