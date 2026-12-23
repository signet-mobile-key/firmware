# MIRA YubiKey SSH Agent + OTA Design

Date: 2026-12-23
Status: Proposed for approval

## Intent

Turn MIRA (ESP32-S3, 4 MB flash, no PSRAM, already running Headscale/WireGuard/DERP, ACME and a tailnet-only HTTPS UI) into a tailnet-reachable SSH-agent signing endpoint for a USB-C YubiKey, and add tailnet-only firmware OTA. The user's laptop keeps using a normal local `SSH_AUTH_SOCK`; a small bridge forwards agent requests over the existing Headscale tailnet using the ACME TLS certificate. The YubiKey must be touched for every signature. Every operational state must be visible on the 240x240 circular display with distinct glyphs, colors and motion.

## Goals

- FIDO2/security-key SSH (`sk-ssh-ed25519@openssh.com`, resident/discoverable credentials) signing on a YubiKey plugged into MIRA's USB-C OTG port.
- Tailnet-only transport, TLS using the existing ACME certificate, no bearer tokens or mTLS in v1.
- Physical YubiKey touch required for each signing operation.
- Portable host-side bridge that exposes a local Unix `SSH_AUTH_SOCK` and relays agent requests to MIRA.
- OTA upload through the tailnet-only HTTPS portal, with dual OTA slots and rollback protection, preserving NVS config, certificates and cached peer state.
- Display states for all existing network states plus agent lifecycle, YubiKey absence, touch prompt, signature result, errors and OTA progress/result.

## Non-goals

- USB/IP passthrough or presenting the real YubiKey to the remote host.
- Arbitrary SSH-agent operations (adding/removing identities, forwarding private keys). Read-only keys and sign/list only.
- PIN entry in v1; touch-only YubiKey mode. PIN support can be added later if the target key requires PIN for credential management or assertion.
- Creating resident credentials over MIRA in v1. Keys are pre-provisioned as resident `ssh:` credentials (for example with `ssh-keygen -t ed25519-sk -O resident -O application=ssh:` on a laptop). MIRA enumerates and signs them.
- HTTP/cleartext OTA, concurrent OTA uploads + agent signing requests, or a separate raw TLS agent listener.

## Chosen Approaches

### Transport: HTTPS request/response on the existing portal (chosen)

There is no HTTPS-to-raw-TLS handoff. The existing tailnet-only HTTPS portal stays running on port 443 and serves a binary SSH-agent endpoint alongside the web UI and OTA. For each complete SSH-agent message read from the local Unix socket, the bridge sends a tailnet-protected `POST /api/agent/request` with `Content-Type: application/octet-stream` and the raw length-prefixed agent message as the body; MIRA returns the raw length-prefixed agent reply as the response body. Requests are serialized and bounded in size (small fixed/bounded buffers), and the portal remains available for status/UI/OTA when no agent request is active.

Trade-off: each SSH-agent request does a TLS handshake through the existing HTTPS server, and HTTPD/TLS memory stays resident. That is acceptable because signing latency is dominated by the physical YubiKey touch, the per-request messages are small, and no second TLS listener or handoff/portal-restart machinery is needed.

Rejected:
- Port-443 HTTPS-to-raw-TLS handoff: would free HTTPD memory but adds a second TLS server and portal stop/restart lifecycle; not required for function or security.
- WebSocket agent session: persistent, but requires enabling HTTPD WebSocket support and long-lived session handling/async dispatch in the single HTTPD task; unnecessary for the small synchronous agent request set.
- Separate agent port 8443: second simultaneous TLS listener does not fit the available heap reliably.

### OTA: portal upload + dual slots (chosen)

Add `POST /api/ota` to the existing tailnet-only HTTPS portal, adapted from `ml_config_httpd.c` (stream request body into `esp_ota_write` in 4 KiB chunks), with dual OTA partitions and bootloader rollback. One-time USB flash migrates the partition table while preserving the NVS partition and its contents.

Rejected: URL-pull OTA from an external server (more network/TLS memory and server dependency); single-slot OTA (no rollback).

