# Signet One API playground and integration docs

## Intent

Make the device API fully discoverable and directly usable from the device itself,
without external services or developer tooling. Opening `/api` on either the setup
portal or the normal tailnet HTTPS portal should show the complete API surface,
an interactive request playground, and the integration details needed to script
against the device.

This is a hackability feature: the OpenAPI document is the single source of truth
for endpoints, schemas, examples, access rules and integration notes, and the
viewer is small, dependency-free and committed in readable source form.

## Goals

- Serve the API reference at `/api` and `/api/`.
- Serve a valid OpenAPI 3.1 document at `/api/openapi.json`.
- Document every existing API endpoint:
  - `GET /api/status`
  - `GET /api/console`
  - `GET /api/config`
  - `POST /api/config`
  - `POST /api/scan`
  - `POST /api/reboot`
  - `POST /api/ota`
  - `POST /api/agent/request`
- Include request/response schemas, examples, error responses, access rules,
  required headers/content types, and binary formats.
- Provide an in-page request playground that works same-origin with the current
  setup HTTP or normal HTTPS portal.
- Provide an integration guide covering setup vs normal access, CSRF/origin rules,
  JSON config semantics, console cursors, OTA uploads, agent framing, and `curl`
  examples.
- Work offline under the existing strict self-only CSP, with no CDN, external
  fonts, telemetry, network dependency or build-time JS toolchain.
- Keep firmware size growth modest; the OTA application slot has roughly 542 KB
  free, so the viewer, spec and guide should stay well below that.

## Non-goals

- No new device control APIs beyond the existing endpoints.
- No automatic generation of the OpenAPI document from C code; a checked-in JSON
  document remains easy to edit by hand.
- No authenticating the docs UI differently from other portal assets; it uses the
  existing setup/tailnet request guard.
- No secret exposure in docs examples or `/api/config` output.
- No replacement of the main configuration portal at `/`.

## Approaches considered

1. **Upstream Swagger UI bundle, self-hosted.**
   - Pros: familiar Swagger UI presentation and features.
   - Cons: the latest `swagger-ui-dist` JS+CSS compresses to about 503 KB with
     gzip, nearly exhausting the 542 KB free OTA slot before adding any spec,
     docs or future firmware growth. External CDN loading is incompatible with
     offline setup AP and the current CSP.
2. **Compact self-hosted OpenAPI viewer and playground (chosen).**
   - Pros: fits comfortably in flash, fully offline, easy to customize, can
     expose the integration guide alongside endpoint docs, can inject the portal
     CSRF header automatically, and can support binary file uploads for OTA/agent.
   - Cons: not the upstream Swagger UI product; implements a focused Swagger-style
     OpenAPI viewer rather than all Swagger UI features.
3. **Host docs externally or proxy from the Pi.**
   - Rejected: breaks captive/setup AP use and makes the device dependent on
     another machine.

## Design

### Files and routes

- `components/signet_web/assets/api.html` — API reference/playground shell.
- `components/signet_web/assets/api.css` — styles, self-hosted only.
- `components/signet_web/assets/api.js` — dependency-free viewer/playground logic.
- `components/signet_web/assets/openapi.json` — fallback-free OpenAPI 3.1 spec and
  integration guide extensions.
- `components/signet_web/src/signet_web.c` — expose the new embedded assets.
- `components/signet_web/CMakeLists.txt` — add the assets to `EMBED_FILES`.
- `components/signet_net/src/http_portal.c` — register docs/spec/asset routes on
  both setup and normal portals; raise `max_uri_handlers` from 16 to 24 in both
  HTTP and HTTPS server configurations.
- `host_tests/check_api_docs.py` — validate spec coverage, asset wiring/routes,
  CSP/no-external rules, route capacity, and guide presence; wire into
  `scripts/fw_test.sh`.
- `README.md` — short pointer to `/api` and `/api/openapi.json`.

Routes, guarded by the same `guard_request()` rules as the portal:

- `GET /api` and `GET /api/` → `api.html`.
- `GET /api/docs.css` → `api.css`.
- `GET /api/docs.js` → `api.js`.
- `GET /api/openapi.json` → `openapi.json` with
  `application/json; charset=utf-8`.

Asset lookups must be exact; unknown `/api/...` paths must not silently return the
main portal page. The existing API endpoints retain their current routes and
handlers.

### OpenAPI document

Use OpenAPI 3.1 JSON with:

- `info`, server placeholders for setup and normal HTTPS portals, and endpoint
  tags (`Status`, `Configuration`, `Wi-Fi`, `Console`, `OTA`, `Agent`).
- Shared schemas for `Error`, `Status`, `ConfigPublic`, `WifiNetwork`,
  `ConfigUpdate`, `ScanResult`, `ScanResponse`, `OtaResult`, and binary request
  bodies.
- Per-operation summaries, descriptions, security/access notes, parameters,
  request bodies, success/error responses, and realistic examples.
- Explicit documentation of:
  - Setup requests only from the `192.168.4.0/24` AP subnet at `192.168.4.1`.
  - Normal requests over tailnet HTTPS; `web_tailnet_only` maybe rejects non-tailnet
    peers with `403`.
  - State-changing requests requiring only the canonical
    `X-Signet-Request: 1` header with exact value `1`, same-host `Origin` when
    present, JSON content type for JSON POSTs, and `application/octet-stream`
    for OTA/agent.
  - Write-only secrets: config GET returns `has_*` flags, never passwords/keys.
  - Config schema v4 semantics: up to 8 priority-ordered networks, first-network
    convenience `wifi_ssid`/`has_wifi_password` fields, blank password keeps
    saved secret, `null` clears `vpn_auth_key`, and persisted display settings
    `led_brightness` (0..100, default 15), `quiet_enabled` (default true), and
    `quiet_grace_seconds` (5..86400, default 60).
  - Console cursor and `X-Signet-Console-Cursor` / `X-Signet-Console-Dropped`
    response headers.
  - OTA normal-mode-only restriction, exact `Content-Length`, image slot size,
    busy `409`, delayed reboot, and progress/rollback expectations.
  - Agent normal-mode-only restriction, maximum frame, 4-byte big-endian
    length-prefixed SSH-agent frame format, busy `409`, and bridge reference.
