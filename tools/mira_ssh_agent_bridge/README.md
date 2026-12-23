# MIRA local SSH-agent bridge

Self-contained Rust bridge that exposes a local Unix-domain `SSH_AUTH_SOCK`
and forwards bounded OpenSSH agent frames to MIRA's tailnet-only HTTPS portal
at `POST /api/agent/request`.

## Security/network model

- Uses the in-process [`tailscale`](https://crates.io/crates/tailscale) 0.8.1
  crate (`Device::tcp_connect`, Tokio netstack). No system `tailscaled`,
  `tailscale` CLI, TUN device, root privileges, VPN profile, or system VPN is
  required or used.
- Connects directly to the configured Headscale control URL
  (`--control-url` / `TS_CONTROL_URL`) and stores node key state in
  `--state-file` (mode `0600`, parent directory `0700`). There is no fallback
  to the public Tailscale control plane or a local system daemon.
- TLS certificate and hostname verification are always enabled with
  `webpki-roots` plus optional additional PEM roots from `--cafile`. There is
  no insecure mode.
- The local socket is `0600`; stale sockets are replaced but regular files are
  never overwritten. Agent frames are limited to 4096 bytes including the
  4-byte big-endian length prefix. One upstream exchange runs at a time.
- Auth keys, node state, and agent frame payloads are never logged. The status
  command only performs `GET /api/status`; it never creates a socket or
  contacts `/api/agent/request`.

## macOS setup (Apple Silicon primary)

Build with Rust (rustup) and Xcode Command Line Tools. No Homebrew or system
Tailscale is needed.

```bash
# From the repository root:
bash tools/mira_askpass/scripts/build_app.sh
bash tools/mira_ssh_agent_bridge/scripts/build_macos_bundle.sh
# Produces dist/MiraAskpass.app and dist/SignetOneAgent.app
```

Run the bridge from the bundle (askpass helper is found automatically in
`Contents/Resources/MiraAskpass.app`):

```bash
"dist/SignetOneAgent.app/Contents/MacOS/mira-ssh-agent-bridge" serve \
  --control-url https://headscale.example \
  --auth-key-file "$HOME/.config/signet-one/headscale-auth.key" \
  --host mira-one
```

For development, `bash tools/mira_ssh_agent_bridge/scripts/run_macos.sh serve ...`
builds the release bridge and asks the askpass builder for a helper if needed.

Default paths on macOS:

- State file: `~/Library/Application Support/Signet One/tsrs_keys.json`
- Socket: `~/Library/Application Support/Signet One/ssh-agent.sock`

Override with `--state-file` and `--sock`. Then in another shell:

```bash
export SSH_AUTH_SOCK="$HOME/Library/Application Support/Signet One/ssh-agent.sock"
ssh-add -L
ssh-add -s /path/to/pkcs11-or-agent-provider   # only if using a custom loader
```

MIRA's agent exposes `sk-ssh-ed25519@openssh.com` credentials; use it in
normal OpenSSH client configuration once the agent is running.

Non-macOS defaults are
`~/.local/state/signet-one/tsrs_keys.json` and `/tmp/mira-agent.sock`; both can
be overridden. Path defaults are unit-tested with platform-gated tests.

## Configuration

| Flag | Environment fallback | Default | Notes |
| --- | --- | --- | --- |
| `--control-url <url>` | `TS_CONTROL_URL` | required for new node | Headscale URL, `https://` recommended |
| `--state-file <path>` | — | platform path | Persisted in-process node key state, `0600` |
| `--auth-key-file <path>` | `TS_AUTHKEY` | optional | Pre-auth key file; value is never logged |
| `--hostname <name>` | `TS_HOSTNAME` | auto | Requested tailnet hostname |
| `--ephemeral` | — | off | Register node as ephemeral |
| `--host <dns-or-ip>` | — | auto-discover `mira-one` | Target MIRA hostname; used for TLS server name |
| `--ip <tailnet-ip>` | — | resolved via peers | Explicit target IP override for staging |
| `--name <peer>` | — | `mira-one` | Peer name for auto-discovery |
| `--port <port>` | — | `443` | Firmware HTTPS portal port |
| `--sock <path>` | — | platform path | Local SSH agent socket (`0600`) |
| `--cafile <pem>` | — | none | Extra PEM trust anchors (staging CA) |
| `--askpass <path>` | — | bundled helper | Askpass helper override |
| `--timeout <seconds>` | — | `45` | Per-operation timeout, `f64 > 0` |
| `--json` | — | off | `status` only: machine-readable output |

Commands:

```bash
mira-ssh-agent-bridge [serve] [options]   # default command
mira-ssh-agent-bridge status [--json] [options]
```

Missing `--control-url`/`TS_CONTROL_URL` fails with a usage error. A new node
that needs authorization fails with a clear tailnet error; there is no system
VPN fallback.

## Askpass particle surface

`MiraAskpass` is a reusable minimal native macOS window with one 240x240
circular particle surface, a short status line, and Cancel. It never requests
PICs/PINs or secrets. Metadata comes from the same firmware state descriptors
and 32x32 glyph masks via `tools/gen_glyphs.py`; lifecycle phases are
`AGENT_WAIT_KEY`, `AGENT_WAIT_TOUCH`, `AGENT_SIGNED`, `AGENT_ERROR`, `ONLINE`,
and `IDLE`. The bridge lazily starts/reuses one helper process on agent
interactions and continues with a non-fatal warning if the helper is missing.

## Tests

```bash
# Repository root:
cargo test --manifest-path tools/mira_ssh_agent_bridge/Cargo.toml
python3 tools/gen_glyphs.py --check
make fw-test
```

`python3 tools/gen_glyphs.py --check` verifies both the committed C glyph
header and `tools/mira_askpass/Sources/MiraAskpassKit/GeneratedStates.swift`
against `components/mira_ui/state_defs.c` and the masks. Swift unit tests live
in `tools/mira_askpass/Tests`; run `swift test` on macOS.

## Compatibility notes

The `tailscale` 0.8.1 crate is early-stage/unaudited; its userspace netstack
is sufficient for verified HTTPS to MIRA but should be validated on target
hardware with the chosen Headscale/DERP configuration. Peer enumeration
relies on `peer_by_name` fallback and explicit `--host`/`--ip` overrides are
available if discovery is ambiguous or unavailable.