## Architecture

### Components

- `components/microlink_v6` / `mira_net`:
  - `http_portal.c`: add tailnet-protected binary `POST /api/agent/request` and `POST /api/ota`; keep the HTTPS portal running, with a small busy guard so OTA upload and agent request (and duplicate OTA) do not run concurrently.
  - `wifi_sta.c` / UI state selection: keep portal lifecycle unchanged and show agent/OTA operation states while active.
- New `components/mira_agent` (or `mira_yubikey`):
  - USB host initialization on ESP32-S3 OTG (GPIO19/20 switched away from USB Serial/JTAG while active; VBUS 5 V supply must be verified on hardware).
  - Minimal USB HID class driver for the YubiKey FIDO2 HID interface (usage page `0xF1D0`, interrupt IN/OUT, 64-byte reports) if the available ESP-IDF HID host support is insufficient.
  - CTAPHID framing (`INIT`, `CBOR`, channel IDs, continuation packets) and CTAP2 CBOR commands: `authenticatorGetInfo`, credential management enumeration, `authenticatorGetAssertion` with `up=true` and `uv=false` for touch-only keys.
  - Conversion between CTAP2 credential/public-key data and OpenSSH `sk-ssh-ed25519@openssh.com` identity/signature blobs.
  - Bounded SSH-agent message handler (max 4 KiB per request/response) invoked from the portal endpoint; serializes one request at a time and returns `SSH_AGENT_FAILURE` for malformed, oversized or unsupported messages.
- `components/mira_net/src/http_portal.c` + OTA:
  - `POST /api/agent/request`: tailnet-only guard, `X-MIRA-Request: 1`, `Content-Type: application/octet-stream` (Origin checked if present), required Content-Length within the bounded agent frame limit; body read in chunks; response uses `application/octet-stream` with the raw agent reply.
  - `POST /api/ota`: tailnet-only, POST protections, `Content-Type: application/octet-stream`, required Content-Length <= target slot size, `esp_ota_begin`/`esp_ota_write`/`esp_ota_end`/`esp_ota_set_boot_partition`, JSON response, delayed reboot.
  - Reject `/api/ota` and `/api/agent/request` while the other operation is active.
- `components/microlink_v6/src/ml_ota.c` + `sdkconfig.defaults`/`partitions.csv`:
  - Enable bootloader rollback and OTA confirm. Confirm a new image once Wi-Fi is connected and the application has stayed healthy for the confirm window (or MicroLink connects earlier); do not require an IPv6/Headscale connection solely for rollback confirmation, because the current Cyberkommune network has broken IPv6 SLAAC and would otherwise roll back healthy images.
- `components/mira_ui`:
  - New glyph masks and state descriptors/ids for agent/OTA states; state selection integrating network and foreground operations.
