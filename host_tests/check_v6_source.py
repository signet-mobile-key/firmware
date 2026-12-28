#!/usr/bin/env python3
"""Source audit for the vendored Microlink dual-stack/IPv6-only patches."""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
COMP = ROOT / "components" / "microlink_v6"


def _read(rel):
    return (COMP / rel).read_text()


def test_patched_vpn_sources_do_not_require_ipv4():
    wg = _read("src/ml_wg_mgr.c")
    assert "100.64.0.1" not in wg, "ml_wg_mgr.c still has the IPv4-only temporary address"
    assert "if (!v6fwd_active(ml) || !p->has_ip6" not in wg, "IPv6 peer route is gated on router mode"
    assert "#ifdef CONFIG_ML_ROUTER_IPV6\n    if (!ml->has_vpn_ip6 || !p->has_ip6" not in wg, (
        "IPv6 peer WireGuard allowed-IP sync is gated on router mode"
    )
    assert "static void wg_peer_sync_ip6" in wg
    assert "#if LWIP_IPV6\n    if (p->wg_peer_index < 0 || !ml->wg_netif) return;" in wg, (
        "IPv6 peer WireGuard allowed-IP sync must compile whenever LWIP_IPV6 is enabled"
    )
    assert "ml_addr_usable_v6(p->vpn_ip6)" in wg, (
        "IPv6 peer allowed-IP sync must reject unusable addresses"
    )
    assert "wireguardif_remove_allowed_ip(" in wg, (
        "IPv6 peer allowed-IP sync must remove stale addresses"
    )
    assert "if (ml->vpn_ip == 0 && !ml->has_vpn_ip6)" in wg, "WG init must reject an empty address set"
    assert "ctx.ip6 = ml->has_vpn_ip6" in wg, "WG netif does not install IPv6 for normal peers"
    assert "if (v6) {\n            ml_filter_set_local6" in wg, "IPv6 filter is not enabled for normal peers"
    assert "ml->wg_netif && ml->vpn_ip != 0" in wg, "IPv4 netif update must be conditional"
    coord = _read("src/ml_coord.c")
    derp = _read("src/ml_derp.c")
    stun = _read("src/ml_stun.c")
    assert ".ai_family = AF_UNSPEC" in coord and "ai_family = AF_INET;" not in coord
    assert ".ai_family = AF_UNSPEC" in derp and "ai_family = AF_INET;" not in derp
    assert coord.count("ai_family") > 0 and derp.count("ai_family") > 0
    assert "AF_INET6" in stun and "AF_INET" in stun
    hdr = _read("include/microlink.h")
    assert "microlink_get_vpn_ip6" in hdr and "vpn_ip6[16]" in hdr


def test_control_parser_and_hpack_hardening():
    coord = _read("src/ml_coord.c")
    h2 = _read("src/ml_h2.c")
    # Untrusted control-plane JSON must be type-checked before dereferencing.
    assert "cJSON_IsString(first_domain)" in coord, "CertDomains[0] is not type-checked"
    assert "cJSON_IsString(rcode)" in coord, "DERPMap RegionCode is not type-checked"
    assert "cJSON_IsString(hn)" in coord, "DERPMap HostName is not type-checked"
    assert "cJSON_GetArrayItem(addresses, 0)->valuestring" not in coord, (
        "Addresses[0] is dereferenced without cJSON_IsString"
    )
    assert "case '>':" in coord and "case '}':" in coord, "AuthURL character filter missing"
    # HPACK length encoding and frame bounds.
    assert "static int hpack_literal_indexed(uint8_t *out, size_t out_size," in h2
    assert "out_size < 2" in h2
    assert "vlen > out_size - pos" in h2
    assert "hpack_len > 256 || (size_t)hpack_len > out_size - 9" in h2
    assert "size_t vlen = strlen(value);\n    out[pos++] = (uint8_t)vlen;" not in h2, (
        "HPACK literal length is still truncated to one byte"
    )


if __name__ == "__main__":
    try:
        test_patched_vpn_sources_do_not_require_ipv4()
        test_control_parser_and_hpack_hardening()
    except AssertionError as exc:
        raise SystemExit(f"FAIL: {exc}")
    print("OK: vendored MicroLink dual-stack/IPv6-only and parser hardening audit")