- A top-level `x-signet-guide` extension containing structured integration
  sections (`title`, `body` paragraphs and `code` examples) rendered as the
  “Integration guide” tab/document. Keeping it in `openapi.json` avoids a second
  content file and makes the spec portable to other tools.

### Viewer and playground behavior

The page has no inline scripts/styles and loads only `/api/docs.css`,
`/api/docs.js` and `/api/openapi.json` from the same origin.

- Left sidebar lists operations grouped by tag, with method badges and paths;
  clicking an operation shows its description, parameters, request body schema,
  responses, examples and access notes.
- A dedicated “Integration guide” view renders the structured guide sections and
  copyable code blocks.
- Playground panel for the selected operation:
  - Resolves path/query parameters and displays generated request headers.
  - Supports JSON/raw body editing with schema-generated example text.
  - For `application/octet-stream`, provides a file picker and shows selected
    file size; uses the file bytes as the request body.
  - Automatically adds `X-Signet-Request: 1` for mutating requests unless the
    caller has supplied it, and displays that in the prepared request preview.
  - Shows a copyable `curl` preview for the current inputs.
  - Sends same-origin `fetch()` requests, displays status, elapsed time, response
    headers and pretty-printed JSON/text; binary responses are shown with size
    and download option.
  - Prompts before executing operations marked as rebooting/destructive
    (`POST /api/reboot`, `POST /api/config` in normal mode, `POST /api/ota`).
  - Uses an adequate timeout for OTA/agent uploads and handles device disconnect
    after reboot clearly.
- If `/api/openapi.json` fails to load, show a clear error and a link to fetch the
  raw spec.

### Integration documentation content

The guide covers:

- Base URLs and when each is available.
- Portal request guards, headers, Origin and content types, with `curl` examples
  for status, config read/update, scan, reboot, console (snapshot and cursor
  usage), OTA upload, and agent bridge usage.
- `tools/device_web.py` examples for status, console, follow mode and OTA.
- Config schema v4 field reference including display settings, secret handling
  and reboot implications.
- Console ring/cursor behavior and headers.
- OTA image selection (`build/signet_one.bin`, not merged image) and post-OTA
  status verification including `active_partition`.
- Agent request framing and pointer to the bridge implementation.
- Same-origin playground notes and the automatic CSRF header.

### Security and robustness

- The docs routes do not bypass `guard_request()` and add no new secrets.
- All guide/spec text comes from the static `openapi.json`; the UI renders it
  using DOM text nodes/textContent, never raw HTML injection.
- No external URLs are loaded by HTML/CSS/JS; outbound links if any are plain
  navigation links to same-origin paths only.
- Keep asset paths fixed and sanitize generated URLs/paths before `fetch()`.
- File uploads are capped/validated client-side only as a convenience; the device
  remains authoritative for size and content-type checks.

## Testing and verification

- `host_tests/check_api_docs.py`:
  - Parses `openapi.json` as JSON and verifies OpenAPI 3.1 structure, unique
    operation IDs, resolved local `$ref`s, and required per-operation fields.
  - Extracts API route/method definitions from `http_portal.c` and verifies all
    non-docs API endpoints are covered in OpenAPI and no stale operations remain.
  - Verifies all docs assets exist, are listed in `CMakeLists.txt`, are mapped in
    `signet_web.c`, and served by registered routes; checks `max_uri_handlers` has
    room for all registered handlers.
  - Verifies no external script/style/stylesheet URLs and no inline script/style.
  - Verifies the integration guide exists and includes required topics (base URLs,
    guards, curl examples, config schema, console cursor, OTA, agent, device_web).
  - Verifies JSON examples parse where applicable.
- Run existing no-ASan host tests and all existing checks (including
  `check_net_source.py`, `check_v6_source.py`, `test_device_web.py`, glyph/UI/NVS
  checks).
- Build production firmware and verify size remains comfortably within the OTA
  slot.
- Deploy via OTA over Tailscale once built; verify:
  - `GET /api` and `/api/` return the viewer HTML.
  - `GET /api/openapi.json` returns valid JSON.
  - JS/CSS assets return correct MIME and security headers.
  - All existing endpoint routes still work.
  - Playground requests work same-origin for GET `/api/status` and a safe JSON
    POST if applicable; verify `X-Signet-Request` injection and OTA file-input
    behavior in a browser where available, otherwise via served-content/static
    checks and curl against the spec examples.
- Update `/workspace/SIGNET_NOTES.md` with the docs routes and verification notes.

## Open decisions settled during design

- Viewer is a compact self-hosted OpenAPI UI, not the upstream Swagger UI bundle,
  to preserve OTA flash headroom and offline/CSP compatibility.
- Integration documentation lives in `openapi.json` under `x-signet-guide` so the
  spec and guide stay together and can be edited as plain JSON.
- Binary playground endpoints use a file picker; JSON endpoints use a text editor
  prefilled from OpenAPI examples.
