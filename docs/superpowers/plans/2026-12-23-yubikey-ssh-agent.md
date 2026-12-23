# YubiKey SSH Agent Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn MIRA into a tailnet-only FIDO2 `sk-ssh-ed25519@openssh.com` SSH-agent signing endpoint for a USB-C YubiKey, with a local Unix-socket bridge, display states, and the existing HTTPS portal kept active.

**Architecture:** A new `mira_agent` component contains host-tested pure C cores (SSH-agent wire format, CTAPHID framing, minimal CBOR, CTAP2 credential-management/get-assertion messages, and a transport-driven session) plus ESP-IDF USB HID transport and runtime glue. The existing HTTPS portal gains a bounded binary `POST /api/agent/request` endpoint sharing a busy guard with `POST /api/ota`; a Rust bridge relays local SSH-agent frames over verified HTTPS.

**Tech Stack:** ESP-IDF 5.5.7, ESP32-S3 USB OTG host (`usb_host`), mbedtls SHA-256, FreeRTOS, existing `mira_ui`/`mira_net`/`mira_cert` components, C11 host tests, Rust (`rustls`, `webpki-roots`, `rustls-pemfile`) local bridge.

**Spec:** `docs/superpowers/specs/2026-12-23-yubikey-ssh-agent-ota-design.md`

## Global Constraints

- No HTTPS-to-raw-TLS handoff and no second TLS listener; keep the tailnet-only HTTPS portal running on port 443.
- TLS certificate and hostname verification stay enabled everywhere; no insecure bridge mode or disabled verification for memory workarounds.
- Tailnet-only access for `/api/agent/request` and `/api/ota`, with `X-MIRA-Request: 1`, origin check when present, and exact binary `application/octet-stream` content type.
- Agent requests/responses are bounded to 4096 bytes including the 4-byte big-endian length prefix; one agent or OTA operation at a time; malformed/oversized/unsupported requests return `SSH_AGENT_FAILURE`.
- No PIN support or resident-key enrollment in v1; touch (`up=true`) is required for every signature; no private key material in NVS or on MIRA.
- Never print or commit Wi-Fi/auth secrets, Headscale keys, ACME account keys, or YubiKey PINs.
- No PSRAM; measure heap/task stacks during hardware verification and do not disable TLS security to save memory.
- Production ACME is rate-limited until ~2026-12-29 20:51 UTC; hardware integration uses the existing staging certificate or documents the production retest.
- Build/test commands run from `/workspace/esp32_firmware`: `make fw-test`, `make fw-build` (or source `scripts/idf_env.sh` and `idf.py build`).

## Review Focus

- A truncated, oversized, or length-prefix-mismatched agent frame over local socket or HTTP must be rejected without out-of-bounds reads, excessive allocation, or a malformed response (tests in Tasks 1, 6, 7).
- A missing YubiKey, no resident `ssh:` credential, or PIN-required credential management/assertion must return `SSH_AGENT_FAILURE`, show `WAIT_KEY`/`ERROR`, and leave the portal responsive (tests in Task 5; hardware in Task 8).
- A touch timeout, cancellation, or USB disconnect during `authenticatorGetAssertion` must end the request cleanly, release the portal busy guard, and return the display to `ONLINE` (test in Task 5; hardware in Task 8).
- Non-tailnet peers, missing/incorrect `X-MIRA-Request`, wrong content type, bad `Content-Length`, or an active OTA/agent operation must be rejected before touching USB/signing (tests in Task 6; integration in Task 8).
- An OTA upload error/short body or overlapping OTA/agent request must release the busy guard on every path and leave the running partition uncorrupted (busy-guard tests in Task 6; integration in Task 8).

---

### Task 1: Pure SSH-agent wire protocol and OpenSSH `sk-ssh-ed25519` encoding

**Files:**
- Create: `components/mira_agent/core/mira_agent_proto.h`, `components/mira_agent/core/mira_agent_proto.c`
- Test: `host_tests/test_agent_proto.c`

**Interfaces:**
- Consumes: standard C `<stdint.h>`, `<stddef.h>`, `<stdbool.h>`, `<string.h>`.
- Produces constants: `MIRA_AGENT_MAX_MESSAGE 4096`, `MIRA_AGENT_MAX_IDENTITIES 8`; request types `MIRA_AGENTC_REQUEST_IDENTITIES 11`, `MIRA_AGENTC_SIGN_REQUEST 13`, response types `MIRA_AGENT_IDENTITIES_ANSWER 12`, `MIRA_AGENT_SIGN_RESPONSE 14`, `MIRA_AGENT_FAILURE 5`; `MIRA_AGENT_SK_ALG "sk-ssh-ed25519@openssh.com"`.
- Produces types:
  ```c
  typedef struct { uint8_t type; const uint8_t *payload; size_t payload_len; } mira_agent_req_t;
  typedef struct { const uint8_t *key_blob; size_t key_blob_len;
                   const uint8_t *data; size_t data_len; uint32_t flags; } mira_agent_sign_req_t;
  typedef struct { uint8_t pubkey[32]; const uint8_t *application; size_t application_len; } mira_agent_sk_pubkey_t;
  ```
- Produces functions:
  ```c
  bool mira_agent_parse_request(const uint8_t *buf, size_t len, mira_agent_req_t *out);
  bool mira_agent_parse_sign_request(const mira_agent_req_t *req, mira_agent_sign_req_t *out);
  bool mira_agent_parse_sk_pubkey_blob(const uint8_t *blob, size_t len, mira_agent_sk_pubkey_t *out);
  size_t mira_agent_build_failure(uint8_t *out, size_t cap);
  size_t mira_agent_build_pubkey_blob(uint8_t *out, size_t cap, const uint8_t pubkey[32], const char *application);
  size_t mira_agent_build_identities_answer(uint8_t *out, size_t cap,
      const uint8_t *const *key_blobs, const size_t *key_blob_lens,
      const char *const *comments, size_t count);
  size_t mira_agent_build_sk_signature_blob(uint8_t *out, size_t cap,
      const uint8_t sig64[64], uint8_t flags, uint32_t counter);
  size_t mira_agent_build_sign_response(uint8_t *out, size_t cap,
      const uint8_t *sig_blob, size_t sig_blob_len);
  ```
- Encoding: SSH strings are `uint32_be length + bytes`; request/response frames are `uint32_be payload_len + byte type + payload`. Public key blob is `string "sk-ssh-ed25519@openssh.com" + string pubkey32 + string application`. Signature blob is `string "sk-ssh-ed25519@openssh.com" + string sig64 + uint8 flags + uint32 counter`. Sign response body is `uint32_be 1 + byte 14 + string sig_blob`.
- Bounds: every parser returns false on NULL/short/truncated/oversized (`> MIRA_AGENT_MAX_MESSAGE`) input or inner length exceeding remaining bytes; builders return 0 on insufficient cap or NULL args.

- [ ] **Step 1: Write `host_tests/test_agent_proto.c`** using `test_util.h` CHECK/TEST_ASSERT/RUN_TEST:
  - Parse a valid sign frame (`type=13`, key blob, data bytes, flags `0x04`); verify payload pointers/lengths.
  - Reject length-prefix mismatch (prefix says 3, total len 8), empty frame, truncated inner string, frame length 4097, NULL args.
  - Build pubkey blob with pubkey `{0..31}` and application `"ssh:"`; assert exact algorithm string, lengths, and round-trip parse via `mira_agent_parse_sk_pubkey_blob`.
  - Build identities answer with two key blobs/comments; assert type 12, count 2, exact string lengths and contents.
  - Build signature blob with all `0xAB` sig bytes, `flags=0x01`, `counter=0x01020304`; assert exact total length and fields; build sign response and assert type 14 and outer string length.
  - Build failure response; assert exactly 9 bytes: `00 00 00 01 05` is 5 bytes (assert length 5 and bytes `00 00 00 01 05`).
