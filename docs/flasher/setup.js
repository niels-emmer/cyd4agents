// Browser provisioning: writes one `CYDPROV <json>` line over Web Serial, waits for the firmware's
// acknowledgement (`provisioned wifi=<0|1> ha=<0|1> token=<0|1>`), then keeps reading through the
// board's restart to catch `joined "<ssid>" ip=<ip>` and a first-boot `generated api token: <hex>`.
// The page then shows a connection card with the MCP URL, token, copyable snippets and a QR code.
// Nothing is uploaded — the values travel down the USB cable. The token is never logged or stored.
//
// The limits below mirror firmware/main/include/provision_json.h, which is host-tested in
// tests/test_provision.c; change them together. Field values are never logged, never put in a URL and
// never written to storage.

const LIMITS = { ssid: 32, password: 64, ha_url: 96, ha_token: 512, device_min: 16, device_max: 64 };
const BAUD = 115200;
const ACK = "provisioned wifi=";
// Opening the port resets the board (CH340 DTR), so the first write waits for it to boot.
const BOOT_SETTLE_MS = 2500;
// Every attempt is idempotent: the same values through the same store. Resending is what makes a
// lossy CH340 link trustworthy, and a retry that lands after the restart is simply ignored.
const RESEND_MS = 1500;
const GIVE_UP_MS = 45000;
// After the ack the board restarts and joins WiFi. Keep the port open long enough to read the IP.
const JOIN_WAIT_MS = 20000;

const $ = (id) => document.getElementById(id);
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const FIELDS = [
  { input: "setup-ssid", hint: "setup-ssid-hint" },
  { input: "setup-password", hint: "setup-password-hint" },
  { input: "setup-ha-url", hint: "setup-ha-url-hint" },
  { input: "setup-ha-token", hint: "setup-ha-token-hint" },
  { input: "setup-device-token", hint: "setup-device-token-hint" },
];

let status = null;

// ---------------------------------------------------------------- pure helpers

/** A 32-hex (16-byte) device token from the platform CSPRNG. */
export function generateDeviceToken(byteLength = 16) {
  if (!globalThis.crypto?.getRandomValues) {
    throw new Error("secure random numbers are unavailable");
  }
  const bytes = new Uint8Array(byteLength);
  globalThis.crypto.getRandomValues(bytes);
  let token = "";
  for (const byte of bytes) token += byte.toString(16).padStart(2, "0");
  return token;
}

/** The firmware accepts 16–64 hex characters, or no token at all. */
export function isValidDeviceToken(value) {
  return new RegExp(`^[0-9a-fA-F]{${LIMITS.device_min},${LIMITS.device_max}}$`).test(value);
}

/** `… provisioned wifi=1 ha=0 token=1` → { wifi, ha, token } or null. */
export function parseProvisionAck(text) {
  const match = text.match(/provisioned wifi=(\d) ha=(\d) token=(\d)/);
  return match
    ? { wifi: match[1] === "1", ha: match[2] === "1", token: match[3] === "1" }
    : null;
}

/** `I (1234) wifi: joined "My Net" ip=192.168.1.42 http://…` → { ssid, ip } or null. */
export function parseJoined(text) {
  const match = text.match(/joined "([^"]*)" ip=(\d{1,3}(?:\.\d{1,3}){3})/);
  return match ? { ssid: match[1], ip: match[2] } : null;
}

/** First-boot `generated api token: <hex>` line, or null. */
export function parseGeneratedToken(text) {
  const match = text.match(/generated api token: ([0-9a-fA-F]{16,64})/);
  return match ? match[1] : null;
}

/** Claude Code and mcpServers snippets for one board. The token is only interpolated, never logged. */
export function buildSnippets(ip, token) {
  const url = `http://${ip}/mcp`;
  const auth = token ? `Bearer ${token}` : "Bearer <device-token>";
  const cmd = `claude mcp add --transport http cyd4agents ${url} --header "Authorization: ${auth}"`;
  const json = JSON.stringify(
    {
      mcpServers: {
        cyd4agents: { type: "http", url, headers: { Authorization: auth } },
      },
    },
    null,
    2,
  );
  return { url, cmd, json };
}

