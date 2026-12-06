# D07 — Plain HTTP + bearer token, no TLS

**Date:** 2026-12-06 · **Status:** accepted

## Context

The device serves an HTTP API that can change what is displayed and control Home Assistant. It has
no PSRAM, ~35 KB free heap and a ~24 KB largest free block. A TLS server handshake needs roughly
40 KB of heap and a certificate store; the prior project already measured that TLS does not fit on
this board.

The alternative is to expose nothing, or to accept plaintext on the LAN.

## Decision

- Serve **plain HTTP on port 80**.
- Require `Authorization: Bearer <device-token>` on **every route except `GET /health`**.
- Keep the device token and the HA token in NVS only.
- Treat the LAN as trusted and the device as LAN-only; no internet exposure, no port forwarding, no
  tunnel.

## Why

- **TLS does not fit.** The handshake alone is larger than the free block; a certificate and a TLS
  server would leave no room for the screen, the ring or the HA buffers.
- **The impact is bounded.** Without the HA token, an attacker on the LAN can change the display and
  read screen/event data. The HA token is the real capability, and it is only useful if it is also
  stolen (sniffed from the same plaintext traffic or taken from HA).
- **The token gate is simple and total.** One check in front of every route; a new route outside it
  is a defect (I8). There is no half-authenticated path.
- **A home LAN is the deployment target.** The device sits on the same network as the agent and HA;
  it is not a public service.

## Rejected alternatives

- **TLS on the device.** Does not fit; attempting it would trade the product's core features for a
  handshake. Revisit only on a PSRAM (ESP32-S3) board.
- **Token in the URL (`?token=`).** Leaks into logs, history, referrers and agent transcripts.
- **No authentication at all.** The LAN is not trustworthy enough to let any device toggle lights or
  rewrite the panel, and the token costs almost nothing.
- **mTLS / client certificates.** More handshake and storage, for the same board that cannot do TLS.
- **A reverse proxy on a host.** Reintroduces the host dependency (D01), which is the thing this
  project exists to remove.

## Consequences

- **The token and all screen/event data are visible to a passive LAN sniffer.** Accepted, and written
  into [`SECURITY.md`](../../SECURITY.md) and the threat model.
- **Do not expose the device to the internet.** A tunnel or port-forward turns a LAN device into a
  public unauthenticated-by-TLS service; that is an operator error, not a supported mode.
- **Rotation is manual.** Re-provision `CYDTOKEN` and revoke the old HA token; there is no remote
  rotation endpoint.
- A future PSRAM board can revisit TLS, but it is a new decision with a new resource budget, not a
  configuration flag.
</content>