- [ ] **Step 2: Run `make fw-test`; verify new test fails before implementation** (build error for missing header/functions).
- [ ] **Step 3: Implement `mira_agent_proto.h/.c`** with explicit big-endian read/write helpers and strict bounds checks; no dynamic allocation.
- [ ] **Step 4: Run `make fw-test`; verify all tests pass** including ASAN/UBSAN.
- [ ] **Step 5: Commit** `git add components/mira_agent/core/mira_agent_proto.* host_tests/test_agent_proto.c && git commit -m "feat(agent): add SSH-agent wire protocol core"`.

---

### Task 2: Pure CTAPHID framing and reassembly

**Files:**
- Create: `components/mira_agent/core/mira_ctaphid.h`, `components/mira_agent/core/mira_ctaphid.c`
- Test: `host_tests/test_ctaphid.c`

**Interfaces:**
- Consumes: standard C fixed-width/string headers.
- Produces constants: `MIRA_CTAPHID_REPORT_SIZE 64`, `MIRA_CTAPHID_BROADCAST_CID 0xFFFFFFFFu`, `MIRA_CTAPHID_CMD_INIT 0x86`, `MIRA_CTAPHID_CMD_CBOR 0x90`, `MIRA_CTAPHID_CMD_CONT 0x00`, `MIRA_CTAPHID_CMD_ERROR 0xBF`, `MIRA_CTAPHID_CMD_KEEPALIVE 0xBB`, `MIRA_CTAPHID_MAX_PAYLOAD 7609`.
- Produces types/functions:
  ```c
  typedef struct { uint8_t report[64]; } mira_ctaphid_report_t;
  typedef struct { uint32_t cid; uint8_t cmd; size_t total; size_t got; uint8_t next_seq; bool active; } mira_ctaphid_rx_t;
  size_t mira_ctaphid_build_reports(mira_ctaphid_report_t *out, size_t max_reports,
      uint32_t cid, uint8_t cmd, const uint8_t *payload, size_t payload_len);
  bool mira_ctaphid_parse_init_response(const uint8_t *payload, size_t payload_len,
      const uint8_t nonce[8], uint32_t *assigned_cid);
  void mira_ctaphid_rx_reset(mira_ctaphid_rx_t *rx);
  int mira_ctaphid_rx_feed(mira_ctaphid_rx_t *rx, const uint8_t report[64],
      uint8_t *payload, size_t payload_cap, size_t *payload_len);
  ```
- Framing: init packet = CID big-endian(4) + `cmd|0x80` + BCNT big-endian(2) + up to 57 payload bytes; continuation packet = CID(4) + seq (0..127) + up to 59 payload bytes, zero-padded to 64 bytes. Report count = `1 + ceil(max(0, payload_len-57)/59)`. `mira_ctaphid_rx_feed` returns `0` when more reports are needed, `1` when a complete message is available in `payload` (sequence restarts via `mira_ctaphid_rx_reset`), `-1` on CID/sequence/command/BCNT/cap error. INIT response payload: nonce[8], assigned CID big-endian(4), protocol version[1], plus optional device fields; parser checks nonce match, version `>= 2`, assigned CID not `0`/broadcast.
- [ ] **Step 1: Write `host_tests/test_ctaphid.c`**:
  - Build INIT broadcast payload with 8-byte nonce `0x0102030405060708`; assert one report, CID `FF FF FF FF`, cmd `0x86`, BCNT `00 08`, payload bytes.
  - Build CBOR payload of length 20 and 120; assert 1 and 3 reports; assert first cmd `0x90`, continuation cmd bytes `0x00..`, continuation sequence `0,1`, BCNT values `0,20` and `0,120` in big-endian, and zero padding.
  - Reject payload 7610 or too-small report array.
  - Feed generated reports into `mira_ctaphid_rx_feed`; assert incomplete returns `0`, final returns `1`, reassembled bytes match; assert wrong CID/sequence returns `-1`; assert payload_cap smaller than BCNT returns `-1`.
  - Parse init response payload with matching nonce and assigned CID `0x11223344`, version `2`; assert CID; assert wrong nonce / version 1 / CID 0 / broadcast rejected.
- [ ] **Step 2: Run `make fw-test`; verify failure** missing implementation.
- [ ] **Step 3: Implement `mira_ctaphid.h/.c`** with no dynamic allocation.
- [ ] **Step 4: Run `make fw-test`; verify pass.**
- [ ] **Step 5: Commit** `git add components/mira_agent/core/mira_ctaphid.* host_tests/test_ctaphid.c && git commit -m "feat(agent): add CTAPHID framing core"`.

---

### Task 3: Minimal CBOR and CTAP2 getInfo/assertion/credential-management messages

**Files:**
- Create: `components/mira_agent/core/mira_cbor.h`, `components/mira_agent/core/mira_cbor.c`, `components/mira_agent/core/mira_ctap2.h`, `components/mira_agent/core/mira_ctap2.c`
- Test: `host_tests/test_cbor.c`, `host_tests/test_ctap2.c`

**Interfaces:**
- `mira_cbor.h`:
  ```c
  typedef enum { MIRA_CBOR_UINT, MIRA_CBOR_NEGINT, MIRA_CBOR_BYTES, MIRA_CBOR_TEXT,
      MIRA_CBOR_ARRAY, MIRA_CBOR_MAP, MIRA_CBOR_BOOL, MIRA_CBOR_NULL, MIRA_CBOR_OTHER } mira_cbor_type_t;
  typedef struct { uint8_t *buf; size_t cap; size_t len; bool err; } mira_cbor_writer_t;
  typedef struct { const uint8_t *buf; size_t len; size_t pos; } mira_cbor_reader_t;
  void mira_cbor_writer_init(mira_cbor_writer_t *w, uint8_t *buf, size_t cap);
  bool mira_cbor_put_uint(mira_cbor_writer_t *w, uint64_t value);
  bool mira_cbor_put_bytes(mira_cbor_writer_t *w, const void *data, size_t len);
  bool mira_cbor_put_text(mira_cbor_writer_t *w, const char *text);
  bool mira_cbor_put_bool(mira_cbor_writer_t *w, bool value);
  bool mira_cbor_put_null(mira_cbor_writer_t *w);
  bool mira_cbor_put_array(mira_cbor_writer_t *w, size_t count);
  bool mira_cbor_put_map(mira_cbor_writer_t *w, size_t count);
  void mira_cbor_reader_init(mira_cbor_reader_t *r, const uint8_t *buf, size_t len);
  bool mira_cbor_peek_type(mira_cbor_reader_t *r, mira_cbor_type_t *type);
  bool mira_cbor_read_uint(mira_cbor_reader_t *r, uint64_t *value);
  bool mira_cbor_read_int(mira_cbor_reader_t *r, int64_t *value);
  bool mira_cbor_read_bytes(mira_cbor_reader_t *r, const uint8_t **data, size_t *len);
  bool mira_cbor_read_text(mira_cbor_reader_t *r, const char **text, size_t *len);
  bool mira_cbor_read_bool(mira_cbor_reader_t *r, bool *value);
  bool mira_cbor_read_array_len(mira_cbor_reader_t *r, size_t *count);
  bool mira_cbor_read_map_len(mira_cbor_reader_t *r, size_t *count);
  bool mira_cbor_skip(mira_cbor_reader_t *r);
  ```
