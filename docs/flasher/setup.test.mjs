// Pure-helper tests for the browser flasher. Run with:
//   node --test docs/flasher/setup.test.mjs
// These do not open a serial port; they cover token generation/validation and the firmware log
// parsing the page depends on.

import test from "node:test";
import assert from "node:assert/strict";

import {
  buildSnippets,
  generateDeviceToken,
  isValidDeviceToken,
  parseGeneratedToken,
  parseJoined,
  parseProvisionAck,
} from "./setup.js";

test("generateDeviceToken returns 32 lowercase hex characters and is random", () => {
  const first = generateDeviceToken();
  const second = generateDeviceToken();
  assert.match(first, /^[0-9a-f]{32}$/);
  assert.match(second, /^[0-9a-f]{32}$/);
  assert.notEqual(first, second);
});

test("generateDeviceToken honours a byte length", () => {
  assert.equal(generateDeviceToken(8).length, 16);
  assert.equal(generateDeviceToken(32).length, 64);
});

test("isValidDeviceToken accepts 16–64 hex and rejects everything else", () => {
  assert.equal(isValidDeviceToken("a".repeat(16)), true);
  assert.equal(isValidDeviceToken("A".repeat(64)), true);
  assert.equal(isValidDeviceToken("a".repeat(15)), false);
  assert.equal(isValidDeviceToken("a".repeat(65)), false);
  assert.equal(isValidDeviceToken("z".repeat(32)), false);
  assert.equal(isValidDeviceToken(""), false);
});

test("parseProvisionAck reads the firmware acknowledgement", () => {
  const line = "I (8123) provision: provisioned wifi=1 ha=0 token=1";
  assert.deepEqual(parseProvisionAck(line), { wifi: true, ha: false, token: true });
  assert.equal(parseProvisionAck("wifi credentials stored"), null);
});

test("parseJoined reads an SSID with spaces and the IPv4 address", () => {
  const line = 'I (9123) wifi: joined "My Home Net" ip=192.168.1.42 http://192.168.1.42/mcp';
  assert.deepEqual(parseJoined(line), { ssid: "My Home Net", ip: "192.168.1.42" });
  assert.equal(parseJoined("disconnect reason=15"), null);
});

test("parseGeneratedToken reads the first-boot token line only", () => {
  const token = generateDeviceToken();
  assert.equal(parseGeneratedToken(`W (450) provision: generated api token: ${token}`), token);
  assert.equal(parseGeneratedToken("I (450) provision: api token loaded"), null);
});

test("buildSnippets embeds the MCP URL and token in both forms", () => {
  const token = generateDeviceToken();
  const snippets = buildSnippets("10.0.0.7", token);
  assert.equal(snippets.url, "http://10.0.0.7/mcp");
  assert.match(snippets.cmd, /^claude mcp add --transport http cyd4agents http:\/\/10\.0\.0\.7\/mcp/);
  assert.ok(snippets.cmd.includes(`Bearer ${token}`));
  const config = JSON.parse(snippets.json);
  assert.equal(config.mcpServers.cyd4agents.url, "http://10.0.0.7/mcp");
  assert.equal(config.mcpServers.cyd4agents.headers.Authorization, `Bearer ${token}`);
});

test("buildSnippets uses a placeholder when no token is known", () => {
  const snippets = buildSnippets("10.0.0.7", null);
  assert.ok(snippets.cmd.includes("Bearer <device-token>"));
  assert.ok(snippets.json.includes("<device-token>"));
});
