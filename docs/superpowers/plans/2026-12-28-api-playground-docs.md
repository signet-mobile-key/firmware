# Signet One API Playground & Integration Docs Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Serve a complete, self-hosted OpenAPI 3.1 reference, same-origin request playground, and integration guide at `/api` on both setup and normal portals, without external dependencies.

**Architecture:** One checked-in `openapi.json` is the single source of truth for the eight existing endpoints, schemas, examples, access notes, and the `x-signet-guide` integration guide. A small vanilla HTML/CSS/JS viewer loads that JSON and renders it with DOM text nodes while exercising same-origin `fetch()` requests. New assets are embedded in the existing `signet_web` component and served by explicit routes plus a guarded `/api/*` 404 fallback; existing guards, handlers, and routes stay unchanged.

**Tech Stack:** ESP-IDF v5.5.7 `esp_http_server` / `signet_web` embedded assets, vanilla HTML/CSS/JS, JSON/OpenAPI 3.1, Python 3 stdlib audit tests.

**Spec:** `docs/superpowers/specs/2026-12-28-api-playground-docs-design.md`

## Global Constraints

- Do not add new device control APIs or change existing endpoint behavior; document only the eight existing `/api/*` endpoints.
- Preserve `guard_request()` on every docs/spec/asset route, including setup AP subnet restriction and normal-portal tailnet restriction.
- No external URLs, CDNs, fonts, telemetry, inline scripts, inline styles, or build-time JS toolchain. Follow the existing self-only CSP.
- Render all spec/guide text with DOM text nodes / `textContent`; never inject raw HTML from `openapi.json`, query inputs, or responses.
- Never include real secrets, private keys, Wi-Fi credentials, API keys, or auth keys in spec examples; use placeholders/redacted values.
- No git commits or pushes unless the user explicitly requests them; end each task with verification, not a commit.
- Keep changes compatible with the existing flaky/rebooting live setup: no destructive filesystem or NVS changes; Pi may reboot at any time.

## Review Focus

- Unknown `/api/...` paths, especially `/api/typo` in normal mode, must return a JSON 404 and must never fall back to the main portal HTML. Covered by `check_api_docs.py` route/fallback assertions in Task 3 and runtime curl checks in Task 4.
- Malformed/unavailable `/api/openapi.json` must show a visible error and a raw-spec link instead of an empty page or raw HTML injection. Covered by static UI assertions in Task 2 and runtime response checks in Task 4.
- A binary upload operation with no file selected must not send an empty or malformed body; show a clear validation message. Covered by JS behavior assertions in Task 2.
- Reboot/OTA requests may disconnect before a response; the UI must show a clear “device may be restarting” state and use a long timeout for OTA. Covered by static UI assertions in Task 2 and deploy verification in Task 4.
- Playground requests must stay same-origin and never navigate/fetch another origin even if spec text or inputs contain URLs; all rendered text must use `textContent`. Covered by static safety checks in Task 2.

---

### Task 1: OpenAPI document and integration guide

**Files:**
- Create: `components/signet_web/assets/openapi.json`
- Create: `host_tests/check_api_docs.py`
- Modify: `scripts/fw_test.sh`
- Test: `python3 host_tests/check_api_docs.py`

**Interfaces:**
- Consumes: existing routes in `components/signet_net/src/http_portal.c` (`GET /api/status`, `GET /api/console`, `GET /api/config`, `POST /api/config`, `POST /api/scan`, `POST /api/reboot`, `POST /api/ota`, `POST /api/agent/request`); schemas/fields from `signet_config_public_json()` / `signet_config_apply_json()` and `status_get()`.
- Produces: valid OpenAPI 3.1 JSON at `components/signet_web/assets/openapi.json` with operation IDs and `x-signet-guide` consumed by the Task 2 viewer and Task 3 validator.

- [ ] **Step 1: Write the initial failing spec validator**