- `mira_ctap2.h` constants: commands `GET_ASSERTION 0x02`, `GET_INFO 0x04`, `CRED_MGMT 0x0A`; CM subcommands `GET_METADATA 0x01`, `ENUMERATE_RKS_BEGIN 0x02`, `ENUMERATE_RKS_NEXT 0x03`; statuses `OK 0x00`, `PIN_REQUIRED 0x36`, `ACTION_TIMEOUT 0x3A`, `NO_CREDENTIALS 0x2E`, `UP_REQUIRED 0x19`; `MIRA_CTAP2_MAX_CRED_ID 256`.
- `mira_ctap2.h` types/functions:
  ```c
  typedef struct { uint8_t credential_id[256]; size_t credential_id_len; char rp_id[64];
                   uint8_t pubkey[32]; uint8_t user_id[64]; size_t user_id_len; } mira_ctap2_resident_t;
  typedef struct { uint8_t flags; uint32_t sign_count; uint8_t signature[64]; } mira_ctap2_assertion_t;
  typedef struct { bool fido2; bool client_pin_set; } mira_ctap2_info_t;
  typedef struct { uint32_t existing_rks; uint32_t max_remaining_rks; } mira_ctap2_cred_metadata_t;
  size_t mira_ctap2_build_get_info(uint8_t *out, size_t cap);
  size_t mira_ctap2_build_get_assertion(uint8_t *out, size_t cap, const char *rp_id,
      const uint8_t client_data_hash[32], const uint8_t *credential_id, size_t credential_id_len,
      bool require_touch);
  size_t mira_ctap2_build_cred_mgmt_get_metadata(uint8_t *out, size_t cap);
  size_t mira_ctap2_build_cred_mgmt_enumerate_begin(uint8_t *out, size_t cap, const uint8_t rp_id_hash[32]);
  size_t mira_ctap2_build_cred_mgmt_enumerate_next(uint8_t *out, size_t cap);
  uint8_t mira_ctap2_response_status(const uint8_t *msg, size_t len);
  bool mira_ctap2_parse_get_info(const uint8_t *msg, size_t len, mira_ctap2_info_t *out);
  bool mira_ctap2_parse_get_assertion(const uint8_t *msg, size_t len, mira_ctap2_assertion_t *out);
  bool mira_ctap2_parse_cred_metadata(const uint8_t *msg, size_t len, mira_ctap2_cred_metadata_t *out);
  int mira_ctap2_parse_enumerate_response(const uint8_t *msg, size_t len, mira_ctap2_resident_t *out);
  ```
- Message layout: requests start with command byte (`0x04`, `0x02`, `0x0A`) followed by CBOR (getInfo uses empty map `A0`; getAssertion CBOR map keys `"rpId"` text, `"clientDataHash"` bstr32, `"allowList"` array of 1 map `{"type":"public-key","id":bstr(credential_id)}`, `"options"` map `{"up":true}` when `require_touch`); CM request map keys `"subCommand"` uint, `"subCommandParams"` map `{"rpIdHash": bstr32}` for enumerate-begin, and `"pinUvAuthProtocol"`/`"pinUvAuthParam"` omitted in v1. Responses start with status byte: `0x00` followed by CBOR for success; parsers return false unless length >= 2, status `0x00`, and expected fields exist. `parse_get_info` sets `fido2=true` when `"versions"` contains text `"FIDO_2_0"`/`"FIDO_2_1"` and `client_pin_set=true` when `"options"` map has text key `"clientPin"` bool true. `parse_get_assertion` requires `"authData"` bstr length >=37 and `"signature"` bstr length 64; extracts flags `authData[32]`, signCount big-endian `authData[33..36]`, signature copy. `parse_enumerate_response` returns `0` on status `NO_CREDENTIALS`, `-1` on other error/missing fields, `1` on valid map with `"credential"` map `"id"` bstr (<=256), `"rp"` map `"id"` text (<=63), optional `"user"` map `"id"` bstr (<=64), and `"publicKey"` map with COSE keys: `1`=1 (kty OKP), `3`=-8 (alg EdDSA), `-1`=6 (crv Ed25519), `-2`=bstr 32 (x coordinate) copied to `pubkey`.
- [ ] **Step 1: Write `host_tests/test_cbor.c`**: round-trip uint 0/23/24/255/256/65535/1000000, negative ints -1/-2/-8, bytes/text/array/map/bool/null; nested map skip; reject truncated/oversize/indefinite; writer cap overflow leaves `err=true`.
- [ ] **Step 2: Write `host_tests/test_ctap2.c`** using writer/reader to build request expectations and synthetic responses:
  - getInfo request starts `0x04 A0`; synthetic response status 0 + map with `"versions": ["FIDO_2_1"]`, `"options": {"clientPin": true}` parses `fido2=true, client_pin_set=true`; response with `clientPin=false` parses false; missing `versions` => fido2 false.
  - getAssertion request: parse first byte `0x02` and top-level map keys; assert rpId, clientDataHash bytes, allowList credential id, options up=true; `require_touch=false` omits options.
  - assertion response with status 0, map `authData` 37 bytes (flags `0x01` at index 32, signCount `0x0000002A` at 33..36), signature 64 bytes `0x55` parses exactly.
  - CM metadata request subCommand 1; response `{"existingRKs":1,"maxRemainingRKs":10}` parses.
  - enumerate begin request has subCommand 2 and `subCommandParams.rpIdHash` 32 bytes; next has subCommand 3.
  - enumerate response synthetic map with credential id bytes `{1,2,3}`, rp id `"ssh:"`, user id `{9}`, publicKey `{1:1, 3:-8, -1:6, -2:[32 bytes]}` parses credential/rp/pubkey; status `NO_CREDENTIALS` returns 0; PIN_REQUIRED returns -1; missing publicKey or wrong key type/alg/crv returns -1.
  - Invalid/truncated messages and status byte checks.
- [ ] **Step 3: Run `make fw-test`; verify failure** missing implementation.
- [ ] **Step 4: Implement `mira_cbor.h/.c` and `mira_ctap2.h/.c`** using only standard C and `mira_cbor`; no dynamic allocation.
- [ ] **Step 5: Run `make fw-test`; verify pass.**
- [ ] **Step 6: Commit** `git add components/mira_agent/core/mira_cbor.* components/mira_agent/core/mira_ctap2.* host_tests/test_cbor.c host_tests/test_ctap2.c && git commit -m "feat(agent): add minimal CBOR and CTAP2 codec core"`.

---

### Task 4: USB OTG HID transport component and build configuration

**Files:**
- Create: `components/mira_agent/CMakeLists.txt`, `components/mira_agent/Kconfig`, `components/mira_agent/src/mira_usb_hid.h`, `components/mira_agent/src/mira_usb_hid.c`
- Modify: `sdkconfig.defaults`
- Test: build verification; transport is exercised by Task 5 fake ops and Task 8 hardware.