// ---------------------------------------------------------------- form helpers

function setStatus(text, kind) {
  if (!status) return;
  status.textContent = text;
  status.className = `setup-status${kind ? ` ${kind}` : ""}`;
}

function fieldError(inputId, hintId, message) {
  const input = $(inputId);
  const hint = $(hintId);
  if (message) {
    input.setAttribute("aria-invalid", "true");
    hint.dataset.original ??= hint.innerHTML;
    hint.textContent = message;
    hint.classList.add("err");
  } else {
    input.removeAttribute("aria-invalid");
    if (hint.dataset.original) hint.innerHTML = hint.dataset.original;
    hint.classList.remove("err");
  }
}

function clearErrors() {
  for (const { input, hint } of FIELDS) fieldError(input, hint, null);
}

// Returns { payload } or { errors }.
function collect() {
  const ssid = $("setup-ssid").value;
  const password = $("setup-password").value;
  const url = $("setup-ha-url").value.trim();
  const haToken = $("setup-ha-token").value.trim();
  const deviceToken = $("setup-device-token").value.trim();

  const errors = [];
  const fail = (input, hint, message) => errors.push({ input, hint, message });

  if (ssid.length > LIMITS.ssid) {
    fail("setup-ssid", "setup-ssid-hint", `An SSID is at most ${LIMITS.ssid} characters.`);
  }
  if (password.length > LIMITS.password) {
    fail("setup-password", "setup-password-hint", `A passphrase is at most ${LIMITS.password} characters.`);
  }
  if (ssid.length === 0 && password.length > 0) {
    fail("setup-ssid", "setup-ssid-hint", "Add the network name for this password.");
  }
  if (url.length > 0) {
    if (url.startsWith("https://")) {
      fail("setup-ha-url", "setup-ha-url-hint", "Use plain http:// — the board has no TLS client.");
    } else if (!url.startsWith("http://")) {
      fail("setup-ha-url", "setup-ha-url-hint", "The URL must start with http://.");
    } else if (url.length > LIMITS.ha_url) {
      fail("setup-ha-url", "setup-ha-url-hint", `The URL is at most ${LIMITS.ha_url} characters.`);
    } else if (/[\s"\\]/.test(url)) {
      fail("setup-ha-url", "setup-ha-url-hint", "No spaces, quotes or backslashes in the URL.");
    }
  }
  if (haToken.length > LIMITS.ha_token) {
    fail("setup-ha-token", "setup-ha-token-hint", `A token is at most ${LIMITS.ha_token} characters.`);
  }
  if (deviceToken.length > 0 && !isValidDeviceToken(deviceToken)) {
    fail(
      "setup-device-token",
      "setup-device-token-hint",
      "Use 16–64 hex characters, or clear the field to let the board generate one.",
    );
  }
  if (errors.length > 0) return { errors };

  const payload = {};
  if (ssid.length > 0) {
    payload.ssid = ssid;
    // An empty passphrase is legal (open network), but the board stores the pair together.
    payload.password = password;
  }
  if (url.length > 0) payload.ha_url = url;
  if (haToken.length > 0) payload.ha_token = haToken;
  if (deviceToken.length > 0) payload.device_token = deviceToken;

  if (Object.keys(payload).length === 0) {
    return {
      errors: [
        { input: "setup-ssid", hint: "setup-ssid-hint", message: "Fill in at least one field." },
      ],
    };
  }
  return { payload };
}

// ---------------------------------------------------------------- connection card

function copyText(text, button) {
  const done = () => {
    const label = button.textContent;
    button.textContent = "Copied";
    setTimeout(() => { button.textContent = label; }, 1400);
  };
  const fallback = () => {
    const area = document.createElement("textarea");
    area.value = text;
    area.setAttribute("readonly", "");
    area.style.position = "fixed";
    area.style.top = "-1000px";
    area.style.opacity = "0";
    document.body.appendChild(area);
    area.select();
    try { document.execCommand("copy"); } finally { area.remove(); }
    done();
  };
  if (navigator.clipboard?.writeText) {
    navigator.clipboard.writeText(text).then(done, fallback);
  } else {
    fallback();
  }
}

function renderQr(element, text) {
  const factory = globalThis.qrcode;
  if (typeof factory !== "function") {
    element.textContent = "QR code unavailable";
    return;
  }
  try {
    const qr = factory(0, "M");
    qr.addData(text);
    qr.make();
    element.innerHTML = qr.createSvgTag({
      cellSize: 8,
      margin: 4,
      scalable: true,
      alt: { text: `QR code for ${text}` },
    });
  } catch {
    element.textContent = "QR code unavailable";
  }
}

function setCopyEnabled(button, enabled) {
  if (button) button.disabled = !enabled;
}

/**
 * Reveal the connection card. `ip` and `token` may be null when the board did not print them;
 * the card degrades to what is known instead of inventing values.
 */
function showConnection({ ip = null, token = null, demo = false }) {
  const section = $("connection");
  if (!section) return;

  const badge = $("conn-badge");
  const title = $("connection-title");
  const lede = $("conn-lede");
  const ipEl = $("conn-ip");
  const mcpEl = $("conn-mcp");
  const tokenEl = $("conn-token");
  const tokenCopy = document.querySelector('[data-copy="conn-token"]');
  const mcpCopy = document.querySelector('[data-copy="conn-mcp"]');
  const qrFigure = $("conn-qr-figure");
  const snippetsBox = $("conn-snippets");

  badge.classList.toggle("demo", demo);
  badge.textContent = demo ? "Demo preview" : ip ? "Connected" : "Saved";
  title.textContent = demo
    ? "This is what a finished setup looks like"
    : ip
      ? "Your board is on the network"
      : "Settings saved";
  lede.textContent = demo
    ? "Sample values only — no serial port was opened. Add ?demo=1 to any copy of this page to preview it."
    : "Point your agent at the MCP endpoint below. The token appears only in this card — it is never written to the console or to browser storage.";

  ipEl.textContent = ip || "Not seen on serial";
  ipEl.classList.toggle("unknown", !ip);
  mcpEl.textContent = ip ? `http://${ip}/mcp` : "—";
  mcpEl.classList.toggle("unknown", !ip);

  if (token) {
    tokenEl.textContent = token;
    tokenEl.classList.remove("unknown");
  } else {
    tokenEl.textContent = "Set earlier — not printed again";
    tokenEl.classList.add("unknown");
  }
  setCopyEnabled(tokenCopy, Boolean(token));
  setCopyEnabled(mcpCopy, Boolean(ip));

  if (ip) {
    renderQr($("conn-qr"), `http://${ip}/mcp`);
    qrFigure.hidden = false;
    const snippets = buildSnippets(ip, token);
    $("conn-cmd").textContent = snippets.cmd;
    $("conn-json").textContent = snippets.json;
    snippetsBox.hidden = false;
  } else {
    $("conn-qr").textContent = "";
    qrFigure.hidden = true;
    snippetsBox.hidden = true;
  }

  section.hidden = false;
  if (demo) {
    const reduce = window.matchMedia?.("(prefers-reduced-motion: reduce)").matches;
    section.scrollIntoView({ behavior: reduce ? "auto" : "smooth", block: "start" });
  }
}

// ---------------------------------------------------------------- step flow

/**
 * Highlight Step 2 and bring it into view when it is not already fully visible. Both steps sit side
 * by side on a desktop, so nothing scrolls there; on a phone it moves the form under the reader's eyes.
 */
function revealSetup({ focus = false } = {}) {
  const card = $("setup");
  if (!card) return;
  card.classList.add("is-active");
  const box = card.getBoundingClientRect();
  const header = document.querySelector(".site-header")?.getBoundingClientRect().height ?? 0;
  if (box.top < header || box.bottom > window.innerHeight) {
    const reduce = window.matchMedia?.("(prefers-reduced-motion: reduce)").matches;
    card.scrollIntoView({ behavior: reduce ? "auto" : "smooth", block: "start" });
  }
  if (focus) $("setup-ssid")?.focus({ preventScroll: true });
}

/** The installer reported a finished write: flip the step states and continue to Step 2. */
function markFlashed() {
  const installState = $("install-state");
  if (installState) {
    installState.textContent = "Flashed";
    installState.classList.add("is-done");
  }
  const setupState = $("setup-step-state");
  if (setupState) {
    setupState.textContent = "Next";
    setupState.classList.add("is-done");
  }
  $("rail-install")?.classList.remove("current");
  $("rail-setup")?.classList.add("current");
  setStatus("Firmware flashed. Add your network here — the board needs it to come online.", "ok");
  revealSetup({ focus: true });
}

// ---------------------------------------------------------------- serial provisioning

async function provision(payload) {
  const port = await navigator.serial.requestPort();
  await port.open({ baudRate: BAUD, bufferSize: 4096 });

  let reader;
  let writer;
  let seen = "";
  let ackSeen = false;
  let joined = null;
  let generatedToken = null;
  let resolveAck;
  let resolveJoined;
  const ackPromise = new Promise((resolve) => { resolveAck = resolve; });
  const joinedPromise = new Promise((resolve) => { resolveJoined = resolve; });

  try {
    // Measured on this board (CH340): with DTR and RTS asserted the RX path goes mute, so release
    // both. Not every Chromium build exposes setSignals, and failing here is not fatal.
    try {
      if (typeof port.setSignals === "function") {
        await port.setSignals({ dataTerminalReady: false, requestToSend: false });
      }
    } catch {
      /* leave the lines as the driver opened them */
    }

    // Start reading immediately: a board with no stored token prints `generated api token: <hex>`
    // during boot, before the provisioning line is written.
    const decoder = new TextDecoder();
    reader = port.readable.getReader();
    const readLoop = (async () => {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) return;
        seen = (seen + decoder.decode(value, { stream: true })).slice(-16384);
        // Capture the first-boot token immediately; later boot/join lines must not push it out.
        if (!generatedToken) generatedToken = parseGeneratedToken(seen);
        if (!ackSeen && parseProvisionAck(seen)) {
          ackSeen = true;
          resolveAck();
        }
        const found = parseJoined(seen);
        if (ackSeen && found) {
          joined = found;
          resolveJoined();
          return;
        }
      }
    })().catch(() => {}).finally(() => { resolveJoined(); });

    setStatus("Waiting for the board to boot…", "busy");
    await delay(BOOT_SETTLE_MS);

    writer = port.writable.getWriter();
    const line = `CYDPROV ${JSON.stringify(payload)}\r\n`;
    const encoder = new TextEncoder();
    setStatus("Writing settings… keep the board connected.", "busy");

    const deadline = Date.now() + GIVE_UP_MS;
    while (!ackSeen && Date.now() < deadline) {
      try {
        await writer.write(encoder.encode(line));
      } catch (error) {
        // The board may have acknowledged and restarted before this write finished.
        if (ackSeen) break;
        throw error;
      }
      await Promise.race([ackPromise, delay(RESEND_MS)]);
    }

    if (!ackSeen) return null;

    // The board restarts on its own after the ack; stay on the port long enough to read the join.
    setStatus("Settings saved — waiting for the board to rejoin WiFi…", "busy");
    await Promise.race([joinedPromise, delay(JOIN_WAIT_MS)]);

    return {
      ack: parseProvisionAck(seen),
      joined,
      generatedToken,
    };
  } finally {
    try { await writer?.close(); } catch { /* the board may already be restarting */ }
    try { await reader?.cancel(); } catch { /* released with the stream */ }
    try { reader?.releaseLock(); } catch { /* already released */ }
    try { await port.close(); } catch { /* already gone: the device restarted */ }
  }
}