Create `host_tests/check_api_docs.py` (stdlib only) with:
- `load_spec()` reading `components/signet_web/assets/openapi.json`.
- Structural check: `openapi == "3.1.0"`, non-empty `info.title`/`version`/`description`, non-empty `tags`, non-empty `paths`.
- Required operation set: `{("get","/api/status"), ("get","/api/console"), ("get","/api/config"), ("post","/api/config"), ("post","/api/scan"), ("post","/api/reboot"), ("post","/api/ota"), ("post","/api/agent/request")}`; reject missing or stale operations.
- Per-operation required fields: unique `operationId`, `summary`, non-empty `description`, at least one `tags` entry defined in top-level `tags`, non-empty `responses`, and every response has `description`. Require access-rule text: mutating POST descriptions mention `X-Signet-Request`; `uploadOta` and `agentRequest` mention normal-mode/tailnet restriction; all operations mention setup/normal portal availability.
- Recursively resolve every local `$ref` (`#/...`) and fail on missing refs or non-local refs.
- Require top-level `x-signet-guide.sections` to be a non-empty list of sections with `id`, `title`, `body` list, and optional `code` entries shaped `{title, language, text}`. Require lowercase guide text to cover: base URLs/setup portal + HTTPS, `x-signet-request`, `origin`, `curl`, `schema_version`, `wifi_networks`, `vpn_auth_key`, `console`, `x-signet-console-cursor`, `ota`, `application/octet-stream`, `active_partition`, `agent`, `409`, `device_web.py`, and `192.168.4.1`.
- For every guide code block with `language == "json"`, parse `text` with `json.loads`.
- Print `OK: API docs spec` and exit 0, or print specific errors to stderr and exit 1.

- [ ] **Step 2: Run the validator and confirm it fails**

Run: `cd /workspace/esp32_firmware && python3 host_tests/check_api_docs.py`
Expected: FAIL because `components/signet_web/assets/openapi.json` does not exist.

- [ ] **Step 3: Write `openapi.json` with all eight operations and schemas**

Create `components/signet_web/assets/openapi.json` with:
- `openapi: "3.1.0"`, `info.title: "Signet One API"`, `info.version: "0.1.0"`, descriptive info.
- `servers`: setup portal `http://192.168.4.1` and normal portal `https://{device_fqdn}` with a hostname variable; do not hardcode real credentials or tokens.
- Tags: `Status`, `Configuration`, `Wi-Fi`, `Console`, `OTA`, `Agent`.
- `paths` with the exact eight operations and operationIds: `getStatus`, `getConsole`, `getConfig`, `updateConfig`, `scanWifi`, `rebootDevice`, `uploadOta`, `agentRequest`.
- Operation content:
  - `getStatus`: 200 `Status` schema with all fields from `status_get()`: `version`, `setup`, `wifi` (`idle|connecting|connected|error`), `vpn` (`disabled|connecting|connected|error|needs_login`), `login_probe`, `login_url`, `fqdn`, `cert_status` (values from `signet_cert_phase_name()`: `disabled`, `waiting for VPN`, `waiting for CertDomains`, `syncing time`, `requesting`, `ready`, `error`, `unknown`), `cert_ready`, `cert_domain`, `cert_error`, `https`, `https_url`, `active_partition`; plus 403 `Error`.
  - `getConsole`: optional query `after` (integer 0..4294967295), 200 `text/plain` body with response headers `X-Signet-Console-Cursor` and `X-Signet-Console-Dropped`, plus 400/403 `Error`; mention absent `after` returns current ring snapshot and cursor semantics.
  - `getConfig`: 200 `ConfigPublic` with `schema_version`, `wifi_networks` array (max 8) of `WifiNetwork` (`ssid`, `security`, `has_password`, `identity`), legacy first-network fields `wifi_ssid`/`has_wifi_password`, `hostname`, `vpn_enabled`, `vpn_control_url`, `vpn_control_public_key`, `vpn_hostname`, `has_vpn_auth_key`, `web_https`, `web_tailnet_only`, `same_user_only`; 400/403 `Error`.
  - `updateConfig`: `application/json` request body `ConfigUpdate` with optional `schema_version` const 3, `wifi_networks` (1..8 priority-ordered `WifiNetworkInput` with required `ssid` max 32 + `security` enum `open|owe|wpa2-psk|wpa3-psk|wpa2-enterprise|wpa3-enterprise`, optional `password` max 64, `identity` max 64), optional legacy `wifi_ssid`/`wifi_password`, `hostname` max 32, `vpn_enabled`, `vpn_control_url` max 128, `vpn_control_public_key` max 64, `vpn_hostname` max 64, `vpn_auth_key` string-or-null (null clears), `web_https`, `web_tailnet_only`, `same_user_only`; describe blank password preserving stored secret and open/OWE credential rules. 200 `ConfigUpdateResult` `{ok, reboot, login?, setup_login?}` with examples for setup login, normal reboot, and setup immediate reboot; 400/403 `Error`. Add `x-signet-confirm` text explaining applying config can restart/disconnect the device.
  - `scanWifi`: protected empty POST; 200 `ScanResponse` `{networks: ScanResult[]}` with `ssid`, `security`, `rssi`, `auth`, max 16 sorted strongest-first; 403 `Error`.
  - `rebootDevice`: protected empty POST; 200 `{ok:true, reboot:true}`; 403 `Error`; add `x-signet-confirm`.
  - `uploadOta`: normal-mode only; `application/octet-stream` binary request body, exact `Content-Length`, app slot max 0x1F0000 bytes, raw app image `build/signet_one.bin` not merged image; 200 `OtaResult` `{ok:true, partition, bytes, restarting:true}`; 400/403/408/409/413/500 `Error`; describe delayed reboot, progress UI, rollback/health confirmation, and add `x-signet-confirm`.
  - `agentRequest`: normal-mode only; `application/octet-stream` body containing one 4-byte big-endian length-prefixed SSH-agent frame, 5..4096 bytes; 200 binary response frame; 400/403/408/409/500 `Error`; reference the bridge client.