**Interfaces:**
- Consumes: ESP-IDF `usb/usb_host.h`, `usb/usb_types_ch9.h`, FreeRTOS.
- Produces internal header `src/mira_usb_hid.h`:
  ```c
  typedef struct {
      bool (*send)(void *ctx, const uint8_t report[64], uint32_t timeout_ms);
      bool (*recv)(void *ctx, uint8_t report[64], uint32_t timeout_ms);
  } mira_hid_transport_ops_t;
  bool mira_usb_hid_init(void);
  bool mira_usb_hid_present(void);
  const mira_hid_transport_ops_t *mira_usb_hid_ops(void);
  void *mira_usb_hid_ctx(void);
  ```
- Component (Task 4): `idf_component_register(SRCS "src/mira_usb_hid.c" INCLUDE_DIRS "src" REQUIRES freertos esp_timer mbedtls usb mira_ui log)`; Task 5 later updates CMake to add all `core/*.c` + `src/mira_agent.c` and `include`/`core` include dirs (do not reference nonexistent Task 5 files here). Kconfig optional `MIRA_AGENT_USB_TIMEOUT_MS` default 1000; CMake may require `esp_hw_support` if build needs it (add only if compiler/linker requires).
- Transport behavior: one event task `mira_usb` (stack 4096, priority 5) owns `usb_host_lib_handle_events` + client event handling; installs USB host, registers client, matches a device HID interface with usage page `0xF1D0` (parse configuration descriptor endpoints: interrupt OUT and IN, max packet 64), opens/claims interface, allocates 64-byte transfers via `usb_host_transfer_alloc`, submits transfers; `send`/`recv` wait on completion semaphores with caller timeout; disconnect/reconnect clears presence and reports failure to current transfer. `mira_usb_hid_init()` is idempotent and returns true once started; `present()` is true only while interface claimed.
- `sdkconfig.defaults`: add `CONFIG_ESP_CONSOLE_SECONDARY_NONE=y` so USB OTG can own GPIO19/20 (primary UART console remains); document that native USB Serial/JTAG application logs are unavailable while OTG host is active.
- [ ] **Step 1: Create component CMake/Kconfig and add `CONFIG_ESP_CONSOLE_SECONDARY_NONE=y` to `sdkconfig.defaults`.**
- [ ] **Step 2: Implement `mira_usb_hid.h/.c`** with 64-byte report send/receive, timeout, disconnect handling, and no dynamic allocation per transfer except the two host transfers allocated at device open.
- [ ] **Step 3: Verify build after deleting stale `sdkconfig`?** Run `make fw-build` and inspect generated config for `CONFIG_ESP_CONSOLE_SECONDARY_NONE=y` (if local `sdkconfig` overrides, run `idf.py reconfigure` after verifying value). Expected: build succeeds; app binary still fits OTA slot (`<= 0x1F0000`).
- [ ] **Step 4: Commit** `git add components/mira_agent sdkconfig.defaults && git commit -m "feat(agent): add USB OTG HID transport component"`.

---

### Task 5: Agent session, CTAP2 flow, runtime glue, and display states

**Files:**
- Create: `components/mira_agent/core/mira_agent_types.h`, `components/mira_agent/include/mira_agent.h`, `components/mira_agent/core/mira_agent_session.h`, `components/mira_agent/core/mira_agent_session.c`, `components/mira_agent/src/mira_agent.c`
- Modify: `components/mira_agent/CMakeLists.txt` (register all `core/*.c` + `src/mira_agent.c` and include dirs `include`/`core`/`src`), `components/mira_agent/src/mira_usb_hid.h` (single shared ops typedef)
- Test: `host_tests/test_agent_session.c`

**Interfaces:**
- `core/mira_agent_types.h`:
  ```c
  typedef enum { MIRA_AGENT_PHASE_IDLE = 0, MIRA_AGENT_PHASE_WAIT_KEY,
      MIRA_AGENT_PHASE_WAIT_TOUCH, MIRA_AGENT_PHASE_SIGNED, MIRA_AGENT_PHASE_ERROR } mira_agent_phase_t;
  ```
- `include/mira_agent.h`:
  ```c
  #include "esp_err.h"
  #include <stdbool.h>
  #include <stddef.h>
  #include <stdint.h>
  esp_err_t mira_agent_init(void);
  bool mira_agent_handle_http_request(const uint8_t *req, size_t req_len,
      uint8_t *resp, size_t resp_cap, size_t *resp_len);
  bool mira_agent_present(void);
  ```
- `core/mira_agent_session.h` includes `mira_agent_proto.h`, `mira_ctaphid.h`, `mira_ctap2.h`, `mira_agent_types.h`, plus `mira_hid_transport_ops_t` declaration (duplicate with Task 4 header only if needed; define the ops typedef in `core/mira_agent_session.h` and have `src/mira_usb_hid.h` include it instead of redefining):
  ```c
  typedef bool (*mira_sha256_fn)(const uint8_t *data, size_t len, uint8_t out[32]);
  typedef void (*mira_agent_phase_fn)(void *ctx, mira_agent_phase_t phase);
  #define MIRA_AGENT_MAX_RESIDENTS 8
  #define MIRA_AGENT_TOUCH_TIMEOUT_MS 30000
  typedef struct {
      const mira_hid_transport_ops_t *hid; void *hid_ctx; mira_sha256_fn sha256;
      mira_agent_phase_fn on_phase; void *phase_ctx;
      uint32_t cid; bool cid_valid; uint32_t nonce_counter;
      bool residents_loaded; size_t resident_count; mira_ctap2_resident_t residents[MIRA_AGENT_MAX_RESIDENTS];
  } mira_agent_session_t;
  void mira_agent_session_init(mira_agent_session_t *s, const mira_hid_transport_ops_t *hid,
      void *hid_ctx, mira_sha256_fn sha256, mira_agent_phase_fn on_phase, void *phase_ctx);
  void mira_agent_session_usb_reset(mira_agent_session_t *s);
  bool mira_agent_session_handle(mira_agent_session_t *s, const uint8_t *req, size_t req_len,
      uint8_t *resp, size_t resp_cap, size_t *resp_len);
  ```
- Session behavior:
  - Helper opens CTAPHID channel on first use: send broadcast INIT with 8-byte nonce from `nonce_counter` (little/big-endian defined as big-endian incrementing value; tests can set `nonce_counter`), receive complete response with 1000 ms report timeout, parse init response with nonce, store `cid` and `cid_valid=true`. If `hid == NULL` or INIT transport fails -> phase WAIT_KEY + failure reply.
  - CTAP2 exchange: build CTAPHID CBOR reports via `mira_ctaphid_build_reports(cid, 0x90, msg, msg_len)`, send each report with 1000 ms timeout, receive reports with timeout (getAssertion 30000 ms, others 1000 ms), reassemble with `mira_ctaphid_rx_feed`; ignore `KEEPALIVE` complete messages while continuing to wait for the next CBOR response (loop until timeout); CTAPHID `ERROR` or timeout -> error; on transport error reset `cid_valid=false`, `residents_loaded=false`, phase WAIT_KEY if send/recv failed before any CTAP response else ERROR.
  - Resident enumeration: get credentials metadata (`GET_METADATA`) -> if status PIN_REQUIRED/other non-OK return false with phase ERROR; if `existing_rks==0` return true with zero residents; compute `rp_hash = sha256("ssh:",4)`; call enumerate_begin(rp_hash); loop `enumerate_next` (call begin first then next until returns 0 NO_CREDENTIALS; max 8 entries; ignore entries whose `rp_id` is non-empty and not `"ssh:"`; if more than 8 log/cap and stop). Cache `residents`, `resident_count`, `residents_loaded=true`. `mira_agent_session_usb_reset` clears cached residents and channel.
  - `REQUEST_IDENTITIES`: parse request, ensure channel/residents; if failure -> failure + WAIT_KEY for missing HID/init failure, ERROR for CTAP/PIN errors; build identities answer using each resident `pubkey` + `rp_id` as application and comment `"mira-yubikey"`; on success phase IDLE. If no residents return identities answer with count 0 (valid success); if no device/non-openable return failure+WAIT_KEY.
  - `SIGN_REQUEST`: parse sign request and key blob (`mira_agent_parse_sign_request`, `mira_agent_parse_sk_pubkey_blob`); on malformed -> failure, phase IDLE. Ensure residents loaded; find resident with matching 32-byte pubkey and `rp_id` equal to key blob application (empty rp treated as `"ssh:"`); if not found refresh enumeration once (invalidate cache and reload); if still not found -> failure + ERROR. Compute clientDataHash via `sha256(data, data_len, hash)`; build getAssertion with `rp_id=application`, `credential_id`, touch=true; set phase WAIT_TOUCH before send; exchange with 30000 ms receive timeout; on status `PIN_REQUIRED`/`ACTION_TIMEOUT`/`UP_REQUIRED`/`NO_CREDENTIALS`/transport error/timeout or parse failure -> failure + ERROR; on success parse assertion, build signature blob with `assertion.signature`, `assertion.flags`, `assertion.sign_count`, wrap sign response, phase SIGNED, return true.
  - Unknown/unsupported/malformed request type or frame -> `mira_agent_build_failure` in response, phase IDLE, return true (HTTP 200 failure reply).
