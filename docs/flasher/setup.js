// Browser provisioning: writes one `CYDPROV <json>` line over Web Serial and waits for the
// firmware's acknowledgement (`provisioned wifi=<0|1> ha=<0|1> token=<0|1>`), after which the board
// restarts. Nothing is uploaded — the values travel down the USB cable.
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

const $ = (id) => document.getElementById(id);
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const form = $("setup-form");
const submit = $("setup-submit");
const status = $("setup-status");

const FIELDS = [
  { input: "setup-ssid", hint: "setup-ssid-hint" },
  { input: "setup-password", hint: "setup-password-hint" },
  { input: "setup-ha-url", hint: "setup-ha-url-hint" },
  { input: "setup-ha-token", hint: "setup-ha-token-hint" },
  { input: "setup-device-token", hint: "setup-device-token-hint" },
];

function setStatus(text, kind) {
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
  if (
    deviceToken.length > 0 &&
    !new RegExp(`^[0-9a-fA-F]{${LIMITS.device_min},${LIMITS.device_max}}$`).test(deviceToken)
  ) {
    fail("setup-device-token", "setup-device-token-hint", "Use 16–64 hex characters, or leave it empty.");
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

async function provision(payload) {
  const port = await navigator.serial.requestPort();
  await port.open({ baudRate: BAUD, bufferSize: 4096 });

  let reader;
  let writer;
  let seen = "";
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

    setStatus("Waiting for the board to boot…", "busy");
    await delay(BOOT_SETTLE_MS);

    // Keep only the tail: the boot log is long and is not ours to hoard.
    const decoder = new TextDecoder();
    reader = port.readable.getReader();
    // Any failure here is reported through `seen`; an unawaited rejection must not reach the console.
    const ack = (async () => {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) return;
        seen = (seen + decoder.decode(value, { stream: true })).slice(-4096);
        if (seen.includes(ACK)) return;
      }
    })().catch(() => {});

    writer = port.writable.getWriter();
    const line = `CYDPROV ${JSON.stringify(payload)}\r\n`;
    const encoder = new TextEncoder();
    setStatus("Writing settings… keep the board connected.", "busy");

    const deadline = Date.now() + GIVE_UP_MS;
    while (!seen.includes(ACK) && Date.now() < deadline) {
      try {
        await writer.write(encoder.encode(line));
      } catch (error) {
        // The board may have acknowledged and restarted before this write finished.
        if (seen.includes(ACK)) break;
        throw error;
      }
      await Promise.race([ack, delay(RESEND_MS)]);
    }

    if (!seen.includes(ACK)) return null;
    return seen.slice(seen.indexOf(ACK)).split(/\r?\n/)[0];
  } finally {
    try { await writer?.close(); } catch { /* the board may already be restarting */ }
    try { await reader?.cancel(); } catch { /* released with the stream */ }
    try { reader?.releaseLock(); } catch { /* already released */ }
    try { await port.close(); } catch { /* already gone: the device restarted */ }
  }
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
    const answer = await provision(payload);
    if (answer) {
      const written = answer.match(/wifi=(\d) ha=(\d) token=(\d)/);
      const parts = written
        ? [
            written[1] === "1" ? "WiFi saved" : "WiFi unchanged",
            written[2] === "1" ? "Home Assistant saved" : "Home Assistant unchanged",
            written[3] === "1" ? "device token saved" : "device token unchanged",
          ]
        : ["settings saved"];
      setStatus(`Done: ${parts.join(" · ")}. The board is restarting and will join your network.`, "ok");
    } else {
      setStatus(
        "No acknowledgement from the board. Check that nothing else holds the serial port, then try again.",
        "err",
      );
    }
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