- Shared discussion in operation descriptions: setup requests only from 192.168.4.0/24 to 192.168.4.1; normal over tailnet HTTPS with `web_tailnet_only` possible 403; mutating POSTs require `X-Signet-Request: 1` (legacy `X-MIRA-Request: 1` accepted), same-host `Origin` when present, JSON `Content-Type` for JSON POSTs.
- Request/response examples as JSON values (realistic non-secret placeholders; no real passwords/keys).
- `x-signet-guide`: structured sections with ids such as `base-urls`, `guards-and-headers`, `config-schema-v3`, `console`, `ota`, `agent`, `device-web`, `playground`; include `curl` code blocks for status, config GET/POST, scan, reboot, console snapshot/cursor, OTA upload, agent request, and `tools/device_web.py` examples for status, console, follow mode, OTA; include JSON code blocks that parse (config update example, JSON response examples); cover all required topics listed in Step 1.

- [ ] **Step 4: Run the validator and confirm it passes**

Run: `cd /workspace/esp32_firmware && python3 host_tests/check_api_docs.py`
Expected: `OK: API docs spec`, exit 0.

- [ ] **Step 5: Wire the validator into the test script**

Add `python3 "$ROOT/host_tests/check_api_docs.py"` after the `check_net_source.py` line in `scripts/fw_test.sh`.
Run: `cd /workspace/esp32_firmware && python3 host_tests/check_api_docs.py`
Expected: PASS.

---

### Task 2: Self-hosted viewer and playground assets

**Files:**
- Create: `components/signet_web/assets/api.html`
- Create: `components/signet_web/assets/api.css`
- Create: `components/signet_web/assets/api.js`
- Modify: `host_tests/check_api_docs.py`
- Test: `python3 host_tests/check_api_docs.py`

**Interfaces:**
- Consumes: `/api/openapi.json` shape and `x-signet-guide` from Task 1; existing portal CSP.
- Produces: static assets that Task 3 embeds/maps; required DOM IDs `#api-app`, `#api-sidebar`, `#api-main`, `#api-error`, `#api-operation`, `#api-guide`; required script/stylesheet paths `/api/docs.js` and `/api/docs.css`.

- [ ] **Step 1: Extend `check_api_docs.py` with static UI safety/behavior checks**