- Runtime `src/mira_agent.c`: lazily initialize USB HID on first `mira_agent_handle_http_request`; wrap `mbedtls_sha256` (`mbedtls_sha256(data,len,out,0)==0`); phase callback updates UI using Task 1 states: WAIT_KEY -> `MIRA_STATE_AGENT_WAIT_KEY`, WAIT_TOUCH -> `MIRA_STATE_AGENT_WAIT_TOUCH`, SIGNED -> `MIRA_STATE_AGENT_SIGNED`, ERROR -> `MIRA_STATE_AGENT_ERROR`, IDLE -> release if overlay active; after handling completes, schedule one-shot `esp_timer` release (SIGNED 1200 ms, ERROR/WAIT_KEY 1500 ms) calling `mira_ui_release_to_system()`, canceling prior timer on new request; only track/release overlay when this component set an app state. `mira_agent_handle_http_request` rejects NULL/oversized req, returns false on NULL resp/out_len or too-small cap; calls session with static/member session.
- [ ] **Step 1: Write `host_tests/test_agent_session.c`** with a fake transport and fake sha256 (e.g., fill 32 bytes with `data[0]` or deterministic pattern), fake phase recorder, and CTAPHID response builder helper:
  - Fake transport records sent reports and returns scripted response reports: init response, CM metadata, enumerate entry, NO_CREDENTIALS, assertion response, CTAP error status.
  - Test list identities returns one pubkey identity blob with comment `"mira-yubikey"`; phases include no WAIT_KEY and final IDLE.
  - Test sign success returns sign response whose signature blob contains fake 64-byte signature, flags `0x01`, signCount `0x2A`; phase sequence includes WAIT_TOUCH then SIGNED; verify fake sha256 called on sign data (recorded input bytes) or request contains expected clientDataHash.
  - Test missing HID (`hid=NULL`) returns failure and WAIT_KEY.
  - Test no matching resident pubkey returns failure and ERROR.
  - Test PIN_REQUIRED metadata / ACTION_TIMEOUT assertion returns failure and ERROR.
  - Test malformed frame/unknown type returns failure, no phase ERROR/WAIT_KEY overlay, no hidden HID call beyond none.
  - Test USB reset clears residents forcing re-enumeration on next sign.
- [ ] **Step 2: Run `make fw-test`; verify failure.**
- [ ] **Step 3: Implement `mira_agent_types.h`, `mira_agent_session.h/.c`, `include/mira_agent.h`, `src/mira_agent.c`, and update `components/mira_agent/CMakeLists.txt` to compile all core sources + runtime**; move the single `mira_hid_transport_ops_t` typedef into the shared core header and include it from `src/mira_usb_hid.h` (no duplicate typedef); include `mira_ui.h` in runtime only; use static session and timer; avoid large stack buffers (reuse session struct/static request response temporaries in runtime; keep report buffers ~64 bytes and CTAP payload buffers <= 1024 on runtime task/static as needed).
- [ ] **Step 4: Run `make fw-test` and `make fw-build`; verify pass and no warnings.**
- [ ] **Step 5: Commit** `git add components/mira_agent host_tests/test_agent_session.c && git commit -m "feat(agent): add CTAP2 session, runtime, and display integration"`.

---

### Task 6: Shared portal busy guard and tailnet-only binary `/api/agent/request`

**Files:**
- Create: `components/mira_net/core/mira_portal_busy.h`, `components/mira_net/core/mira_portal_busy.c`
- Modify: `components/mira_net/src/http_portal.c`, `components/mira_net/CMakeLists.txt`
- Test: `host_tests/test_portal_busy.c`

**Interfaces:**
- Consumes: Task 4 UI+OTA plan's `require_post_headers(req)` helper and `mira_ota_is_octet_stream()` from `mira_ota_logic.h`; existing `guard_request`, `get_header`, `is_normal_request`, `send_json`, `mira_net_schedule_reboot`; Task 5 `mira_agent_handle_http_request()`, `MIRA_AGENT_MAX_MESSAGE`.
- Produces `mira_portal_busy.h`:
  ```c
  typedef enum { MIRA_PORTAL_OP_NONE = 0, MIRA_PORTAL_OP_OTA, MIRA_PORTAL_OP_AGENT } mira_portal_op_t;
  bool mira_portal_busy_begin(mira_portal_op_t op);
  void mira_portal_busy_end(mira_portal_op_t op);
  mira_portal_op_t mira_portal_busy_active(void);
  ```
  `begin` succeeds only when active is NONE and op != NONE; `end` clears only when active == op; pure single-threaded state (HTTPD serializes handlers).
- Modify `http_portal.c`:
  - Refactor OTA handler from UI+OTA Task 4 to use `mira_portal_busy_begin(MIRA_PORTAL_OP_OTA)` / `end` on every exit path (remove `s_ota_in_progress` or make it delegate).
  - Add `POST /api/agent/request` route registered only when `normal == true`; `user_ctx` normal flag; handler `agent_request_post(httpd_req_t *req)`.
  - Agent handler steps: require `guard_request(req)` and `is_normal_request(req)`; `require_post_headers(req)` (requires `X-MIRA-Request: 1`, validates Origin if present); require `mira_ota_is_octet_stream(Content-Type)`; parse `Content-Length` as decimal into `size_t`, require `5 <= len <= MIRA_AGENT_MAX_MESSAGE` (minimum 4-byte prefix + type byte); try `mira_portal_busy_begin(MIRA_PORTAL_OP_AGENT)` after header validation, return HTTP 409 JSON `{"error":"busy"}` if false; on any invalid header/length return HTTP 400 JSON `{"error":"bad request"}` without touching agent; ensure busy `end` on all paths.
  - Use static buffers `static uint8_t s_agent_req[MIRA_AGENT_MAX_MESSAGE]; static uint8_t s_agent_resp[MIRA_AGENT_MAX_MESSAGE];` (guarded by busy guard, no per-request heap allocation). Read exactly `len` bytes in chunks with `httpd_req_recv` timeout retries (up to 6 `HTTPD_SOCK_ERR_TIMEOUT` retries like OTA); reject short/failed body with 400/408 JSON.
  - Call `mira_agent_handle_http_request(s_agent_req, len, s_agent_resp, sizeof s_agent_resp, &resp_len)`; if false return HTTP 500 JSON `{"error":"agent failure"}`; on success set `Content-Type: application/octet-stream`, `Content-Length`, `Cache-Control: no-store`, `X-Content-Type-Options: nosniff` and send raw `s_agent_resp` with length `resp_len` (HTTP 200).
  - Increase `cfg.max_uri_handlers` to 16 in both setup and HTTPS portal configs if not already done by UI+OTA Task 4.