// ---------------------------------------------------------------- page init

function initPage() {
  status = $("setup-status");
  const form = $("setup-form");
  const submit = $("setup-submit");
  const tokenInput = $("setup-device-token");

  // A per-load 32-hex token is the default. It is only a form value until the user provisions.
  try {
    tokenInput.value = generateDeviceToken();
  } catch {
    /* leave it empty; the board can generate one */
  }

  $("setup-token-regen").addEventListener("click", () => {
    try {
      tokenInput.value = generateDeviceToken();
    } catch {
      setStatus("This browser cannot generate a secure token. Type 16–64 hex characters instead.", "err");
      return;
    }
    fieldError("setup-device-token", "setup-device-token-hint", null);
    tokenInput.focus();
    setStatus("New 32-hex device token generated. It is written when you provision.", "");
  });

  tokenInput.addEventListener("input", () => {
    if (tokenInput.value.trim().length === 0) {
      fieldError("setup-device-token", "setup-device-token-hint", null);
    }
  });

  for (const button of document.querySelectorAll("[data-copy]")) {
    button.addEventListener("click", () => {
      const source = $(button.dataset.copy);
      if (!source || button.disabled) return;
      copyText(source.textContent, button);
    });
  }

  // Step 2 is the labelled continuation of the install card: the button below Step 1 jumps to the
  // form and puts the cursor in the first field.
  $("next-step")?.addEventListener("click", (event) => {
    event.preventDefault();
    try {
      history.replaceState(null, "", "#setup");
    } catch {
      /* file:// or a locked-down embed: the scroll and focus below still work */
    }
    revealSetup({ focus: true });
  });

  // esp-web-tools runs the installer in a modal it appends to <body> and dispatches a bubbling
  // `closed` event when that dialog goes away. It exposes no public finish event, so read its
  // install state defensively; if that ever changes, the Next button remains the path to Step 2.
  document.addEventListener("closed", (event) => {
    try {
      if (event.target?._installState?.state === "finished") markFlashed();
    } catch {
      /* unknown installer internals: leave the flow to the Next button */
    }
  });

  if (new URLSearchParams(window.location.search).get("demo") === "1") {
    // A token assembled at runtime so the repository never carries a 32-hex literal.
    const demoToken = ["01234567", "89abcdef", "01234567", "89abcdef"].join("");
    showConnection({ ip: "192.168.1.42", token: demoToken, demo: true });
    setStatus("Demo preview: sample values, no serial port opened.", "");
  }

  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    clearErrors();

    if (!("serial" in navigator)) {
      setStatus("This browser cannot talk to serial devices. Use desktop Chrome or Edge.", "err");
      return;
    }
    if (!window.isSecureContext) {
      setStatus("Provisioning needs a secure context: open this page over HTTPS or localhost.", "err");
      return;
    }

    const { payload, errors } = collect();
    if (errors) {
      for (const error of errors) fieldError(error.input, error.hint, error.message);
      setStatus(errors[0].message, "err");
      $(errors[0].input).focus();
      return;
    }

    const label = submit.textContent;
    submit.disabled = true;
    submit.textContent = "Provisioning…";
    try {
      const result = await provision(payload);
      if (!result) {
        setStatus(
          "No acknowledgement from the board. Check that nothing else holds the serial port, then try again.",
          "err",
        );
        return;
      }

      const written = result.ack ?? { wifi: false, ha: false, token: false };
      const parts = [
        written.wifi ? "WiFi saved" : "WiFi unchanged",
        written.ha ? "Home Assistant saved" : "Home Assistant unchanged",
        written.token ? "device token saved" : "device token unchanged",
      ];

      // Prefer the token we actually wrote; otherwise fall back to a first-boot generated one.
      const sentToken = payload.device_token || null;
      const token = written.token && sentToken ? sentToken : result.generatedToken || null;

      if (result.joined) {
        setStatus(`Done: ${parts.join(" · ")}. The board is at ${result.joined.ip}.`, "ok");
      } else {
        setStatus(
          `Done: ${parts.join(" · ")}. No IP address appeared on the serial console within ${
            JOIN_WAIT_MS / 1000
          } seconds.`,
          "ok",
        );
      }
      showConnection({ ip: result.joined?.ip ?? null, token, demo: false });
    } catch (error) {
      if (error?.name === "NotFoundError") {
        setStatus("No port selected.", "err");
      } else if (error?.name === "InvalidStateError" || error?.name === "NetworkError") {
        setStatus("Lost the serial port. Unplug and replug the board, then try again.", "err");
      } else {
        setStatus(`Could not provision: ${error?.message ?? error}.`, "err");
      }
    } finally {
      submit.disabled = false;
      submit.textContent = label;
    }
  });
}

// Importing this module from a Node test must not touch the DOM.
if (typeof document !== "undefined") {
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", initPage);
  } else {
    initPage();
  }
}
