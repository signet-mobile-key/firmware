# MIRA ONE independent security and cryptography audit

**Date:** 2026-12-22  
**Target:** `/workspace/esp32_case` (ESP32-S3 / ESP-IDF 5.5.7 firmware, vendored MicroLink fork, static site, build/test scripts)  
**Status:** Local audit with fixes applied; coordinator re-ran tests/build and committed the changes  
**Hardware:** Partial validation on an ESP32-S3 board (4 MB flash, PSRAM disabled in firmware) was performed after the audit: setup AP/portal, portal guard/redaction, HMAC NVS/eFuse, APSTA login-probe stability and interactive Tailscale login URL were exercised; display visuals, RF/thermal/battery, full Headscale/VPN tunnel, ACME/HTTPS, same-user filtering and browser Web Serial remain unverified.

**Repository split note:** The project was subsequently split into three repositories: `/workspace/esp32_case` (enclosure/CAD; report paths starting `hardware/`), `/workspace/esp32_firmware` (this repository; report paths starting `firmware/`), and `/workspace/esp32_site` (site/checker; report paths starting `site/` or root `scripts/`). Built flasher artifacts are generated into the site repo `firmware/` directory and are not committed.

## Executive summary

I reviewed the firmware components, the vendored MicroLink fork and its bundled WireGuard code, the configuration/NVS layer, the setup and HTTPS portals, ACME certificate manager, the static site and browser flasher assets, build/test scripts, and dependency metadata. I fixed locally repairable memory-safety, request-validation, ACME/TLS validation, certificate/key-binding, secret-lifetime, and concurrency issues, added host tests for the new pure helpers, extended the vendored-source audit, and rebuilt the merged firmware image.

No Critical finding was identified. The most important remaining issues are product/architecture risks that require a deliberate user/owner decision: flash encryption and Secure Boot are still disabled (NVS encryption is now enabled using a per-device HMAC eFuse key, but unsigned firmware can still recover secrets), the public default setup AP passphrase, unauthenticated SNTP, and DNS-rebinding exposure on the short-lived local setup portal. No public report, issue, pull request, or advisory was submitted to any upstream project or external party.

### Severity counts

| Severity | Addressed locally (fixed or partial) | Open / accepted risk | Total |
|---|---:|---:|---:|
| Critical | 0 | 0 | 0 |
| High | 7 | 0 | 7 |
| Medium | 4 | 3 | 7 |
| Low | 3 | 5 | 8 |
| Informational | — | 2 | 2 |

Status labels below are: **Fixed** (local code change present), **Open** (recommendation or product decision), **Partial** (local mitigation with residual dependency/product issue). H-07 is counted under addressed as a **Partial** mitigation (HMAC-based NVS encryption enabled); flash encryption, Secure Boot, and signed-image enforcement remain open product decisions.

## Scope and method

Reviewed paths include:

- `firmware/components/mira_config/` — schema validation, JSON parsing/redaction, NVS blob/checksum/migration.
- `firmware/components/mira_net/` — SoftAP, captive DNS, HTTP setup portal, HTTPS normal portal, station retry/APSTA login probe, parent/child guards.
- `firmware/components/mira_cert/` — ACME v2 DNS-01 client, JWS/ECDSA, CSR, certificate/key storage, SNTP/time checks.
- `firmware/components/mira_vpn/` — MicroLink adapter and handle lifetime.
- `firmware/components/mira_web/` — embedded HTML/CSS/JS for the setup/normal portal.
- `firmware/components/mira_ui/`, `firmware/main/` — state/ownership and boot/UI integration review.
- `firmware/components/microlink_v6/` — vendored fork v2.3.0, including `ml_coord`, `ml_noise`, `ml_coord_tls`, `ml_h2`, `ml_derp`, `ml_filter`, `ml_wg_mgr`, `ml_peer_nvs`, `ml_stun`, `ml_v6_policy`, and bundled `components/wireguard_lwip/`.
- `site/` — `index.html`, `app.js`, `styles.css`, `firmware/manifest.json`, `vendor/esp-web-tools/`.
- Root and firmware scripts, host tests/stubs, `sdkconfig`, `sdkconfig.defaults`, `partitions.csv`, `dependencies.lock`, READMEs and `PATCHES.md`.

Limitations:

- At audit time no physical ESP32-S3 hardware, RF test setup, real Headscale/Tailscale server, real ACME/DNS provider, browser Web Serial device, or flash-encryption eFuse provisioning was available. Subsequent partial hardware testing is recorded at the end of this report; full Headscale/tunnel, ACME/HTTPS, RF/display and Web Serial testing remain unavailable.
- CVE/advisory research was web-assisted where feasible but is not a guarantee of exhaustiveness; embedded/vendor CVEs change over time.
- No upstream maintainers were contacted. No public disclosure was made.

## Findings

### High

#### H-01 — Setup portal reachable from the station/LAN side during APSTA login probe — **Fixed**

**Locations:** `firmware/components/mira_net/src/http_portal.c:122-181`, `firmware/components/mira_net/src/captive_dns.c:48-54`

**Evidence:** Previously `guard_request()` returned `true` unconditionally for setup-portal requests (`if (!is_normal_request(req)) return true;`). The setup HTTP server listens on port 80 across interfaces, and browser-login probe mode runs `WIFI_MODE_APSTA` (`softap.c:66`, `wifi_sta.c:208-213`, `net_service.c:175-185`). Thus a host on the station-side LAN could reach the unauthenticated setup portal through the station address during the login-probe window, read `/api/status` (including the temporary AuthURL), trigger rescans/reboots, or change configuration. The captive DNS socket was also bound to all interfaces and answered LAN DNS queries with `192.168.4.1`.

**Fix:** `setup_ap_local()` now requires both the connection's local destination address to be `192.168.4.1` and the peer address to be in `192.168.4.0/24` (including IPv4-mapped IPv6), and `guard_request()` applies it to every setup request (`http_portal.c:122-181`). Captive DNS drops queries whose source is not in `192.168.4.0/24` (`captive_dns.c:48-54`). Host/APSTA behavior still requires hardware verification.

#### H-02 — State-changing setup endpoints lacked CSRF/request-origin protection — **Fixed (DNS-rebinding residual tracked as M-07)**

