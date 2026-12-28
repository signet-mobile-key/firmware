#!/usr/bin/env python3
"""Generate and verify Signet One firmware release artifacts (stdlib only)."""
from __future__ import annotations

import argparse
import json
import pathlib
import sys

MAX_OTA_IMAGE_BYTES = 0x1F0000


class ReleaseArtifactError(ValueError):
    pass


def artifact_names(version: str) -> tuple[str, str]:
    return f"signet_one-{version}.bin", f"signet_one-{version}-ota.bin"


def write_manifest(
    dist_dir: pathlib.Path,
    version: str,
    merged_name: str,
    ota_name: str,
) -> pathlib.Path:
    expected_merged, expected_ota = artifact_names(version)
    if merged_name != expected_merged:
        raise ReleaseArtifactError(
            f"merged image name must be {expected_merged!r}, got {merged_name!r}"
        )
    if ota_name != expected_ota:
        raise ReleaseArtifactError(
            f"OTA image name must be {expected_ota!r}, got {ota_name!r}"
        )
    dist_dir.mkdir(parents=True, exist_ok=True)
    manifest = {
        "name": "Signet One",
        "version": version,
        "new_install_prompt_erase": True,
        "ota": ota_name,
        "builds": [
            {
                "chipFamily": "ESP32-S3",
                "parts": [{"path": merged_name, "offset": 0}],
            }
        ],
    }
    manifest_path = dist_dir / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest_path


def verify_release_artifacts(
    dist_dir: pathlib.Path,
    version: str,
    merged_name: str,
    ota_name: str,
) -> None:
    expected_merged, expected_ota = artifact_names(version)
    if merged_name != expected_merged:
        raise ReleaseArtifactError(
            f"merged image name must be {expected_merged!r}, got {merged_name!r}"
        )
    if ota_name != expected_ota:
        raise ReleaseArtifactError(
            f"OTA image name must be {expected_ota!r}, got {ota_name!r}"
        )

    manifest_path = dist_dir / "manifest.json"
    merged_path = dist_dir / merged_name
    ota_path = dist_dir / ota_name
    for label, path in (
        ("manifest.json", manifest_path),
        (merged_name, merged_path),
        (ota_name, ota_path),
    ):
        if not path.is_file() or path.stat().st_size == 0:
            raise ReleaseArtifactError(f"missing or empty release artifact: {label}")

    ota_size = ota_path.stat().st_size
    if ota_size > MAX_OTA_IMAGE_BYTES:
        raise ReleaseArtifactError(
            f"OTA image is {ota_size} bytes; app slot maximum is {MAX_OTA_IMAGE_BYTES}"
        )
    if merged_path.read_bytes() == ota_path.read_bytes():
        raise ReleaseArtifactError(
            "OTA image must be the app-only image, not the merged flash image"
        )

    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise ReleaseArtifactError(f"manifest.json is not valid JSON: {exc}") from None
    if not isinstance(manifest, dict):
        raise ReleaseArtifactError("manifest.json root must be an object")
    if manifest.get("name") != "Signet One":
        raise ReleaseArtifactError("manifest name must be Signet One")
    if str(manifest.get("version")) != version:
        raise ReleaseArtifactError(
            f"manifest version {manifest.get('version')!r} must be {version!r}"
        )
    if manifest.get("ota") != ota_name:
        raise ReleaseArtifactError(
            f"manifest ota {manifest.get('ota')!r} must name {ota_name!r}"
        )
    builds = manifest.get("builds")
    if not isinstance(builds, list) or not builds:
        raise ReleaseArtifactError("manifest has no builds")
    build = builds[0]
    if not isinstance(build, dict):
        raise ReleaseArtifactError("manifest build must be an object")
    if build.get("chipFamily") != "ESP32-S3":
        raise ReleaseArtifactError(
            f"manifest chipFamily must be ESP32-S3, got {build.get('chipFamily')!r}"
        )
    if build.get("parts") != [{"path": merged_name, "offset": 0}]:
        raise ReleaseArtifactError(
            f"manifest parts must be [{{'path': {merged_name!r}, 'offset': 0}}], "
            f"got {build.get('parts')!r}"
        )


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    for name, help_text in (
        ("write-manifest", "write the ESP Web Tools/companion release manifest"),
        ("verify", "verify merged, OTA, and manifest release artifacts"),
    ):
        sub = subparsers.add_parser(name, help=help_text)
        sub.add_argument("dist_dir", type=pathlib.Path)
        sub.add_argument("version")
        sub.add_argument("merged_name")
        sub.add_argument("ota_name")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = _build_parser().parse_args(argv)
    try:
        if args.command == "write-manifest":
            write_manifest(args.dist_dir, args.version, args.merged_name, args.ota_name)
        else:
            verify_release_artifacts(
                args.dist_dir, args.version, args.merged_name, args.ota_name
            )
    except ReleaseArtifactError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    if args.command == "verify":
        print(
            f"Verified {args.merged_name}, {args.ota_name}, and manifest.json "
            "(ESP32-S3, merged offset 0)"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
