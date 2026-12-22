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


if __name__ == "__main__":
    try:
        test_patched_vpn_sources_do_not_require_ipv4()
    except AssertionError as exc:
        raise SystemExit(f"FAIL: {exc}")
    print("OK: vendored MicroLink dual-stack/IPv6-only source audit")