Add checks that fail until the assets exist:
- Assets `api.html`, `api.css`, `api.js` exist and are non-empty.
- `api.html` loads only `/api/docs.css` and `/api/docs.js`; contains the required IDs; has no `<style>` blocks, inline `style=` attributes, inline event handlers (`on...=`), or `<script>` without `src`.
- `api.html`, `api.css`, `api.js` contain no `http://` or `https://` external URLs, no `@import`, and no `url(http`.
- `api.js` contains no `innerHTML`, `outerHTML`, `insertAdjacentHTML`, `document.write`, `eval(`, or `new Function`; uses `textContent`; defines `safeSameOriginURL`, `shellQuote`, and a `fetch(` call guarded by same-origin validation.
- `api.js` includes: OpenAPI spec fetch `/api/openapi.json`; sidebar/guide rendering; query parameter inputs; JSON body editor; file input handling for `application/octet-stream` with selected file size and a no-file-selected error message; automatic `X-Signet-Request: 1` header for non-GET/HEAD requests that avoids overwriting an existing header; copyable curl preview using `shellQuote`; response status/time/headers/body rendering with JSON pretty-print and binary download; confirmation via `window.confirm` for operations with `x-signet-confirm`; OTA timeout at least 120000 ms; and a reboot/disconnect message mentioning restarting/reconnecting.
- Print `OK: API docs UI` on success.

- [ ] **Step 2: Run the validator and confirm the new checks fail**

Run: `cd /workspace/esp32_firmware && python3 host_tests/check_api_docs.py`
Expected: FAIL with missing `api.html` asset errors.

- [ ] **Step 3: Create `api.html` and `api.css`**

Create `api.html` as a semantic shell:
- `<!doctype html>`, `lang="en"`, viewport meta, title `Signet One API`, `<link rel="stylesheet" href="/api/docs.css">`.
- Header with product title, current base URL span (`#api-base`), and same-origin links to `/` and `/api/openapi.json`.
- Layout with `<nav id="api-sidebar">`, `<main id="api-main">` containing `#api-error`, `#api-operation`, `#api-guide`.
- `<script src="/api/docs.js"></script>` at end; no inline script/style or external URLs.
Create `api.css` with responsive clean light/dark-neutral styling (CSS variables, readable method badges, sidebar, tables, code blocks, form controls, response panel); use only local/system fonts. No `@import` or external `url()`.

- [ ] **Step 4: Implement `api.js` viewer and playground**

Create `api.js` with these behaviors:
- `safeSameOriginURL(candidate)`: require candidate string starting with `/api` (exact `/api` or `/api/...`), construct `new URL(candidate, window.location.origin)`, require `url.origin === window.location.origin`, else throw.
- `shellQuote(value)`: single-quote shell escaping for copyable curl preview.
- Load `/api/openapi.json` via `fetch` with `cache: "no-store"`; on HTTP/parse failure, render textContent error in `#api-error` and a same-origin link to `/api/openapi.json`.
- Render sidebar from spec tags and paths: Integration guide entry plus operations grouped by tag with method badge and path; clicking updates `#api-operation` or `#api-guide` using DOM creation and `textContent` only.
- Operation view: show method/path/summary/description, `x-signet-confirm` note when present, parameters with inputs (query defaults), request body content type, schema summary,/edit UI:
  - JSON/other text request bodies: textarea prefilled from the spec example (`JSON.stringify(example, null, 2)` when JSON).
  - `application/octet-stream`: `<input type="file">` plus selected file size text; send refuses with a visible message if no file is selected.
- Prepared request panel: compute URL from selected operation path plus query params via `safeSameOriginURL`; build headers (auto-add `X-Signet-Request: 1` for methods other than GET/HEAD if absent; `Content-Type` from request body content type); show headers and a copyable curl preview updated on input changes.
- Send handler: confirm first when `x-signet-confirm` is present; use `AbortController` with timeout `180000` ms for `POST /api/ota`, otherwise `30000` ms; send same-origin `fetch`; on timeout/network failure after confirmable reboot/OTA/config operations show a clear “device may be restarting; wait a few seconds and reconnect” message, otherwise show the error; on response show status, elapsed ms, response headers, and body: pretty JSON, text, or binary size + download link using `URL.createObjectURL`.
- Guide view: render `x-signet-guide.intro` and each section (`title`, `body` paragraphs, `code` blocks with copy button) using textContent.

- [ ] **Step 5: Run the validator and confirm it passes**