- Host bridge (standalone `signet-bridge` repository, not a firmware subproject):
  - Self-contained Rust bridge (`signet-bridge/tools/mira_ssh_agent_bridge/`, outside the firmware repository) using an in-process userspace Tailscale node (the `tailscale` Rust crate, Tokio runtime, `rustls`/`tokio-rustls`) + Unix domain socket. It does not require a system Tailscale daemon, `tailscale` CLI, TUN device, root privileges, or a system VPN. The node registers/connects directly to the configured Headscale control URL using a persisted key file and optional pre-auth key (`--control-url`/`TS_CONTROL_URL`, `--state-file`, `--auth-key-file`/`TS_AUTHKEY`); a custom DERP map from Headscale must work or the compatibility gap must be reported clearly. All tailnet traffic uses the in-process netstack `Device`.
  - Creates/uses a local `SSH_AUTH_SOCK`; for each complete length-prefixed SSH-agent message from a local client, sends an HTTPS `POST /api/agent/request` through a verified TLS connection established over `Device::tcp_connect` to MIRA's tailnet address on 443, verifies the ACME certificate/hostname against built-in WebPKI roots (plus optional `--cafile` roots for staging tests), requires `X-MIRA-Request: 1` and binary content type, and writes the raw response message back to the local client. Requests are serialized; there is no persistent agent session or handoff.
  - Auto-discovery: if `--host` is omitted, the bridge selects the tailnet peer from the in-process `tailscale::Device` (e.g. `peer_by_name`) whose DNS-name label/hostname matches `mira-one` (override with `--name`); it uses that peer's DNS name for TLS SNI/Host header and reports the resolved tailnet IPv4/IPv6. Multiple matches or no online peer fail with a clear error suggesting `--host`.
  - Status command: `status` (optionally `--json`) resolves the peer through the in-process device and performs a verified `GET /api/status` against MIRA over `Device::tcp_connect`, printing discovery details (DNS name, tailnet IPs, online) and the firmware's station/VPN/certificate status without opening the SSH-agent socket.
  - The crate is currently marked unstable/unaudited and DERP-relay-only upstream; the plan must surface that caveat and verify Headscale v0.30 alpha/custom DERP compatibility during hardware integration. No insecure TLS or system-VPN fallback is allowed.
  - **macOS is a first-class host target**: the bridge must build and run natively on macOS (Apple Silicon primary, matching the `tailscale` crate's supported platform), use macOS-friendly default paths (`~/Library/Application Support/Signet One/` for state/socket or an explicit `--sock` override; non-macOS falls back to `~/.local/state/signet-one/` and `/tmp/mira-agent.sock`), handle Unix-socket permissions/macOS `SSH_AUTH_SOCK` cleanly, ship a simple app-bundle/launch script, and be tested on macOS without requiring Homebrew, a system `tailscale` install, a VPN profile, or root.
  - **Minimal askpass prompt mirroring the device particle UI**: "askpass prompt" here means the compact host UI that appears whenever the bridge handles any agent interaction (identity enumeration, signing, timeout, or error), not only a password prompt. It is a minimal native macOS helper (`signet-bridge/tools/mira_askpass/`, with optional `SSH_ASKPASS` compatibility, packaged as part of the bridge app) that renders the same visual language as the device's 240×240 circular particle display using shared/exported state metadata (glyph masks, palettes, background, and motion `SWARM`/`GLYPH`/`PULSE`/`RING`/`BEACON`). It is deliberately tiny: one 240×240 circular particle view plus one short status line/cancel affordance; one window is reused/updated per interaction instead of opening duplicates. There are no settings, no logs of secrets, no text-heavy UI, and no PIN entry (device signing is touch-only, `uv=false`). It emulates the relevant device phases from bridge lifecycle events (`connecting`/`waiting for key or touch` → `AGENT_WAIT_KEY` or `AGENT_WAIT_TOUCH`, `signed` → `AGENT_SIGNED`, failure → `AGENT_ERROR`, idle → `ONLINE`/`IDLE`), rather than rendering a separate host-specific style. The firmware uses the identical state descriptors/glyphs/colors/motions; firmware `tools/gen_glyphs.py` generates/checks only the C glyph header, while the standalone repo keeps a checked-in snapshot of masks/state definitions (`tools/askpass_metadata/`) and generates/checks `GeneratedStates.swift` with `tools/gen_askpass_states.py` so the two UIs stay visually in sync without a cross-repo build dependency. If live device-state mirroring is desired later, it can be added via a status extension without changing this minimal helper's contract.

### Agent request flow

1. Normal state: HTTPS portal on 443, online display state.
2. Bridge accepts an SSH-agent request from a local client and POSTs the raw length-prefixed message to `POST /api/agent/request` over verified HTTPS to MIRA's tailnet address.
3. MIRA validates tailnet peer, request header/content type, bounded size, certificate readiness and busy state, then handles the message:
   - `SSH_AGENTC_REQUEST_IDENTITIES` -> enumerate resident credentials for RP `ssh:`, return `sk-ssh-ed25519@openssh.com` public key blobs and comments.
   - `SSH_AGENTC_SIGN_REQUEST` -> require YubiKey present; invoke CTAP2 `authenticatorGetAssertion` with the requested credential, application `ssh:` and the SSH agent signing input as client data; display touch prompt; require user presence; return the SSH signature blob.
   - Unknown/mutating requests -> `SSH_AGENT_FAILURE` and log.
4. MIRA returns the raw agent reply as the HTTPS response body; the bridge forwards it to the local SSH client over the Unix socket. The portal remains active throughout; momentary display states cover key-missing, waiting-for-touch, signed and error.

### YubiKey / CTAP2 details

- Transport: USB HID FIDO2 usage page/usage, 64-byte interrupt reports, CTAPHID framing with broadcast CID for INIT then allocated channel ID, CBOR payloads for CTAP2 commands.
- Keys: resident/discoverable `ed25519-sk` credentials with application `ssh:`. No private key material is stored on MIRA or in NVS.
- Signing: `authenticatorGetAssertion` requires touch (`up=true`); v1 sets `uv=false` and does not prompt for PIN. If the key requires a PIN for credential management or assertions, agent mode fails cleanly with `AGENT_ERROR` and a log message; PIN support is a future extension.
- Identity enumeration: use CTAP2 credential management; verify on hardware whether the target YubiKey permits enumeration without PIN when no PIN is configured. If enumeration requires PIN, fall back to a documented limitation (pre-loaded key list or PIN extension) rather than weakening security.
- Enrollment: keys are pre-created on the YubiKey before plugging into MIRA; MIRA can later gain an enrollment endpoint/extension without changing transport.

### OTA flow and partition migration

- Partition layout (4 MB flash, preserve existing NVS at `0x9000`/`0x6000` and `phy_init` at `0xf000`/`0x1000`):
  - `otadata` data OTA at `0x10000`, size `0x2000`
  - `ota_0` app at `0x20000`, size `0x1F0000`
  - `ota_1` app at `0x210000`, size `0x1F0000` (ends at `0x400000`)
- First migration requires one-time USB flashing of bootloader, partition table and initial OTA app; NVS contents (Wi-Fi config, staging cert, keys, peers) are preserved. Subsequent updates can use `POST /api/ota`.
- Upload writes streamed chunks, calls `esp_ota_end` for image validation, sets the next boot partition, replies, then reboots. On the new image, rollback timer starts; confirmation happens when Wi-Fi + app health checks pass (or MicroLink connects) before timeout, otherwise bootloader rolls back.
- Display shows `OTA_UPDATING` while receiving/writing, `OTA_SUCCESS` briefly before reboot, and `OTA_ERROR` on rejected/failed uploads.

## Display States

The renderer draws glyph particles, palette colors, background and motion (`SWARM`, `GLYPH`, `PULSE`, `RING`, `BEACON`); `name` is not rendered. Existing builtin states remain:

| State | Glyph | Palette | Motion | Meaning |
|---|---|---|---|---|
| BOOT | power | cyan/violet/white | PULSE | Startup |
| SETUP | gear | cyan/white/orange | BEACON | Setup AP/portal |
| WIFI_CONNECTING | wifi | cyan/blue/white | GLYPH | Joining Wi-Fi |
| WIFI_ERROR | wifi_off | red/orange/white | PULSE | Wi-Fi failure |
| VPN_CONNECTING | cloud | violet/cyan/white | RING | Headscale/WireGuard connecting |
| VPN_ERROR | cloud_off | red/violet/white | PULSE | VPN failure |
| ONLINE | cloud | green/cyan/violet | GLYPH | Tailnet/web ready |
| IDLE | none | cyan/violet/blue | SWARM | Idle |

New states (new 32x32 masks generated through firmware `tools/gen_glyphs.py`, with host askpass metadata snapshotted in `signet-bridge/tools/askpass_metadata/`):

| State | Glyph | Palette | Motion | Meaning |
|---|---|---|---|---|
| AGENT_WAIT_KEY | usb_missing | amber/orange/white | PULSE | Agent request active but YubiKey not detected |
| AGENT_WAIT_TOUCH | touch | amber/yellow/white | PULSE | Signature requested; touch YubiKey |
| AGENT_SIGNED | key_check | green/white/cyan | RING | Signature succeeded (brief, then ONLINE) |
| AGENT_ERROR | key_off | red/orange/white | PULSE | CTAP2/signing/auth error (brief, then ONLINE) |
| OTA_UPDATING | update | cyan/blue/white | BEACON | Receiving/writing firmware; progress reflected via particle density/ring phase |
| OTA_SUCCESS | update_check | green/cyan/white | RING | Upload validated; reboot imminent |
| OTA_ERROR | update_off | red/orange/white | PULSE | OTA validation/upload failure |

State priority: connectivity failures (Wi-Fi/VPN error/connecting) must remain visible rather than being masked by an agent/OTA overlay; the supervisor selects the top-priority active state and returns to `ONLINE` when the agent request/OTA completes. Progress during OTA maps bytes written/total to particle fill/ring progression without adding text rendering.

## Memory and Hardware Constraints

- No PSRAM; with VPN/control/DERP/portal active, free heap is ~34-35 KiB and largest contiguous block ~7.7 KiB. Keeping the existing HTTPS portal avoids a second TLS listener or portal restart; agent requests use one bounded request/response at a time and small buffers, while OTA streams with a fixed 4 KiB buffer. Measure heap/high-water margins and reject concurrent heavy operations rather than risking OOM.
- Reuse exact-size cert/key copies via `mira_cert_copy_pem_alloc()`; avoid allocating max-sized certificate buffers. Measure heap and task high-water marks during TLS handshake, CTAP2 and OTA streaming; reduce raw agent task stack only after measured evidence.
- USB OTG host uses GPIO19/20; the native USB Serial/JTAG console is unavailable while the YubiKey host stack is active. VBUS 5 V to the YubiKey and board wiring need hardware verification (the second USB-C on this board is power-only).
- OTA streaming uses a small fixed 4 KiB buffer; no external OTA server or second TLS client.

## Testing

- Host-side unit tests for SSH-agent framing/parser and CTAP2 CBOR/HID helpers where practical.
- Hardware bring-up: verify USB-C OTG VBUS and YubiKey enumeration; test resident key enumeration and touch signing with OpenSSH (`ssh-add -L`, `ssh-add -T`, signing challenge), including no-key, wrong-key, touch timeout and cancellation states.
- Transport integration: staging certificate first (production ACME is rate-limited until ~2026-12-29 20:51 UTC), standalone `signet-bridge` bridge with `--cafile`; verify binary POST request/response framing, tailnet/content-type guards, oversized/invalid message rejection, serialized agent requests, disabled/HTTP-URL busy guards, and that the web portal stays responsive between requests. Standalone bridge checks run in `signet-bridge` (`cargo test --manifest-path tools/mira_ssh_agent_bridge/Cargo.toml`, `python3 tools/gen_askpass_states.py --check`); firmware `scripts/fw_test.sh` remains self-contained and does not require cargo/askpass.
- OTA integration: first USB migration preserving NVS; upload a valid image via tailnet HTTPS and verify boot/confirm; upload an invalid image and verify rejection/display error; test rollback after an intentionally non-confirming image; verify config/cert/peers survive.
- Display: exercise every existing and new state visually, confirming glyph/color/motion distinction and error precedence.

## Open Risks / Verification Items

- Whether ESP-IDF 5.5 USB host HID APIs are sufficient for YubiKey FIDO2 HID feature/interrupt reports, or a small class driver is required.
- Whether the target YubiKey allows credential-management enumeration without PIN in touch-only mode; if not, decide between PIN support or a preconfigured key-list fallback before implementation.
- USB VBUS 5 V supply and switching GPIO19/20 away from the serial console on the AYWHP/XD048 board.
- Heap margin for HTTPS request TLS + CTAP2 + control/DERP; if insufficient, reclaim/reduce nonessential buffers or serialize/free per-request allocations while keeping TLS verification enabled.
