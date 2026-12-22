# MicroLink v2.3.0 — MIRA ONE dual-stack and identity patch set

Source: `https://github.com/CamM2325/microlink`, component v2.3.0 (`components/microlink`).
License retained in `LICENSE` (MIT; bundled `wireguard_lwip` BSD-3-Clause).

The upstream client assigns IPv4 tunnel addresses only and gates IPv6 peer
routes on router/exit-node mode. These patches keep IPv4 and dual-stack
working unchanged while allowing IPv6-only control, DERP/STUN and tunnel use,
and add the control-plane identity/DNS hooks needed by MIRA ONE.

## Changed upstream files

- `include/ml_v6_policy.h`, `src/ml_v6_policy.c` (new): address-family policy,
  usable tailnet IPv6 checks, peer allowed-IP construction, dual-stack socket
  family acceptance and the pure `ml_same_user_allowed()` identity helper.
- `include/microlink.h`, `src/microlink.c`: expose peer IPv6 address/flag and
  `microlink_get_vpn_ip6()`.
- `src/ml_wg_mgr.c`: remove the `100.64.0.1` temporary IPv4 address; reject an
  empty address set; only configure IPv4 when assigned; install the IPv6
  tunnel address and peer `/128` routes whenever IPv6 is assigned (not only in
  router/exit-node mode); enable the IPv6 packet filter for normal peers;
  retain NAT66 only for router/exit-node mode; publish peer IPv6 addresses;
  enforce optional same-user filtering on inbound WireGuard packets (strict
  numeric user-ID equality, unknown/tagged peers denied; ACL still applies).
- `src/ml_coord.c`, `src/ml_derp.c`: iterate all `AF_UNSPEC` DNS candidates
  (IPv4 and IPv6) when connecting the control and DERP TCP/TLS sockets,
  instead of using only the first result, so an IPv6-only path works even
  when DNS returns an unroutable A record first.
- `src/ml_stun.c`: resolve both families into the cached primary/fallback
  addresses and send STUN probes on both available families, returning
  success if either family was sent.
- `src/ml_coord.c`: parse node/user identities (`User`, `Node.User`), node FQDN
  (`Node.Name`) and `CertDomains`, refresh the self node during long-poll
  changes, reset identity/FQDN state on release, and do not log the interactive
  login AuthURL (it is a credential shown only through
  `mira_vpn_get_login_url()`/the setup portal). Security hardening: require
  `cJSON_IsString`/array/object types and non-NULL `valuestring` before reading
  control-plane supplied fields (`CertDomains`, `Node.Name`, `Addresses`,
  peer `Name`/`Key`/`DiscoKey`/`Endpoints`, `KeyExpiry`, DERPMap fields,
  patches), clamp port/region numbers, use bounded string copies, and reject
  ambiguous characters (quotes, backslash, angle brackets, backticks, braces,
  pipes) in `AuthURL` in addition to requiring `http(s)://` printable ASCII.
- `src/ml_coord.c`: make the registration response path fit no-PSRAM devices:
  use one 8 KB buffer, decrypt each Noise frame directly into its tail and
  compact stream-1 DATA in place instead of allocating separate 16 KB, 8 KB and
  4 KB buffers (which failed under APSTA + TLS with ~27 KB free heap and broke
  interactive login before `AuthURL` parsing).
- `src/ml_h2.c`: security hardening for HPACK/frame builders: encode lengths
  >= 127 with the RFC 7541 multi-byte integer form, bounds-check every HPACK
  append and the final frame (`9 + hpack_len <= out_size`), reject oversized
  DATA/window/preface/SETTINGS inputs and NULL pointers instead of truncating
  lengths or writing past fixed buffers.
- `include/microlink.h`, `src/microlink.c`, `src/ml_coord.c`: add blocking
  `/machine/set-dns` support (`ML_CMD_SET_DNS`/`COORD_SET_DNS`/
  `microlink_set_dns()`) so the certificate manager can publish
  `_acme-challenge.<fqdn>` TXT records through Headscale/Tailscale. The JSON
  response `{}` is accepted; only an explicit `error`/`Error` field rejects it.
- Known limitation: direct peer-to-peer DISCO/probe endpoints are still IPv4
  only in the vendored fork. On IPv6-only networks control, DERP and the
  WireGuard tunnel (relayed over DERP/TCP/TLS) work; direct UDP peer paths
  fall back to DERP. Full IPv6 direct DISCO/CallMeMaybe/WG endpoint support
  remains a tracked limitation, documented in `firmware/README.md`.

## Verification

`bash scripts/fw_test.sh` and `python3 host_tests/check_v6_source.py`.
These are host-side policy/source checks. Real IPv4-only, dual-stack and
IPv6-only Headscale/Tailscale servers, DERP/STUN, `/machine/set-dns` ACME
DNS-01 issuance, same-user inbound enforcement (including tagged/unknown
peers) and no-PSRAM stability are pending hardware/network tests.