Run: `cd /workspace/esp32_firmware && python3 host_tests/check_api_docs.py`
Expected: `OK: API docs spec` and `OK: API docs UI`, exit 0.

---

### Task 3: Embed assets and serve guarded routes

**Files:**
- Modify: `components/signet_web/CMakeLists.txt`
- Modify: `components/signet_web/src/signet_web.c`
- Modify: `components/signet_net/src/http_portal.c`
- Modify: `host_tests/check_api_docs.py`
- Test: `python3 host_tests/check_api_docs.py`

**Interfaces:**
- Consumes: Task 1 `openapi.json`; Task 2 `api.html`/`api.css`/`api.js`; existing `guard_request()`, `set_security_headers()`, `signet_web_asset()`, `register_portal_routes()`.
- Produces: embedded binary symbols `_binary_api_html_start/end`, `_binary_api_css_start/end`, `_binary_api_js_start/end`, `_binary_openapi_json_start/end`; `signet_web_asset()` exact mappings; `static esp_err_t api_asset_handler(httpd_req_t *req)`; routes `/api`, `/api/`, `/api/docs.css`, `/api/docs.js`, `/api/openapi.json`, and `/api/*` fallback; `max_uri_handlers = 24` for both HTTP and HTTPS portals.

- [ ] **Step 1: Extend `check_api_docs.py` with wiring/route/capacity checks**

Add assertions that fail before implementation:
- `components/signet_web/CMakeLists.txt` `EMBED_FILES` includes `assets/api.html`, `assets/api.css`, `assets/api.js`, `assets/openapi.json`.
- `components/signet_web/src/signet_web.c` declares/uses the four new embedded binary symbol pairs and maps exact paths `/api`, `/api/`, `/api/docs.css`, `/api/docs.js`, `/api/openapi.json` to the correct MIME types (`text/html`, `text/css`, `application/javascript`, `application/json; charset=utf-8`).
- `components/signet_net/src/http_portal.c` has `api_asset_handler` calling `guard_request(req)` and `signet_web_asset(req->uri, ...)`, returning `send_json_error(req, "404 Not Found", ...)` (not falling back to `/`) when absent; `register_portal_routes` defs include the six new GET routes before `/*`, with the exact docs routes preceding `/api/*`.
- All registered defs count fits within `max_uri_handlers`; both HTTP and HTTPS configs set `max_uri_handlers = 24`.
- Existing non-docs API route extraction still matches Task 1's OpenAPI operation set.
- Print `OK: API docs routes` on success.

- [ ] **Step 2: Run the validator and confirm new checks fail**

Run: `cd /workspace/esp32_firmware && python3 host_tests/check_api_docs.py`
Expected: FAIL on missing CMake `EMBED_FILES` entry.

- [ ] **Step 3: Add embedded assets and path mappings**

- In `components/signet_web/CMakeLists.txt`, add `"assets/api.html" "assets/api.css" "assets/api.js" "assets/openapi.json"` to `EMBED_FILES`.
- In `components/signet_web/src/signet_web.c`, add extern declarations for the four new binary start/end pairs and exact path mappings before `return NULL`:
  - `/api` and `/api/` → `api.html` with `text/html; charset=utf-8`
  - `/api/docs.css` → `api.css` with `text/css; charset=utf-8`
  - `/api/docs.js` → `api.js` with `application/javascript; charset=utf-8`
  - `/api/openapi.json` → `openapi.json` with `application/json; charset=utf-8`

- [ ] **Step 4: Register guarded docs routes and raise handler capacity**

In `components/signet_net/src/http_portal.c`:
- Add `api_asset_handler(httpd_req_t *req)` near `asset_handler`: call `guard_request(req)`, lookup exact `req->uri` with `signet_web_asset(req->uri, &len, &mime)`, return `send_json_error(req, "404 Not Found", "not found")` when absent (never fall back to `/`), then set MIME type, security headers, and send the asset.
- Add route defs before `"/*"`:
  `{"/api", HTTP_GET, api_asset_handler, false}`,
  `{"/api/", HTTP_GET, api_asset_handler, false}`,
  `{"/api/docs.css", HTTP_GET, api_asset_handler, false}`,
  `{"/api/docs.js", HTTP_GET, api_asset_handler, false}`,
  `{"/api/openapi.json", HTTP_GET, api_asset_handler, false}`,
  `{"/api/*", HTTP_GET, api_asset_handler, false}`.