- `components/mira_net/CMakeLists.txt`: add `mira_agent` to `PRIV_REQUIRES` (keep `mira_agent` core headers in include path); no change to portal lifecycle in `wifi_sta.c`.
- [ ] **Step 1: Write `host_tests/test_portal_busy.c`**: begin OTA true; begin OTA/agent while OTA active false; end AGENT while OTA active does not clear; end OTA clears; begin AGENT true; end AGENT clears; begin/end NONE rejected/no-op.
- [ ] **Step 2: Run `make fw-test`; verify failure.**
- [ ] **Step 3: Implement `mira_portal_busy.h/.c`, refactor OTA busy checks, add binary POST helper/route/handler in `http_portal.c`, update `CMakeLists.txt`.**
- [ ] **Step 4: Run `make fw-test` and `make fw-build`; verify pass.**
- [ ] **Step 5: Commit** `git add components/mira_net host_tests/test_portal_busy.c && git commit -m "feat(agent): expose tailnet-only binary agent endpoint"`.

---

### Task 7: Rust local SSH-agent bridge and tests

**Extraction note:** The bridge and askpass were extracted into the standalone `/workspace/signet-bridge` repository (`refactor(agent): extract host bridge into standalone repository` in firmware). Paths under `tools/` in this task are relative to `signet-bridge/`; the firmware repository no longer contains `tools/mira_ssh_agent_bridge/` or `tools/mira_askpass/` and its `scripts/fw_test.sh` runs only self-contained firmware tests/glyph checks (no cargo/askpass dependency).

**Files (in `signet-bridge/`):**
- Create: `tools/mira_ssh_agent_bridge/Cargo.toml`, `tools/mira_ssh_agent_bridge/src/lib.rs`, `tools/mira_ssh_agent_bridge/src/main.rs`
- Create (macOS first-class / minimal askpass particle UI): `tools/mira_askpass/Package.swift`, `tools/mira_askpass/Sources/MiraAskpass/main.swift`, `tools/mira_askpass/Sources/MiraAskpass/ParticleView.swift`, shared generated state metadata file (e.g. `tools/mira_askpass/Sources/MiraAskpassKit/GeneratedStates.swift` produced from the checked-in `tools/askpass_metadata/` snapshot by `tools/gen_askpass_states.py`), plus macOS launch/bundle scripts; UI code is `#if os(macOS)`/SwiftUI+AppKit only with host-testable metadata/phase mapping shared with Rust.
- Modify (firmware): `scripts/fw_test.sh` (keep firmware C glyph header check via `tools/gen_glyphs.py --check` only; do not run askpass metadata sync or Rust tests)
- Test: in `signet-bridge`, `cargo test --manifest-path tools/mira_ssh_agent_bridge/Cargo.toml` and `python3 tools/gen_askpass_states.py --check`; `swift test`/`swift build` for the askpass package (where Swift/macOS toolchain is available; Linux CI verifies generated metadata and phase-mapping tests). Firmware `make fw-test` remains self-contained.

**Interfaces:**
- Crate `mira_ssh_agent_bridge` (edition 2021), dependencies: `tailscale = "0.8.1"`, `tokio = { version = "1", features = ["rt-multi-thread", "macros", "time", "io-util", "net"] }`, `rustls = { version = "0.23", default-features = false, features = ["ring", "std", "tls12"] }`, `tokio-rustls = { version = "0.26", default-features = false, features = ["ring", "tls12"] }`, `webpki-roots = "1"`, `rustls-pemfile = "2"`, `serde = { version = "1", features = ["derive"] }`, `serde_json = "1"`. The bridge must be fully self-contained: no local `tailscale` daemon, `tailscale` CLI, TUN device, root, or system VPN may be required.
- Produces in `src/lib.rs`:
  ```rust
  pub const MAX_AGENT_MESSAGE: usize = 4096;
  #[derive(Debug)] pub enum BridgeError { Io(std::io::Error), InvalidFrame(&'static str), InvalidResponse(&'static str), Http(&'static str), Tls(String), Usage(String), Discovery(String), Tailnet(String) }
  #[derive(Debug, Clone, PartialEq, Eq)] pub struct DiscoveredPeer { pub dns_name: String, pub host_name: String, pub ipv4: Option<String>, pub ipv6: Option<String>, pub online: bool }
  pub fn select_mira_peer(peers: &[DiscoveredPeer], name: &str) -> Result<DiscoveredPeer, BridgeError>;
  pub async fn discover_mira_on_device(device: &tailscale::Device, name: &str) -> Result<DiscoveredPeer, BridgeError>;
  pub fn build_status_request(host: &str) -> Vec<u8>;
  pub fn parse_status_response(raw: &[u8]) -> Result<(u16, String), BridgeError>;
  pub fn read_exact<R: std::io::Read>(reader: &mut R, buf: &mut [u8]) -> Result<(), BridgeError>;
  pub fn read_agent_frame<R: std::io::Read>(reader: &mut R) -> Result<Vec<u8>, BridgeError>;
  pub fn validate_agent_response(data: &[u8]) -> Result<Vec<u8>, BridgeError>;
  pub fn make_headers(host: &str, length: usize) -> String;
  pub fn build_http_request(host: &str, frame: &[u8]) -> Vec<u8>;
  pub fn parse_http_response(raw: &[u8]) -> Result<Vec<u8>, BridgeError>;
  pub trait AgentTransport { fn exchange(&self, host: &str, port: u16, frame: &[u8], timeout: std::time::Duration) -> Result<Vec<u8>, BridgeError>; }
  pub struct HttpsTransport { /* Arc<rustls::ClientConfig>, tailscale::Device, tokio::runtime::Handle */ }
  impl AgentTransport for HttpsTransport;
  pub fn post_agent_frame_via<T: AgentTransport>(transport: &T, host: &str, port: u16, frame: &[u8], timeout: std::time::Duration) -> Result<Vec<u8>, BridgeError>;
  pub fn serve_local_socket(sock_path: &str, host: &str, port: u16, transport: std::sync::Arc<dyn AgentTransport + Send + Sync>, timeout: std::time::Duration) -> Result<(), BridgeError>;
  ```
