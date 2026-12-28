#!/usr/bin/env python3
"""Unit tests for firmware release artifact manifest and verification."""
from __future__ import annotations

import json
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import firmware_release as release  # noqa: E402

VERSION = "1.2.3"
MERGED = f"signet_one-{VERSION}.bin"
OTA = f"signet_one-{VERSION}-ota.bin"


class FirmwareReleaseTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.dist = pathlib.Path(self._tmp.name)

    def write_valid(self) -> None:
        (self.dist / MERGED).write_bytes(b"\xe9merged-flash-image")
        (self.dist / OTA).write_bytes(b"\xe9app-only-image")
        release.write_manifest(self.dist, VERSION, MERGED, OTA)

    def assert_invalid(self, message: str) -> None:
        with self.assertRaises(release.ReleaseArtifactError) as raised:
            release.verify_release_artifacts(self.dist, VERSION, MERGED, OTA)
        self.assertIn(message, str(raised.exception))

    def test_write_and_verify_valid_artifacts(self) -> None:
        self.write_valid()
        manifest = json.loads((self.dist / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["version"], VERSION)
        self.assertEqual(manifest["ota"], OTA)
        self.assertEqual(manifest["builds"][0]["chipFamily"], "ESP32-S3")
        self.assertEqual(
            manifest["builds"][0]["parts"],
            [{"path": MERGED, "offset": 0}],
        )
        release.verify_release_artifacts(self.dist, VERSION, MERGED, OTA)

    def test_rejects_wrong_artifact_names(self) -> None:
        self.write_valid()
        with self.assertRaises(release.ReleaseArtifactError):
            release.write_manifest(self.dist, VERSION, "signet_one.bin", OTA)
        with self.assertRaises(release.ReleaseArtifactError):
            release.write_manifest(self.dist, VERSION, MERGED, "signet_one-ota.bin")
        with self.assertRaises(release.ReleaseArtifactError):
            release.verify_release_artifacts(
                self.dist, VERSION, "signet_one.bin", OTA
            )

    def test_rejects_missing_or_empty_artifacts(self) -> None:
        self.write_valid()
        (self.dist / OTA).unlink()
        self.assert_invalid("missing or empty release artifact")
        (self.dist / OTA).write_bytes(b"")
        self.assert_invalid("missing or empty release artifact")
        (self.dist / OTA).write_bytes(b"\xe9app-only-image")
        (self.dist / MERGED).unlink()
        self.assert_invalid("missing or empty release artifact")

    def test_rejects_oversized_ota_image(self) -> None:
        self.write_valid()
        with (self.dist / OTA).open("wb") as handle:
            handle.truncate(release.MAX_OTA_IMAGE_BYTES + 1)
        self.assert_invalid("app slot maximum")

    def test_rejects_merged_image_published_as_ota(self) -> None:
        self.write_valid()
        (self.dist / OTA).write_bytes((self.dist / MERGED).read_bytes())
        self.assert_invalid("app-only image")

    def test_checked_in_version_matches_active_sources(self) -> None:
        version = (ROOT / "version.txt").read_text(encoding="utf-8").strip()
        parts = version.split(".")
        self.assertEqual(len(parts), 3, version)
        self.assertTrue(all(part.isdigit() for part in parts), version)

        self.assertIn(
            f'Signet One {version}',
            (ROOT / "main" / "app_main.c").read_text(encoding="utf-8"),
        )
        self.assertIn(
            f'Signet-One/{version}',
            (ROOT / "components" / "signet_cert" / "src" / "signet_cert.c").read_text(
                encoding="utf-8"
            ),
        )
        self.assertIn(
            f'\\"version\\":\\"{version}\\"',
            (ROOT / "components" / "signet_net" / "src" / "http_portal.c").read_text(
                encoding="utf-8"
            ),
        )
        openapi = json.loads(
            (ROOT / "components" / "signet_web" / "assets" / "openapi.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertEqual(openapi["info"]["version"], version)

    def test_rejects_manifest_contract_mismatches(self) -> None:
        self.write_valid()
        manifest_path = self.dist / "manifest.json"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

        bad = dict(manifest, version="9.9.9")
        manifest_path.write_text(json.dumps(bad), encoding="utf-8")
        self.assert_invalid("manifest version")

        bad = dict(manifest)
        bad.pop("ota")
        manifest_path.write_text(json.dumps(bad), encoding="utf-8")
        self.assert_invalid("manifest ota")

        bad = dict(manifest, name="Other")
        manifest_path.write_text(json.dumps(bad), encoding="utf-8")
        self.assert_invalid("manifest name")

        bad = dict(manifest)
        bad["builds"] = [{"chipFamily": "ESP32", "parts": manifest["builds"][0]["parts"]}]
        manifest_path.write_text(json.dumps(bad), encoding="utf-8")
        self.assert_invalid("chipFamily")

        bad = dict(manifest)
        bad["builds"] = [{
            "chipFamily": "ESP32-S3",
            "parts": [{"path": MERGED, "offset": 0x10000}],
        }]
        manifest_path.write_text(json.dumps(bad), encoding="utf-8")
        self.assert_invalid("manifest parts")


if __name__ == "__main__":
    unittest.main()