**Locations:** `firmware/components/mira_net/src/http_portal.c:52-84`, `firmware/components/mira_net/src/http_portal.c:340-462`, `firmware/components/mira_net/core/mira_portal_logic.c:155-208`, `firmware/components/mira_web/assets/portal.js:40-53`

**Evidence:** Before the change, `/api/config` (POST), `/api/scan` (POST), and `/api/reboot` (POST) accepted requests regardless of `Content-Type`, `Origin`, or custom headers. A malicious web page loaded on a phone/PC joined to the setup AP could attempt cross-site JSON or `text/plain` fetch/form POSTs to `http://192.168.4.1/api/config`, potentially reconfiguring the device (Wi-Fi/VPN/URL controls), triggering a reboot, or causing repeated Wi-Fi scans.

**Fix:** All state-changing portal handlers now call `require_post_protection()`: they require `X-MIRA-Request: 1`, a JSON `Content-Type` (`application/json` with optional parameters), and, when `Origin` is present, an exact same-host `Origin`/`Host` match with the expected scheme (HTTP for setup, HTTPS for normal mode). `portal.js` supplies the custom header and JSON content type. User-facing JSON/error construction was moved to the bounded helper returned in `mira_portal_logic.c:8-208`. This blocks ordinary cross-site forms/fetch attacks; DNS rebinding where an attacker-controlled hostname resolves to the device still needs separate Host pinning or a bootstrap token (see M-07).

#### H-03 — ACME client accepted non-HTTPS URLs and did not validate server-supplied HTTPS endpoints — **Fixed**

**Locations:** `firmware/components/mira_cert/core/mira_cert_logic.c:13-39`, `firmware/components/mira_cert/src/mira_cert.c:171-255`, `firmware/components/mira_cert/src/mira_cert.c:294-300`, `firmware/components/mira_cert/src/mira_cert.c:709-715`, `firmware/components/mira_cert/src/mira_cert.c:803-840`, `firmware/components/mira_cert/src/mira_cert.c:901-950`, `firmware/components/mira_cert/src/mira_cert.c:1132-1191`

**Evidence:** Previously `http_do()` only required a non-empty URL. The configured directory URL, directory `newNonce`/`newAccount`/`newOrder` URLs, order authorization/finalize/certificate URLs, stored account URL, and certificate download URL were copied with `snprintf` without scheme validation. This allowed malformed/plaintext `http://` endpoints or arbitrary host URLs to reach `esp_http_client` (which otherwise used the CA bundle), weakening ACME transport/integrity and leaving open text/config injection paths in error/status handling.

**Fix:** Every ACME request now requires a bounded, strict `https://` URL (`mira_cert_url_https_ok()`), rejects controls/whitespace/ambiguous characters and userinfo (`@`), and validates host presence (`mira_cert_logic.c:13-39`). `http_do()` enforces this at entry, checks out-pointer validity, and rejects oversized `Replay-Nonce`/`Location` headers via an explicit invalid flag instead of silent truncation (`mira_cert.c:145-169, 171-255`). All directory/order/challenge/certificate/account URLs are copied through `copy_https_url()` (`mira_cert.c:294-300, 709-715, 803-840, 901-998, 1132-1191`). Error/status strings are sanitized (`mira_cert_logic.c:67-79`, `mira_cert.c:278-291, 1019-1031`). `disable_auto_redirect` remains set.

#### H-04 — Downloaded and cached certificates were not bound to the requested domain, private key, or current validity — **Fixed**

**Locations:** `firmware/components/mira_cert/src/mira_cert.c:356-453`, `firmware/components/mira_cert/src/mira_cert.c:1203-1222`, `firmware/components/mira_cert/src/mira_cert.c:1315-1356`, `firmware/components/mira_cert/src/mira_cert.c:1560-1580`

**Evidence:** Previously `acme_finalize_and_download()` only checked that the downloaded body contained `BEGIN CERTIFICATE`; it did not check leaf SAN/domain, key pairing, or validity. Cached certificates were loaded if key/cert parsed and matched each other, but the certificate's SAN/validity was not checked against the stored/requested domain or current time. A malicious/buggy ACME endpoint, corrupted NVS, or stale cached record could install a certificate that does not represent the node or is expired, potentially breaking or misleading the HTTPS identity check.