- `read_agent_frame` reads a 4-byte big-endian length, rejects `length == 0` and `4 + length > MAX_AGENT_MESSAGE`, propagates unexpected EOF as `InvalidFrame("truncated")`, and returns the full `length_prefix + body`. `validate_agent_response` requires `len >= 5`, prefix equals `len(data) - 4`, total `<= MAX_AGENT_MESSAGE`, and returns owned data. `make_headers` emits `Host: {host}\r\nContent-Type: application/octet-stream\r\nX-MIRA-Request: 1\r\nContent-Length: {length}\r\nConnection: close\r\n`; `build_http_request` prepends `POST /api/agent/request HTTP/1.1\r\n` and terminates headers with `\r\n` before the body. `parse_http_response` splits at `\r\n\r\n`, parses status line (requires HTTP status 200), lowercases header names, requires content type media type `application/octet-stream` (parameters allowed), rejects oversize/mismatched Content-Length or truncated body, and validates the body via `validate_agent_response`.
- `HttpsTransport` builds a `rustls::RootCertStore` from `webpki_roots::TLS_SERVER_ROOTS` plus any PEM certs loaded by the CLI `--cafile` (using `rustls_pemfile::certs`), builds `rustls::ClientConfig::builder().with_root_certificates(roots).with_no_client_auth()`, and holds a `tailscale::Device` clone plus a `tokio::runtime::Handle`. For each request it resolves the target tailnet IP (or explicit `--ip` override), calls `tokio::time::timeout(timeout, device.tcp_connect(SocketAddr::new(ip, port)))` through the in-process userspace netstack, wraps the async stream with `tokio_rustls::TlsConnector` using `ServerName::try_from(host).to_owned()`, writes `build_http_request`, reads response bounded to header+`MAX_AGENT_MESSAGE` bytes, and parses it. All blocking use goes through `Handle::block_on` from non-runtime local-socket threads. Certificate and hostname verification always stay enabled; no root/system-VPN/insecure fallback. Add the equivalent verified TLS `GET /api/status` helper over `Device::tcp_connect` with the same cert/timeout/port rules.
- `select_mira_peer` trims trailing DNS dots and selects online peers whose `DNSName` first label or `HostName` equals `name` (default `mira-one`; exact DNS-name match preferred), returns the unique match as `DiscoveredPeer`, and returns `BridgeError::Discovery` for no match/multiple matches (suggesting `--host`). `discover_mira_on_device` queries the in-process `tailscale::Device` (`peer_by_name(name)` / available peer enumeration) and converts matching online peer info (DNS name, hostname, tailnet IPv4/IPv6) to `DiscoveredPeer`; it returns `Discovery` when no unique online peer is found and `Tailnet` when the device is not ready/authorized. Tests feed `DiscoveredPeer` lists covering unique match, offline ignored, two matches rejected, no match rejected, trailing dot/IPv4+IPv6 extraction.
- `status` handling in `src/main.rs`: initialize the in-process `tailscale::Device` from `tailscale::Config` (`control_server_url` from `--control-url`/`TS_CONTROL_URL`, key state loaded via `default_with_key_file` from `--state-file`, optional auth key from `--auth-key-file`/`TS_AUTHKEY`, `requested_hostname`, `ephemeral`), resolve target via `--host` or `discover_mira_on_device(name)` (when `--host` is set, use explicit `--ip` or resolve a tailnet IP from the device peers), print `Discovered <dns_name> host=<host_name> ipv4=<...> ipv6=<...> online=<...>` when discovered, then perform verified `GET /api/status` over `Device::tcp_connect`, require HTTP success (2xx), print status code and body; `--json` prints machine-readable discovery + status body. Test `build_status_request`/`parse_status_response` rejects non-2xx, mismatch content-length, truncated body, and accepts JSON body; status path does not create a Unix socket or contact `/api/agent/request`.
- `serve_local_socket`: refuses an existing non-socket path, unlinks a stale socket, binds `UnixListener`, sets permissions `0o600` (`PermissionsExt::mode`), accepts connections and handles each on a thread. An `Arc<Mutex<()>>` serializes calls to `post_agent_frame_via`; each client loops reading frames and writing validated response bytes, closing on EOF/error; errors log to stderr without secrets. An RAII guard unlinks the socket on normal exit; CLI handles Ctrl-C/SIGTERM cleanup where practical without adding a runtime dependency.
- CLI in `src/main.rs`: optional subcommand `serve` (default) or `status`; `--host` optional (auto-discover via in-process `tailscale::Device` when omitted, override for manual/staging), `--name` default `mira-one`, `--control-url` optional fallback to `TS_CONTROL_URL`, `--state-file` default `~/Library/Application Support/Signet One/tsrs_keys.json` on macOS (`~/.local/state/signet-one/tsrs_keys.json` on non-macOS; mode 0600, parent created), `--auth-key-file` optional (falls back to `TS_AUTHKEY`; never logged), `--port` default 443, `--sock` default `~/Library/Application Support/Signet One/ssh-agent.sock` on macOS (`/tmp/mira-agent.sock` on non-macOS; explicit override supported), `--cafile <pem>` optional, `--askpass <path>` optional helper override (default: bundled `MiraAskpass` next to the bridge/app), `--timeout` default 45 (seconds, parse as `f64`, must be > 0), `--json` for `status`. Hand-roll argument parsing (no clap dependency) and reject unknown/missing options with usage text. On startup in `serve`, log resolved host/DNS name and control URL (never auth key); status does not require `--sock`. Missing control URL/auth for a new node fails with a clear usage/tailnet error, never a system-VPN fallback. On each local agent interaction, `serve` lazily spawns/reuses the askpass helper process and feeds it phase/status lines over pipes (no duplicate windows; helper is not used by `status`); missing helper logs a clear non-fatal warning and agent operations continue.
- macOS-first-class requirements: native macOS build/run path (Apple Silicon primary), macOS default state/socket paths under `~/Library/Application Support/Signet One/` with overrides, launch script/app-bundle packaging, clear setup docs requiring no Homebrew/system `tailscale`/VPN profile/root, and tests for path defaults/platform-gated behavior.
- Askpass prompt particle-mirror UI requirements: the user's "askpass prompt" means the minimal native macOS UI shown/updated upon every agent interaction, not a password/PIN prompt. Deliberately one reusable 240×240 circular particle surface + one short status line/cancel control (no settings, no secret logging, no duplicate windows, no PIN entry because device signing is touch-only `uv=false`). It emulates the device's particle UI using the same generated state descriptor metadata (glyph mask, palette, background, motion, transition) and maps bridge lifecycle events to phases: interaction/list/sign-request -> `AGENT_WAIT_KEY`/`AGENT_WAIT_TOUCH` (depending on whether the key/response is expected), successful signature -> `AGENT_SIGNED`, failure/timeout -> `AGENT_ERROR`, idle -> `ONLINE`/`IDLE`. Add pure phase-mapping/generation tests; UI must never log or echo secrets. Every local agent interaction shows the prompt; it is not a separate always-on dashboard unless the user explicitly keeps it open.
- [ ] **Step 1: Write Rust unit tests in `src/lib.rs` (`#[cfg(test)] mod tests`)**:
  - frame roundtrip, reject zero/oversize/truncated reads; response validation rejects wrong prefix, empty, and oversize.
  - `make_headers`/`build_http_request` assertions for exact path, headers, body, and `Content-Length`.
  - `parse_http_response` accepts `200` + octet-stream + valid body, rejects `403`, `application/json`, oversized/mismatched `Content-Length`, missing body terminator; header names case-insensitive.
  - mock `AgentTransport` records host/port/frame/timeout and returns valid/invalid/oversized responses; verify `post_agent_frame_via` validates input before calling and output after.
  - Unix socket permission/path-refusal test in a temp directory (cfg unix): create listener, check mode `0o600`, refuse regular file path.
  - Peer selection tests (unique online `mira-one` peer with trailing-dot DNSName + IPv4/IPv6, offline ignored, ambiguous error, no match error) and status request/response parser tests (`GET /api/status` path, 200 JSON accepted, non-2xx/truncated/mismatched length rejected).
  - Embedded tailnet setup tests verify `Config` construction maps CLI/env values (`--control-url`/`TS_CONTROL_URL`, state file, optional auth key file, hostname, ephemeral) without ever logging the auth key, and that a missing control URL fails clearly rather than falling back to a system tailnet/CLI.
  - Askpass phase-mapping/control tests verify list/sign/error/timeout events map to `AGENT_WAIT_KEY`/`AGENT_WAIT_TOUCH`/`AGENT_SIGNED`/`AGENT_ERROR`/`IDLE`, helper process lines never include secrets or PINs, and missing helper degrades gracefully; generated Swift state metadata is checked against the checked-in snapshot (`tools/askpass_metadata/`) on Linux via `python3 tools/gen_askpass_states.py --check` in the standalone repository.