- Set `cfg.max_uri_handlers = 24;` in `signet_http_portal_start()` and `cfg.httpd.max_uri_handlers = 24;` in `signet_https_portal_start()`.

- [ ] **Step 5: Run the validator and confirm it passes**

Run: `cd /workspace/esp32_firmware && python3 host_tests/check_api_docs.py`
Expected: all `OK:` lines, exit 0.

---

### Task 4: Documentation, full checks, build, and live verification

**Files:**
- Modify: `README.md`
- Modify: `/workspace/SIGNET_NOTES.md`
- Test: `scripts/fw_test.sh` (or equivalent no-ASan runner), `idf.py -B build build`, live HTTPS checks.

**Interfaces:**
- Consumes: all prior tasks.
- Produces: updated docs and verified production image at `build/signet_one.bin` deployed over Tailscale OTA.

- [ ] **Step 1: Update documentation**

- In `README.md`, document `GET /api` (API reference/playground), `GET /api/openapi.json`, `GET /api/docs.css`, `GET /api/docs.js`, `x-signet-guide`, and that docs routes use the same setup/tailnet guards as the portal.
- In `/workspace/SIGNET_NOTES.md`, add a dated section recording the `/api` docs/playground routes, self-hosted/no-CDN design, audit check, verification evidence, and deployment status. Do not include secrets or credentials.

- [ ] **Step 2: Run complete host verification**

Run the no-ASan host test runner equivalent (recreate `/tmp/fw_test_noasan.sh` from `scripts/fw_test.sh` if wiped by a Pi reboot: fix `ROOT=/workspace/esp32_firmware`, remove `-fsanitize=address,undefined -fno-omit-frame-pointer`, keep all checks), then:
`python3 host_tests/test_device_web.py`
`python3 host_tests/check_nvs_security.py`
`python3 host_tests/check_ui_stack.py`
`python3 host_tests/check_boot_ui_owner.py`
`python3 host_tests/check_net_source.py`
`python3 host_tests/check_api_docs.py`
`python3 host_tests/check_v6_source.py`
`python3 tools/gen_glyphs.py --check`
Expected: all pass with exit code 0.

- [ ] **Step 3: Build production firmware and check size**

Run: `cd /workspace/esp32_firmware && . /root/.local/esp-idf-v5.5.7/export.sh >/dev/null 2>&1 && idf.py -B build build`
Expected: build succeeds; `build/signet_one.bin` size stays comfortably below app slot size `0x1F0000` (target under ~1.6 MB), and note actual size.

- [ ] **Step 4: Deploy over Tailscale HTTPS and verify live**

Use the existing online device (`https://mira-one.head.js-head.nan.whka.de/`, staging cert so `-k`) to OTA `build/signet_one.bin` with headers `X-Signet-Request: 1` and `Content-Type: application/octet-stream`, exact Content-Length. Wait for reboot, then verify over Tailscale HTTPS:
- `GET /api/status` still returns expected fields including `active_partition`.
- `GET /api` and `GET /api/` return HTML with `Content-Security-Policy` and `/api/docs.js` + `/api/docs.css` references, no inline scripts/styles.
- `GET /api/docs.css`, `/api/docs.js`, `/api/openapi.json` return 200 with correct MIME types and security headers; `openapi.json` parses and has 8 operations.
- `GET /api/does-not-exist` returns 404 JSON (not portal HTML).
- Existing `GET /api/status`, `GET /api/config` (no secrets in output), `GET /api/console` still return 200.
- If a local browser/Playwright facility is available, load `/api`, verify sidebar/guide render and GET `/api/status` playground works same-origin; otherwise verify the served HTML/JS/CSS/spec content statically and document that browser interaction was static-checked only.

- [ ] **Step 5: Final verification summary**

Record actual command outputs, image size/SHA prefix, live status/active partition, and any remaining limitations in `/workspace/SIGNET_NOTES.md`. Do not commit or push.