**Fix:** Added ECDSA-coordinate key matching and certificate checks (`cert_key_matches`, `cert_crt_matches_key`, `cert_crt_checks`) using `mbedtls_x509_parse_subject_alt_name()` over `crt.subject_alt_names` (ESP-IDF's mbedTLS 3.6.8 does not expose `mbedtls_x509_crt_check_hostname`). SAN DNS name must match the requested domain case-insensitively, `notAfter` must be valid, and when authenticated time is available `notBefore`/`notAfter` are enforced with skew margins (`mira_cert.c:356-453`). Both downloaded and cached certificates are checked (`mira_cert.c:1203-1222, 1315-1356`); readiness also requires matching domain and non-expired `not_after` (`mira_cert.c:1560-1580`).

#### H-05 — MicroLink handle use-after-free race between public accessors and VPN teardown — **Fixed**

**Locations:** `firmware/components/mira_vpn/src/mira_vpn.c:17-18`, `:222-252`, `:272-290`, `:373-409`

**Evidence:** Previously `mira_vpn_get_fqdn()`, `mira_vpn_get_cert_domain()`, and `mira_vpn_set_dns()` copied `s_ml` under a short critical section, released it, and then called MicroLink APIs on the raw pointer. The VPN task could concurrently call `microlink_stop()`/`microlink_destroy()` and clear `s_ml`, creating a use-after-free window. `mira_vpn_start()` also created the task before ensuring serialization existed.

**Fix:** Added `s_ml_mutex`, created before task start. Handle assignment, start-failure cleanup, getters, and `set_dns()` now hold the mutex across the handle use. Teardown detaches `s_ml = NULL` under the mutex before calling `microlink_stop()`/`microlink_destroy()`, so any in-flight operation completes before destruction and later callers get `false`/`ESP_ERR_INVALID_STATE` (`mira_vpn.c:222-252, 272-290, 373-409`).

#### H-06 — Portal JSON/scan response construction could overflow/truncate; body/secret leftovers remained on heap/stack — **Fixed**

**Locations:** `firmware/components/mira_net/core/mira_portal_logic.c:8-153`, `firmware/components/mira_net/src/http_portal.c:192-203, 241-295, 317-338, 340-453`

**Evidence:** Previously `status_get()` used chained `snprintf()`/`append_escaped()` where a long field could make `snprintf()` return a length larger than the remaining buffer, then pass the resulting out-of-range `pos` to `snprintf()`/`append_escaped()` (including `dst[pos] = 0`), allowing out-of-bounds writes into a fixed 1536-byte buffer. `/api/scan` allocated 2048 bytes and stopped at a `pos + 100 < 2048` condition while formatting SSIDs (`strnlen`-less NUL assumptions on 32-byte Wi-Fi SSIDs), then formatted the closing `]}` at the possibly-out-of-range `pos`, which could also write out of bounds; malformed/truncated JSON was possible. Error responses interpolated messages directly. `read_body()` had no retry handling for socket timeouts and freed request bodies without wiping them; HTTPS startup freed key copies without zeroing.

**Fix:** Added a bounded JSON writer with capacity checks on every append and a terminal failure flag (`mira_jbuf_*`), JSON escaping with control/UTF-8 validation and replacement for malformed bytes, strict JSON content-type matching, and safe error JSON (`mira_portal_logic.c`). `status_get()`/`scan_post()` now use the builder, clamp scan count to 16, NUL-terminate SSID copies from 32-byte records, check allocation/record-fetch errors, and return an error on encoding failure instead of malformed/truncated JSON (`http_portal.c:241-295, 389-453`). Request bodies, status login URL buffers, and local HTTPS key copies are zeroized (`http_portal.c:317-338, 340-355, 548-571`). `read_body()` retries short timeouts a bounded number of times.

#### H-07 — Flash encryption, Secure Boot, and signed-image enforcement disabled; NVS encryption added via HMAC eFuse — **Partial**

**Locations:** `firmware/sdkconfig:495-496` (`CONFIG_SECURE_BOOT` and `CONFIG_SECURE_FLASH_ENC_ENABLED` unset), `firmware/sdkconfig.defaults` (`CONFIG_NVS_ENCRYPTION=y`, `CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC=y`, `CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID=0`), `firmware/components/mira_config/port/mira_config_nvs.c:23-37,127-155`, `firmware/components/mira_cert/src/mira_cert.c:525-567`, `site/index.html:290-292`, `README.md:69-72`

**Evidence:** The configuration blob stores Wi-Fi SSID/password, VPN control URL/public key, and VPN auth key; the certificate manager stores ACME account key, certificate private key, certificate, and domain in NVS. NVS encryption is now enabled using ESP-IDF's HMAC peripheral scheme: on the first boot with an erased NVS partition, `nvs_flash_init()` generates and burns a random per-device HMAC key in eFuse key block 0 (`HMAC_UP`, read/write protected, irreversible), and NVS XTS keys are derived at runtime. This keeps the merged image universal and Web Serial flashable. Flash encryption and Secure Boot remain disabled in the shipped `sdkconfig`; the site/README disclose that a physical attacker who can run unsigned firmware or access live console/RAM can still recover secrets, and can persistently replace firmware. The setup portal correctly redacts saved secrets (`mira_config_json.c:340-374`). No in-field OTA is implemented; browser flashing trusts the site origin and an unsigned manifest/image (`site/firmware/manifest.json`, `site/index.html:310-325`).

**Impact:** A simple offline flash dump no longer exposes Wi-Fi credentials, saved VPN auth keys, or the node TLS private key. Physical access / supply-chain compromise can still expose them via unsigned custom firmware or live debug access, and can persistently replace firmware. Remote network exploitation is not implied by this finding alone.

**Remediation:** For production images: enable flash encryption with Secure Boot v2 and signed/encrypted images (this requires per-device eFuse provisioning and a signing-key/factory workflow and breaks universal Web Serial images), consider per-device factory-provisioned secrets and revocable VPN keys/browser login, protect eFuse/console/debug access, and publish signed firmware/checksums for the web flasher. If the universal hobby-image design is retained, keep the explicit warning and recommend browser login/revocable keys; do not claim hardware-backed secrecy.

### Medium

#### M-01 — Captive DNS stop raced with blocked receive/socket use and hijacked LAN DNS during APSTA — **Fixed**

**Locations:** `firmware/components/mira_net/src/captive_dns.c:31-130`

**Evidence:** Previously `mira_captive_dns_stop()` called `vTaskDelete()` on a task blocked in `recvfrom()` and closed `s_sock` from another task; restart/stop could race/UAF the socket or leave the task leaking. The single socket bound to `INADDR_ANY` also answered DNS for station-side/LAN clients, returning `192.168.4.1` in APSTA mode.

**Fix:** Added a 200 ms receive timeout, cooperative stop loop where the task owns closing the socket and clears `s_task` after exit; stop waits up to 1 s for the task rather than force-deleting it. Replies are filtered to `192.168.4.0/24` only (`captive_dns.c:31-130`).

#### M-02 — ACME response/header parsing lacked bounds, type/null checks, and account-key/URL consistency — **Fixed**

**Locations:** `firmware/components/mira_cert/src/mira_cert.c:145-169, 258-300, 525-633, 666-801, 843-881, 883-998, 1097-1130, 1279-1356`

**Evidence:** `contains_ci()` matched header names by substring and `snprintf()` silently truncated long `Replay-Nonce`/`Location` values. Several cJSON paths did not verify `valuestring`/array/object type before use; placeholder/challenge tokens and CSR domain inputs were not strictly validated; `acme_prepare_account()` could reuse a stored `acct_url` after generating a new account key; `load_or_create_key()` used unbounded `strlen` on fixed buffers and could copy to a NULL `pem_out`; error text was only minimally sanitized; account/request error strings could contain control/quotes.

**Fix:** Header parsing now uses exact case-insensitive names with bounds checks and an invalid-response flag; nonce/location buffers are only set on safe lengths (`mira_cert.c:145-169, 246-255`). Directory/order/challenge/certificate URLs use strict HTTPS copying; DNS-01 token must be bounded `[A-Za-z0-9_-]`; CSR domain is validated and subject length checked (`mira_cert.c:1097-1130`). Account key creation erases stale `acct_url`/`acct_dir` (`mira_cert.c:851-855`). JSON extraction copy is bounded and rejects oversized fields (`mira_cert.c:883-900`). Status/error strings are sanitized (`mira_cert.c:278-291, 1019-1031`). Key PEM generation/loading is bounded and wiped; key/ctx/new_key buffers are zeroized on all paths (`mira_cert.c:502-523, 580-633, 1279-1356, 1450-1488`).

#### M-03 — MicroLink `ml_h2.c` HPACK/frame builders could truncate lengths or write past fixed buffers — **Fixed**

**Locations:** `firmware/components/microlink_v6/src/ml_h2.c:68-104, 124-177, 186-287`

**Evidence:** `hpack_literal_indexed()` encoded lengths as a single byte (wrong for values ≥127), wrote to a 256-byte stack buffer without capacity checks on each append, and could overflow for long path/authority/content-type values. `ml_h2_build_headers_frame()` checked only `out_size < 128` before writing a frame of up to 265 bytes, and several builders lacked NULL pointer checks.

**Fix:** Implemented RFC 7541 7-bit prefix multi-byte HPACK length encoding, per-append and final capacity checks (`vlen > out_size - pos`, `9 + hpack_len <= out_size`), NULL/overflow checks for preface/SETTINGS/window/headers/DATA builders, and rejection of oversized DATA/window inputs (`ml_h2.c:68-287`). Source-audit assertions were added in `host_tests/check_v6_source.py:32-50`.

#### M-04 — MicroLink control-plane JSON parsing had unchecked types/pointers and loose AuthURL filtering — **Fixed**

**Locations:** `firmware/components/microlink_v6/src/ml_coord.c:1019-1038, 1414-1426, 1535-1612, 1952-1968, 1983-2115, 2636-2645`, `firmware/components/microlink_v6/PATCHES.md:32-47`

**Evidence:** Multiple fields from control-plane JSON (`CertDomains[0]`, `Node.Name`, `Addresses[0]`, peer `Name`/`Key`/`DiscoKey`/`Endpoints`, `KeyExpiry`, DERPMap `RegionID`/`RegionCode`/`HostName`/ports, patches) were dereferenced after only checking the JSON item or not checking `cJSON_IsString`, allowing malformed/contradictory JSON to trigger NULL dereferences or type confusion. `AuthURL` filtering accepted characters such as quotes, backslash, angle brackets, backticks, braces, and pipes that make browser/QR/HTML/log presentation ambiguous. Numeric ports wrapped without range checks.

**Fix:** Added `cJSON_IsArray`/`cJSON_IsString`/`cJSON_IsNumber` and non-NULL `valuestring` checks across the listed paths, bounded `strlcpy` for hostnames/IP strings, range checks for region/port/expiry values, and tightened `auth_url_ok()` to reject control/whitespace plus double quote, single quote, backslash, angle brackets, backtick, caret, braces, and pipe characters. The login URL is not logged and is shown only via the portal/fetch API. `PATCHES.md` records these local changes.

#### M-05 — Public default setup WPA2 passphrase and unauthenticated setup portal — **Open (product/hardware decision)**

**Locations:** `firmware/components/mira_net/Kconfig:3-15`, `firmware/sdkconfig:2358`, `firmware/components/mira_net/src/softap.c:24-32,57-64`, `firmware/components/mira_net/src/net_service.c:140-186`, `site/index.html:257,291`, `README.md:54-59`

**Evidence:** The setup SoftAP defaults to the publicly documented WPA2 passphrase `miraone-setup` (`CONFIG_MIRA_SETUP_AP_PASSPHRASE`). The setup portal is intentionally unauthenticated on the AP; the one-shot 10-minute setup timer (`CONFIG_MIRA_SETUP_TIMEOUT_MS=600000`) limits exposure but in browser-login/APSTA mode the station probe and setup AP coexist. Anyone in radio range during a setup window who knows the default passphrase can join, view status/AuthURL, scan Wi-Fi, change configuration (including pointing the device at an attacker control server), or cause reboots. The default is documented as a public hobby-image default, not a secret.

**Remediation:** Build production images with a unique per-device or factory-provisioned setup passphrase and/or require a setup PIN/bootstrap secret displayed on the device; keep the AP/portal window as short as practical; do not rely on the default passphrase for private deployments. The passphrase-copy validation and PMF-capable hardening already applied prevent malformed/truncated PSK config and enable PMF capability when the AP supports it (L-01).

#### M-06 — Unauthenticated SNTP time source and low fixed “time valid” threshold — **Open**

**Locations:** `firmware/components/mira_cert/src/mira_cert.c:55`, `:1401-1418`, `:1560-1580`

**Evidence:** The certificate task initializes unauthenticated SNTP against `pool.ntp.org` and treats system time as usable once `time(NULL) >= 1700000000` (2023-11-14). An attacker controlling DNS/gateway/NTP path can spoof time (usually causing DoS or affecting certificate validity decisions; browser clients validate certificates with their own clocks). If SNTP never syncs, the device remains in `SYNCING_TIME` and does not serve HTTPS, which is fail-safe for availability but easy to deny. Certificate validity is checked against authenticated time only when `now >= TIME_VALID_AFTER`; the code does not reject a cached/loaded certificate solely because the system clock is still before the threshold (`cert_crt_checks` lines 438-451, `load_cached_certificate` lines 1337-1348).

**Remediation:** Use an authenticated/managed time source where available (e.g., trusted network time server/control-plane time), require successful time sync before accepting certificates for serving, consider a build-time minimum not-before floor and strict clock-skew policy, and log/backoff SNTP failures. Keep TLS certificate validation dependent on `esp_http_client`/CA bundle as today.

#### M-07 — DNS-rebinding residual on setup portal state-changing endpoints — **Open (Hardening)**

**Locations:** `firmware/components/mira_net/src/http_portal.c:55-84`, `firmware/components/mira_net/src/http_portal.c:162-181`

**Evidence:** The new POST guard verifies `Origin` matches `Host` when `Origin` is present, and requires the custom `X-MIRA-Request: 1` header plus JSON content type. A DNS-rebinding attacker can make its own domain resolve to `192.168.4.1`; a victim phone on the setup AP visiting that origin would then send `Origin: http://attacker.example` and `Host: attacker.example`, which match, while the custom-header/CORS preflight is satisfied because the browser believes it is same-origin. I did not enforce a strict `Host == 192.168.4.1` allowlist because captive-portal browsers commonly preserve captured probe hostnames (e.g., Apple/Android/Windows/Firefox connectivity-check domains), and rejecting those would break the documented captive-portal setup flow. The peer-subnet/local-address guard (H-01) limits this to clients already on the setup AP.

**Remediation:** For stronger protection without breaking captive portals, issue a short-lived setup session token embedded in the served portal HTML (bound to a random boot nonce/cookie) and require it for state-changing requests, or allowlist the known captive-portal hostnames plus `192.168.4.1` with careful captive-portal UX testing on real phones. Keep the setup window short and require physical presence; document that setup mode is a trust boundary.

### Low

#### L-01 — Setup SoftAP passphrase copied without validation and PMF capability disabled — **Fixed**

**Locations:** `firmware/components/mira_net/src/softap.c:24-32, 56-64`

**Evidence:** Previously `strlcpy()` silently truncated an oversized Kconfig passphrase and accepted any characters/length; `wc.ap.pmf_cfg.capable` was left false.

**Fix:** Validate `CONFIG_MIRA_SETUP_AP_PASSPHRASE` length 8–63 and printable ASCII before configuring the AP, copy with the validated length, and set `pmf_cfg.capable = true` (PMF still not required for client compatibility). Public default PSK remains M-05.

#### L-02 — Portal responses lacked browser hardening headers and JS trusted arbitrary link schemes — **Fixed**

**Locations:** `firmware/components/mira_net/src/http_portal.c:29-40, 184-203, 464-477`, `firmware/components/mira_web/assets/portal.js:74-89, 112-124`

**Evidence:** JSON/asset/catchall responses only set `Cache-Control: no-store`; portal JS assigned `href` from URL strings after only checking `https://` or any URL truthiness, potentially accepting control characters in an `http(s)` URL. HTML already had no inline scripts/styles and uses static local assets.

**Fix:** Added `Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer`, a restrictive CSP (`default-src 'self'; ... frame-ancestors 'none'; form-action 'self'`), and `Permissions-Policy` to all portal JSON/asset/redirect responses. Portal JS now validates `http(s)`/`https` strings and rejects C0/DEL controls before assigning `href`; status text uses `textContent`.

#### L-03 — Secret/PEM cleanup improved locally; residual heap/stack copies remain — **Partial**

**Locations:** `firmware/components/mira_cert/src/mira_cert.c:502-523, 580-633, 1279-1356, 1450-1488`, `firmware/components/mira_net/src/http_portal.c:317-338, 340-355, 548-571`, `firmware/components/mira_config/port/mira_config_nvs.c:127-155`

**Evidence:** Previously private key PEMs and key buffers were freed without wiping on several paths; request bodies were not wiped; `httpd_ssl_start()` startup copies were not wiped before free. Local code now wipes temporary key PEMs, heap `new_key`/cached `key` buffers, `acme_ctx_t`, portal request bodies, status login URL buffers, and the portal's own HTTPS key copy before freeing (`mira_cert_secure_zero`/`mira_portal_secure_zero`). Persistent copies remain by design: NVS is encrypted at rest under H-07 but decrypted in RAM, static config/auth-key fields, MicroLink internal copies, and `esp_http_client`/IDF internal allocations; `httpd_ssl_start()` copies the private key into IDF-owned heap and frees it without zeroization (an ESP-IDF limitation). See L-08.

**Remediation:** Treat RAM as recoverable by a local attacker; keep radio/console access trusted. When updating ESP-IDF, revisit private-key cleanup and consider hardened allocators if available.

#### L-04 — Non-atomic multi-key NVS certificate/key/domain save — **Open**

**Locations:** `firmware/components/mira_cert/src/mira_cert.c:1279-1287`, `:1462-1475`, `:1326-1351`

**Evidence:** `save_certificate()` performs three separate NVS writes (`cert`, `key`, `domain`). Power loss between writes can leave a mismatched pair or stale domain. The new load-time key-match/SAN/validity checks reject such a record, but HTTPS serving is then unavailable until the next ACME issuance succeeds.

**Remediation:** Store cert/key/domain in one versioned NVS blob with a checksum, or use a staged generation key and atomically switch an active-generation marker after all blobs commit; keep the validation added in H-04.

#### L-05 — Setup HTTP server connection/socket limits and scan DoS controls — **Open**

**Locations:** `firmware/components/mira_net/src/http_portal.c:511-528`, `:389-453`

**Evidence:** The setup HTTP server uses `HTTPD_DEFAULT_CONFIG()` without explicitly setting `max_open_sockets`/`lru_purge_enable`, while the HTTPS server sets `max_open_sockets = 3` and `lru_purge_enable = true` (`http_portal.c:556-565`). `/api/scan` performs a blocking Wi-Fi scan (`esp_wifi_scan_start(..., true)`), and setup requests are unauthenticated on the AP subnet. A client on the setup AP can exhaust HTTP/scan capacity or cause repeated blocking scans, delaying configuration flows.

**Remediation:** Set explicit small socket/connection limits and `lru_purge_enable` on the setup server; add a short scan rate-limit/cooldown and reject overlapping scan requests; keep the setup timeout short. This is availability-only within the setup window.

#### L-06 — Configuration accepts `http://` control URLs even though MicroLink transport remains TLS/Noise — **Open (Compatibility)**

**Locations:** `firmware/components/mira_config/src/mira_config.c:155-167`, `firmware/components/mira_vpn/src/mira_vpn.c:165-194`, `firmware/components/microlink_v6/src/ml_coord_tls.c:61-120`

**Evidence:** `mira_config_validate()` accepts both `http://` and `https://` control URLs. `host_from_url()` strips either scheme and uses only the host with MicroLink's TLS/Noise control transport; certificate verification is enabled by `CONFIG_ML_CTRL_TLS_VERIFY_CERT=y` in `sdkconfig.defaults` and `ml_coord_tls.c:82-85`. Thus an `http://` value does not create a plaintext MicroLink connection as implemented, but it is misleading and could break if transport selection changes. ACME URLs are now strictly HTTPS (H-03).

**Remediation:** Require `https://` for control URLs in validation after confirming no supported deployment depends on `http://` spelling; update UI/site documentation accordingly.

#### L-07 — Supply-chain/update hardening gaps (unsigned web image, no OTA, vendor integrity metadata) — **Open**

**Locations:** `site/index.html:310-325`, `site/firmware/manifest.json`, `site/vendor/esp-web-tools/package.json`, `site/vendor/esp-web-tools/dist/version.js`, `firmware/dependencies.lock`, `firmware/scripts/fw_build.sh`

**Evidence:** The firmware image and manifest are served unsigned; anyone able to modify the static site or binary can change what users flash. There is no OTA update path in the firmware, so field updates require USB/Web Serial reflashing. The vendored `esp-web-tools` 10.5.2 bundle has 108 files (~1.1 MiB) and its `package.json`/`version.js` agree; only a top-level LICENSE/package metadata are present, so third-party license/notice coverage for bundled dist dependencies should be confirmed before redistribution. Managed components are pinned by version/hash in `dependencies.lock`, and the site has no external CDN/font/script references.

**Remediation:** Publish image checksums/signatures and verify them out-of-band; serve the static site over HTTPS with integrity-protected deployment; pin/record a source digest/tarball hash for `esp-web-tools` and confirm bundled dependency notices; if OTA is added, require signed images and anti-rollback/secure boot. This overlaps H-07.

#### L-08 — Residual secret lifetime in heap/static buffers and ESP-IDF TLS cleanup — **Open (Residual)**

**Locations:** `firmware/components/mira_cert/src/mira_cert.c:672-675, 741-796`, `firmware/components/mira_net/src/http_portal.c:566-571`, `firmware/components/mira_vpn/src/mira_vpn.c:21-36, 202-214`, `firmware/sdkconfig` (no flash/Secure Boot/NVS encryption)

**Evidence:** ACME JWS helper buffers (`prot_b64`, `payload_b64`, `msg`, body JSON) are freed but not explicitly wiped; `s_cfg`/`s_ctrl_key` and MicroLink copies persist in RAM; `esp_http_client`/IDF internal TLS buffers are outside this project's control; `httpd_ssl_start()` wipes only the application's key copy after internally copying the key into IDF heap (local fix at `http_portal.c:566-571`). The NVS persistence issue is H-07.

**Remediation:** Wipe transient signing/body buffers before free where cheap; minimize long-lived copies; recheck ESP-IDF `httpd_ssl`/mbedTLS private-key cleanup on upgrades; document RAM/physical-access trust boundary.

### Informational

#### I-01 — Repository hygiene and static-site review — **Informational**

- Secret/material scan excluding `.git`, `build`, and `managed_components` found no real credential/key files (`.env`, `.pem`, `.key`, `.p12`, etc.); the only key-looking strings found are sample WireGuard documentation values in `components/microlink_v6/components/wireguard_lwip/README.md`, not device credentials.
- `site/index.html` uses local `styles.css`/`app.js` and a module script from `vendor/esp-web-tools/dist/web/install-button.js`; no third-party CDN/fonts/analytics are present.
- Portal HTML has no inline scripts/styles/handlers; JS uses `textContent`/DOM construction for status, SSID, and link text; CSP is now added as L-02.
- `site/firmware/manifest.json` points to `mira_one-0.1.0.bin` at offset 0, chip family `ESP32-S3`, `new_install_prompt_erase: true`; `scripts/check_site.py` validates assets/manifest/links and site checker tests pass.
- API/portal storage redacts secrets: config JSON returns `has_wifi_password`/`has_vpn_auth_key` booleans, never the secret values (`mira_config_json.c:340-374`); the MicroLink interactive login URL is no longer logged by the adapter and is exposed only through the status API/portal (`PATCHES.md:32-36`).

#### I-02 — Hardware verification gaps / no security claim — **Informational**

The repository itself states no hardware test has been performed (`README.md:7-10`, `firmware/README.md:286-304`). Pending on real ESP32-S3 hardware and network peers: display/SPI/pinout, SoftAP/captive-portal UX and APSTA login-probe coexistence, BOOT GPIO0 setup entry, actual WPA2/PMF client behavior, ACL/tailnet source filtering, same-user inbound filtering (including tagged/unknown peers), IPv4-only/dual-stack/IPv6-only Headscale/Tailscale control/DERP/STUN/tunnel paths, direct IPv4 UDP paths, `/machine/set-dns` DNS-01 ACME issuance, certificate renewal/HTTPS serving/restart, MagicDNS FQDN display, SNTP/time behavior, no-PSRAM heap/task/thermal behavior, battery runtime, and browser Web Serial flashing. No hardware-verified security claim is made.

## Foreign and vendored code / supply chain

| Component | Version / source | License / local modifications | Advisory / reporting status |
|---|---|---|---|
| `microlink_v6` | v2.3.0 local fork; upstream `https://github.com/CamM2325/microlink`, component `components/microlink`; local `firmware/components/microlink_v6/` | MIT; local dual-stack/IPv6, same-user, identity/DNS, parser/H2 hardening patches documented in `components/microlink_v6/PATCHES.md` | Web check found `GHSA-jxrh-hg4w-g4rm` (published 2026-11-17; high; WireGuard receive-path/replay issue). Upstream fixed it in v2.2.0 / commit `bf528f8`; the vendored base v2.3.0 post-dates the fix. Local audit added further hardening; **no report/issue/advisory submitted by this audit**. Upstream security policy: `https://github.com/CamM2325/microlink/blob/main/SECURITY.md`; advisory: `https://github.com/CamM2325/microlink/security/advisories/GHSA-jxrh-hg4w-g4rm`. |
| `wireguard_lwip` (bundled inside MicroLink) | Derived from smartalock/wireguard-lwip (see `components/wireguard_lwip/README.md`); bundled locally under `microlink_v6/components/wireguard_lwip/` | BSD-3-Clause (Floorsense/Agile Workspace/Daniel Hope notice in `LICENSE`); MicroLink copy drops Cortex-M0 assembly and generic platform sample, retains ESP32 platform; local fork patches in PATCHES.md | No separate CVE lookup beyond MicroLink advisory/review; no public report submitted. |
| ESP-IDF | 5.5.7 (`firmware/dependencies.lock`; release 2026-12-16) | Espressif IDF; project config in `sdkconfig`/`sdkconfig.defaults` | Release notes list security fixes (HTTPS OTA HTTP rejection, Bluedroid RFCOMM OOB read, Wi-Fi forged broadcast deauth). Bluetooth is disabled (`CONFIG_BT_ENABLED` unset) and HTTPS OTA is not used; the Wi-Fi fix is included in 5.5.7. References: `https://github.com/espressif/esp-idf/releases/tag/v5.5.7`, `https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32/security/vulnerabilities.html`. No report submitted. |
| mbedTLS (bundled with ESP-IDF) | 3.6.8 branch, released 2026-11-16 | Mbed TLS; ESP-IDF config uses TLS 1.2 only (`CONFIG_MBEDTLS_SSL_PROTO_TLS1_3` unset), variable buffer length disabled (`CONFIG_MBEDTLS_SSL_VARIABLE_BUFFER_LENGTH` unset), certificate bundle and hostname verification enabled for ACME/portal control/DERP | Local changelog contains 2026 security fixes including CVE-2026-93843, CVE-2026-115491, CVE-2026-93831, CVE-2026-116375, CVE-2026-115490, CVE-2026-93844, CVE-2026-90470, CVE-2026-50583, CVE-2026-50582 and others; TLS 1.3-specific CVE-2026-115490 is not reachable with TLS 1.3 disabled, and variable-buffer-length renegotiation CVE-2026-93844 is not reachable with that option disabled. Advisory index: `https://mbed-tls.readthedocs.io/en/latest/security-advisories/`; advisory example: `https://mbed-tls.readthedocs.io/en/latest/security-advisories/mbedtls-security-advisory-2026-11-tls-version-confusion`. No report submitted. |
| `espressif/cmake_utilities` | 0.5.3; hash `351350613ceafba240b761b4ea991e0f231ac7a9f59a9ee901f751bddc0bb18f` in `firmware/dependencies.lock` | Build utility (Espressif); pinned by component hash | Version/hash verified; no direct vulnerability research finding; low attack surface. |
| `espressif/esp_lcd_gc9a01` | 2.0.4; hash `e60bc2b5649c7679bd010797a875ae64b2a57cf9cdbd6a2bf7a0ade66913edc0` in `firmware/dependencies.lock` | Display driver (Espressif); pinned by component hash | Version/hash verified; no direct vulnerability research finding; hardware init remains unverified. |
| `esp-web-tools` (vendored in site) | 10.5.2; `site/vendor/esp-web-tools/dist/version.js` and `package.json` agree; 108 files ~1.1 MiB | Apache-2.0 (top-level LICENSE); repository `https://github.com/esphome/esp-web-tools`; npm package metadata version 10.5.2; local dist bundle with no third-party CDN | GitHub advisory API query for `affects=esp-web-tools` / npm advisory metadata returned no known vulnerabilities at audit time. No report submitted. Confirm bundled dependency notices for redistribution (L-07). |

**Disclosure statement:** No public report, GitHub issue, pull request, private vulnerability report, or advisory was created or sent by this audit. Any future upstream reporting must follow each project's security policy and coordinated-disclosure process.

## Verification

All commands below were run after the final source edits; results are as observed in this environment.

| Command | Result |
|---|---|
| `bash firmware/scripts/fw_test.sh` | Passed. Built/ran under ASan/UBSan: `test_cert_logic`, `test_config`, `test_microlink_v6_policy`, `test_net_logic`, `test_portal_logic`, `test_ui_core`, `test_ui_states`; final “Host tests passed.” |
| `python3 firmware/host_tests/check_v6_source.py` | Passed: `OK: vendored MicroLink dual-stack/IPv6-only and parser hardening audit` |
| `node --check site/app.js` | Passed (exit 0) |
| `node --check firmware/components/mira_web/assets/portal.js` | Passed (exit 0) |
| `python3 scripts/check_site.py` | Passed: `Site check OK: /workspace/esp32_case/site` (re-run after final rebuild) |
| `python3 scripts/test_check_site.py -q` | Passed: 12 tests, `OK` |
| `bash firmware/scripts/fw_build.sh` | Passed. ESP-IDF 5.5.7 build; app `firmware/build/mira_one.bin` 1,295,136 bytes (0x13c320); bootloader 0x5050 bytes; merged image `firmware/build/mira_one_merged.bin` and `site/firmware/mira_one-0.1.0.bin` 1,360,672 bytes; SHA-256 `0ddf3530458ee1a8e98f6688b91c4a6c097bfe149deb64dcb3c3966a6cc77321` |

Additional static checks performed: secret/material scan (no real secrets/keys), site asset/third-party URL scan (no external CDN), `site/firmware/manifest.json` consistency, and final `git status`/diff review. No commits were made.

### Files changed (uncommitted)

Firmware repo (`/workspace/esp32_case/firmware`):

- Modified tracked:
  - `components/mira_net/src/http_portal.c`
  - `components/mira_net/src/captive_dns.c`
  - `components/mira_net/src/softap.c`
  - `components/mira_net/CMakeLists.txt`
  - `components/mira_cert/src/mira_cert.c`
  - `components/mira_cert/CMakeLists.txt`
  - `components/mira_vpn/src/mira_vpn.c`
  - `components/mira_web/assets/portal.js`
  - `components/microlink_v6/src/ml_h2.c`
  - `components/microlink_v6/src/ml_coord.c`
  - `components/microlink_v6/PATCHES.md`
  - `host_tests/check_v6_source.py`
- Added:
  - `components/mira_net/core/mira_portal_logic.h`
  - `components/mira_net/core/mira_portal_logic.c`
  - `components/mira_cert/core/mira_cert_logic.h`
  - `components/mira_cert/core/mira_cert_logic.c`
  - `host_tests/test_portal_logic.c`
  - `host_tests/test_cert_logic.c`

Root repo:

- Modified: `site/firmware/mira_one-0.1.0.bin` (rebuilt merged image)
- Added: `docs/security-audit-2026-12-22.md` (this report)

### Tests added

- `host_tests/test_portal_logic.c` (96 lines): bounded JSON builder truncation/underflow behavior, JSON escaping and UTF-8 replacement, strict JSON content-type parsing, Origin/Host matching.
- `host_tests/test_cert_logic.c` (92 lines): strict HTTPS URL validation (scheme, userinfo, controls, bounds), DNS domain validation, error-text sanitization.
- `host_tests/check_v6_source.py` additions: assertions for cJSON type/pointer checks, AuthURL character filter, HPACK multi-byte length encoding, append bounds and final frame bounds.

## Remaining gaps and recommended user actions

1. **Decide production security posture (H-07):** NVS encryption is now enabled using a per-device HMAC eFuse key; for any non-hobby deployment still add flash encryption and Secure Boot v2 with signed images (requiring per-device provisioning/signing-key workflow), use unique per-device setup AP passphrases (M-05), and use revocable VPN keys/browser login.
2. **Time source (M-06):** choose a trusted/authenticated time strategy or at least require successful sync before serving certificates; keep failure behavior fail-safe.
3. **Setup portal hardening (M-07, L-05):** consider a boot-session token or carefully tested captive-host allowlist to close DNS rebinding; set explicit server socket limits and scan cooldown.
4. **Persistence and lifecycle (L-04, L-08):** make certificate/key/domain persistence atomic; wipe remaining transient ACME buffers and recheck ESP-IDF private-key cleanup on upgrades.
5. **Update/supply-chain process (L-07, H-07):** sign/publish checksums for site-firmware artifacts, document/verify third-party notices in the vendored web flasher, and monitor advisories for ESP-IDF/mbedTLS/MicroLink.
6. **Hardware validation (I-02):** test SoftAP/captive-portal/APSTA login probe, DNS/HTTP origin restrictions, WPA2/PMF clients, Tailscale/Headscale IPv4/IPv6/DERP/STUN/tunnel paths, `/machine/set-dns` ACME issuance/renewal and HTTPS serving, same-user/tailnet-only filtering, SNTP/time failure behavior, no-PSRAM memory/thermal behavior, HMAC NVS first-boot eFuse burn/encryption on an erased partition, and Web Serial flashing on real ESP32-S3 hardware. Until then, no hardware-verified security claim is made.

## HMAC NVS follow-up (2026-12-22)

Following the initial audit, the owner selected HMAC-based NVS encryption while retaining the universal Web Serial firmware image (no flash encryption or Secure Boot yet). `firmware/sdkconfig.defaults` and the local build configuration now set `CONFIG_NVS_ENCRYPTION=y`, `CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC=y`, and `CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID=0`. `nvs_flash_init()` in ESP-IDF 5.5.7 generates and burns a random 256-bit HMAC key into eFuse key block 0 on first boot with an empty key block, sets its read/write protection, and derives NVS XTS keys at runtime; no `nvs_keys` partition is required. Existing plaintext NVS must be erased before flashing this build (the web flasher erase option or `esptool.py erase_flash`), and the eFuse burn is irreversible.

Added `firmware/host_tests/check_nvs_security.py`, invoked by `fw_test.sh`, to fail if the HMAC settings are removed or if the flash-encryption-based NVS scheme is selected. Site/README/audit wording now distinguishes NVS encryption at rest from the still-open flash-encryption/Secure Boot/signed-image risk, and `scripts/check_site.py` requires the `NVS encryption` text.

Follow-up verification:

| Command | Result |
|---|---|
| `bash firmware/scripts/fw_test.sh` | Passed under ASan/UBSan (7 test binaries) and `OK: HMAC-based NVS encryption enabled in sdkconfig.defaults and local sdkconfig` |
| `python3 firmware/host_tests/check_v6_source.py` | Passed |
| `node --check site/app.js` and `node --check firmware/components/mira_web/assets/portal.js` | Passed |
| `python3 scripts/check_site.py site --repo-root .` | Passed |
| `python3 scripts/test_check_site.py -q` | 12 tests passed |
| `bash firmware/scripts/fw_build.sh` | Passed. Current app `mira_one.bin` 1,305,920 bytes; merged `mira_one-0.1.0.bin` 1,371,456 bytes; SHA-256 `ea4bcdb05e4a276592e5edfdb6f3a03d4fd2ce51e3486671d50174f9a6f69899` |
| VPN-disabled build | Passed; app 998,112 bytes; Flash code 703,162; Flash data 170,592; DIRAM 165,331 bytes (48.38 %) |

This mitigation protects against simple offline flash dumps and NVS cloning, but does not stop an attacker who can run unsigned firmware on the device or access live console/RAM; those require Secure Boot/flash encryption and debug lockdown in a future production provisioning workflow. Physical-hardware validation of the first-boot eFuse/NVS path remains pending.


## Partial hardware validation (post-audit, 2026-12-22)

Hardware: ESP32-S3 QFN56 revision v0.2 with 4 MB XMC flash and 2 MB embedded PSRAM; the firmware was built with PSRAM/SPIRAM disabled to exercise the no-PSRAM memory configuration. The first boot burned the HMAC NVS eFuse key as designed.

Verified on hardware:
- Setup WPA2 AP join and DHCP by a separate ESP32 Wi-Fi client; captive DNS answer `192.168.4.1`; setup portal HTML and `/api/status`/`/api/config` GETs.
- Portal POST guards: missing/wrong CSRF header, wrong `Origin`, missing/wrong JSON `Content-Type` all rejected; valid scan/config POSTs accepted; config/status JSON redacts Wi-Fi password and VPN auth key.
- Full config POST returned `login:true` in login mode; station joined home Wi-Fi in APSTA coexistence with the setup AP remaining reachable.
- HMAC NVS encryption at rest: NVS dump contained no plaintext SSID/password/hostname/config/certificate markers; encrypted NVS persisted across reboot; erasing the NVS region returned the device to the setup portal with the eFuse key still burned.
- Wi-Fi-disabled/normal config path exposed no LAN HTTP/HTTPS with `web_tailnet_only:true` and `vpn_enabled:false` (expected while VPN disabled).
- Three failures found during hardware testing were fixed and re-verified: (1) a 4 KB stack allocation in UI glyph sampling (`mira_ui` stack-overflow crash), (2) APSTA startup ordering/ownership where the station netif was created after `esp_wifi_start()` and never started (DHCP/RX crash), and (3) interactive login failure on no-PSRAM because a 16 KB RegisterResponse allocation failed with ~27 KB free heap (now an 8 KB single in-place buffer). After these fixes the setup APSTA login probe stayed stable, `/api/status` reported `vpn:"needs_login"` with a valid Tailscale `AuthURL`, and the follow-up loop waited/reconnected without panic.

Still unverified on hardware: display visuals/orientation/colors, UI/browser UX on phones, BOOT GPIO0 setup entry, setup timeout/recovery, completing browser login approval and reboot, Headscale/custom control URL, DERP/STUN/WireGuard tunnel data paths, IPv4-only/dual-stack/IPv6-only networks, `/machine/set-dns` ACME DNS-01 issuance/renewal, HTTPS serving of the normal UI, tailnet-only and same-user packet filtering, SNTP/time failures, RF range/thermal behaviour, battery runtime, a physical no-PSRAM board, and browser Web Serial flashing.