- [ ] **Step 2: Run `(cd /workspace/signet-bridge && cargo test --manifest-path tools/mira_ssh_agent_bridge/Cargo.toml)`; verify failure missing crate.**
- [ ] **Step 3: Implement `Cargo.toml`, `src/lib.rs`, `src/main.rs` plus `tools/mira_askpass` Swift/AppKit minimal helper and generated state metadata/check script in `signet-bridge`.** Keep firmware `scripts/fw_test.sh` running only firmware C tests and `tools/gen_glyphs.py --check`; run bridge tests and `tools/gen_askpass_states.py --check` separately in `signet-bridge`.
- [ ] **Step 4: Run `make fw-test` in firmware and `(cd /workspace/signet-bridge && cargo test --quiet --manifest-path tools/mira_ssh_agent_bridge/Cargo.toml && python3 tools/gen_askpass_states.py --check)`; verify all C, firmware glyph, metadata, and standalone Rust tests pass.**
- [ ] **Step 5: Commit** in `signet-bridge`: `git add tools/mira_ssh_agent_bridge tools/mira_askpass tools/askpass_metadata tools/gen_askpass_states.py README.md .gitignore && git commit -m "feat: import Signet One SSH-agent bridge and askpass UI"` (never commit build artifacts or secrets).

---

### Task 8: Hardware integration, display/memory verification, and tracker update

**Files:**
- Modify: `/workspace/MIRA_IPV6_TEST_TRACKER.md` (append T52+ entries)
- Modify if verification uncovers issues: source files from Tasks 1-7; fix with tests and document in plan/spec if a hardware limitation is confirmed (e.g., PIN-required credential management).

**Interfaces:**
- Consumes: built firmware from Tasks 1-7, staging cert/tailnet environment (or temporary ThinkPad AP if target `Cyberkommune` IPv6 is unavailable), YubiKey FIDO2 with a pre-provisioned resident `ssh:` key, USB-C OTG power path with 5 V VBUS.
- Produces: verified list/sign flow, display states, memory measurements, and tracker records; no new public APIs unless a hardware fix requires one.

- [ ] **Step 1: Run `make fw-test` and `make fw-build`; verify clean pass and binary size `<= 0x1F0000`.**
- [ ] **Step 2: Prepare hardware**: connect YubiKey through powered USB-C OTG adapter/splitter on ESP32-S3 USB-C (GPIO19/20, 5 V VBUS verified); note native USB Serial/JTAG application console is disabled by `CONFIG_ESP_CONSOLE_SECONDARY_NONE`; capture logs via UART pads if available; flash target with OTA-compatible layout from UI+OTA Task 5 migration (bootloader `0x0`, partition table `0x8000`, app `0x20000`; preserve NVS `0x9000/0x6000`).
- [ ] **Step 3: Provision test key** on laptop: `ssh-keygen -t ed25519-sk -O resident -O application=ssh:` (touch/PIN as required by key), verify `ssh-keygen -K`; never commit key files/PINs.
- [ ] **Step 4: End-to-end through bridge**: on a host with **no system Tailscale/VPN**, staging cert trust (`--cafile` if needed), and a Headscale pre-auth key/control URL/state file, confirm the in-process `tailscale::Device` authorizes and lists peers; from `/workspace/signet-bridge` run `cargo run --manifest-path tools/mira_ssh_agent_bridge/Cargo.toml -- status --name mira-one --control-url <headscale> --state-file <path> --auth-key-file <path> --cafile <staging-root>` and verify auto-discovered peer details + MIRA `/api/status` JSON without any `tailscale` CLI/daemon; run `cargo run --manifest-path tools/mira_ssh_agent_bridge/Cargo.toml -- serve --name mira-one --sock /tmp/mira-agent.sock --cafile <staging-root> ...` and verify `SSH_AUTH_SOCK=/tmp/mira-agent.sock ssh-add -L` lists the resident `sk-ssh-ed25519@openssh.com` identity; perform `ssh-add -T <pubkey>` or `ssh -o IdentitiesOnly=yes ...` signing requiring physical touch; verify signature succeeds only after touch. On macOS, from `/workspace/signet-bridge` also build/run the native app/launch script (`tools/mira_ssh_agent_bridge/scripts/run_macos.sh` or the `build_app.sh` + `build_macos_bundle.sh` bundles) with `SSH_AUTH_SOCK` set to the default Application Support socket and verify the minimal askpass particle window appears/updates on each agent interaction (list/sign/error) without PIN entry or duplicate windows; if this container lacks Swift/macOS tooling, verify generated metadata (`python3 tools/gen_askpass_states.py --check` in `/workspace/signet-bridge`) + phase mapping on Linux and record the macOS UI runtime check as pending. Verify discovery failure mode when no matching peer exists (clear error, suggest `--host`), and report Headscale v0.30 alpha/custom DERP compatibility or any crate limitation (unstable/unaudited, DERP-relay-only) explicitly in the tracker.
- [ ] **Step 5: Exercise failure paths and display**: no YubiKey -> `WAIT_KEY` + failure, portal `/api/status` still responds; unplug during request -> `ERROR`, busy guard released; touch timeout/cancel -> `ERROR` then returns to `ONLINE`; wrong/unknown key -> failure; malformed/oversized frame -> failure; missing/incorrect `X-MIRA-Request`, wrong content type, non-tailnet source -> rejected; concurrent OTA `/api/ota` + agent request -> one rejected busy; OTA invalid/short upload leaves running slot and releases busy guard; visually verify `AGENT_WAIT_KEY`, `AGENT_WAIT_TOUCH`, `AGENT_SIGNED`, `AGENT_ERROR`, `OTA_UPDATING`, `OTA_SUCCESS`, `OTA_ERROR` glyph/color/motion and network error precedence.
- [ ] **Step 6: Measure memory/stacks**: log free heap/largest contiguous block before/during/after HTTPS agent request and touch wait; log high-water marks for HTTPD, `mira_usb`, and any agent task; confirm no OOM/watchdog and TLS verification still enabled; if tight, reclaim/reduce only based on measured usage (no security disable) and rerun.
- [ ] **Step 7: Document results/limitations** in `/workspace/MIRA_IPV6_TEST_TRACKER.md` T52+ (hardware VBUS/console findings, CM enumeration PIN behavior, bridge/remote commands, staging vs production ACME rate-limit retest due ~2026-12-29 20:51 UTC, memory measurements) and update `docs/superpowers/specs/2026-12-23-yubikey-ssh-agent-ota-design.md` open risks if hardware facts differ; commit any repo doc/firmware fixes (`git add <changed files> && git commit -m "feat(agent): verify YubiKey SSH agent hardware flow"` only if source/docs changed). Never include secrets in tracker/logs/commits.
