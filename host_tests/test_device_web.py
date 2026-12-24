#!/usr/bin/env python3
"""Host-side unit tests for tools/device_web.py (stdlib only)."""
from __future__ import annotations

import argparse
import contextlib
import io
import json
import pathlib
import sys
import tempfile
import unittest
import urllib.error
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import device_web as dw  # noqa: E402


class FakeResponse:
    def __init__(self, body=b"", headers=None):
        self._body = body
        self.headers = headers or {}

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        return False

    def read(self):
        return self._body


class RecordingOpener:
    def __init__(self, response):
        self.response = response
        self.calls = []

    def open(self, req, timeout=None):
        self.calls.append((req, timeout))
        if isinstance(self.response, BaseException):
            raise self.response
        return self.response


class BrokenStdout:
    def write(self, _text):
        raise BrokenPipeError()

    def flush(self):
        pass


class DeviceWebTests(unittest.TestCase):
    def test_uint32_arg_and_positive_float(self):
        for text, expected in (("0", 0), ("42", 42), ("0007", 7),
                               ("4294967295", 0xFFFFFFFF)):
            self.assertEqual(dw.uint32_arg(text), expected)
        for bad in ("", "-1", "+1", "1.0", " 1", "1 ", "4294967296",
                    "abc", "0x10", "\u0661"):
            with self.subTest(bad=bad):
                with self.assertRaises(argparse.ArgumentTypeError):
                    dw.uint32_arg(bad)
        with self.assertRaises(argparse.ArgumentTypeError):
            dw.uint32_arg(None)

        self.assertEqual(dw.positive_float("0.75"), 0.75)
        self.assertEqual(dw.positive_float("1e-2"), 0.01)
        for bad in ("0", "-1", "nan", "inf", "abc"):
            with self.subTest(bad=bad):
                with self.assertRaises(argparse.ArgumentTypeError):
                    dw.positive_float(bad)

    def test_parse_header_u32(self):
        for text, expected in (("0", 0), (" 42\t", 42),
                               ("4294967295", 0xFFFFFFFF)):
            self.assertEqual(dw.parse_header_u32(text), expected)
        for bad in (None, "", " ", "-1", "+1", "4294967296", "12x",
                    "\u0661"):
            with self.subTest(bad=bad):
                self.assertIsNone(dw.parse_header_u32(bad))

    def test_normalize_base(self):
        self.assertEqual(dw.normalize_base("http://192.168.4.1"),
                         "http://192.168.4.1")
        self.assertEqual(dw.normalize_base("https://device.example/"),
                         "https://device.example")
        self.assertEqual(dw.normalize_base("https://device.example:8443/base/"),
                         "https://device.example:8443/base")
        for bad in ("ftp://device.example", "http://", "/relative", "",
                    "http://device.example?x=1", "http://device.example#frag"):
            with self.subTest(bad=bad):
                self.assertIsNone(dw.normalize_base(bad))

    def test_cursor_and_backoff_helpers(self):
        self.assertFalse(dw.cursor_moved_backwards(None, 1))
        self.assertFalse(dw.cursor_moved_backwards(5, 5))
        self.assertTrue(dw.cursor_moved_backwards(5, 4))
        self.assertFalse(dw.cursor_moved_backwards(4, 5))
        self.assertTrue(dw.cursor_moved_backwards(0, 0xFFFFFFFF))
        self.assertFalse(dw.cursor_moved_backwards(0xFFFFFFFF, 0))

        self.assertEqual(dw.next_backoff(0.75, 0.75), 1.5)
        self.assertEqual(dw.next_backoff(4.0, 0.75), 5.0)
        self.assertEqual(dw.next_backoff(5.0, 0.75), 5.0)
        self.assertEqual(dw.next_backoff(0.1, 0.75), 0.75)

    def test_decode_json_text(self):
        self.assertEqual(dw.decode_json_text(b'{"a":1}'),
                         json.dumps({"a": 1}, indent=2))
        self.assertEqual(dw.decode_json_text(b"plain text\n\n"), "plain text")

    def test_fetch_console_request_and_headers(self):
        opener = RecordingOpener(FakeResponse(
            b"line\n",
            {"X-Signet-Console-Cursor": " 17 ",
             "X-Signet-Console-Dropped": "5"},
        ))
        text, cursor, dropped = dw.fetch_console(opener, "http://dev", 12)
        self.assertEqual(text, "line\n")
        self.assertEqual(cursor, 17)
        self.assertEqual(dropped, 5)
        (req, timeout), = opener.calls
        self.assertEqual(req.full_url, "http://dev/api/console?after=12")
        self.assertEqual(req.get_method(), "GET")
        self.assertEqual(timeout, dw.GET_TIMEOUT)
        headers = {k.lower(): v for k, v in req.headers.items()}
        self.assertEqual(headers["user-agent"], "signet-device-web/1")

        opener = RecordingOpener(FakeResponse(b"snap", {}))
        text, cursor, dropped = dw.fetch_console(opener, "http://dev", None)
        self.assertEqual(text, "snap")
        self.assertIsNone(cursor)
        self.assertIsNone(dropped)
        self.assertEqual(opener.calls[0][0].full_url,
                         "http://dev/api/console")

    def test_cmd_console_output_and_broken_pipe(self):
        out = io.StringIO()
        with mock.patch.object(dw, "fetch_console", return_value=("log\n", 4, 0)):
            with contextlib.redirect_stdout(out):
                self.assertEqual(dw.cmd_console(object(), "http://dev", None), 0)
        self.assertEqual(out.getvalue(), "log\n")

        broken = BrokenStdout()
        with mock.patch.object(dw, "fetch_console", return_value=("log\n", 4, 0)):
            with mock.patch.object(sys, "stdout", broken):
                with mock.patch.object(dw, "silence_stdout") as silence:
                    self.assertEqual(dw.cmd_console(object(), "http://dev", None), 0)
                    silence.assert_called_once()

    def test_cmd_console_follow_backoff_cursor_and_broken_pipe(self):
        http_503 = urllib.error.HTTPError(
            "http://dev/api/console", 503, "Service Unavailable", {},
            io.BytesIO(b"busy"))
        side_effect = [
            http_503,
            urllib.error.URLError("down"),
            ("one\n", 6, 2),
            ("two\n", 3, 0),
            KeyboardInterrupt(),
        ]
        sleeps = []
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(dw, "fetch_console", side_effect=side_effect) as fetch:
            with mock.patch.object(dw.time, "sleep", side_effect=sleeps.append):
                with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                    rc = dw.cmd_console_follow(object(), "http://dev", 1, 0.5)
        self.assertEqual(rc, 130)
        self.assertEqual(sleeps, [0.5, 1.0, 0.5, 0.5])
        self.assertEqual(out.getvalue(), "one\ntwo\n")
        self.assertIn("console server error", err.getvalue())
        self.assertIn("2 console bytes were dropped", err.getvalue())
        self.assertIn("cursor moved backwards", err.getvalue())
        self.assertIn("console unavailable", err.getvalue())
        self.assertEqual([c.args[2] for c in fetch.call_args_list], [1, 1, 1, 6, 3])

        broken = BrokenStdout()
        with mock.patch.object(dw, "fetch_console", return_value=("line\n", 5, 0)):
            with mock.patch.object(sys, "stdout", broken):
                with mock.patch.object(dw, "silence_stdout") as silence:
                    rc = dw.cmd_console_follow(object(), "http://dev", None, 0.5)
                    self.assertEqual(rc, 0)
                    silence.assert_called_once()

        http_400 = urllib.error.HTTPError(
            "http://dev/api/console", 400, "Bad Request", {},
            io.BytesIO(b'{"error":"invalid cursor"}'))
        err = io.StringIO()
        with mock.patch.object(dw, "fetch_console", side_effect=http_400):
            with contextlib.redirect_stderr(err):
                self.assertEqual(
                    dw.cmd_console_follow(object(), "http://dev", None, 0.5), 1)
        self.assertIn("HTTP 400", err.getvalue())

    def test_cmd_ota_uploads_exact_app_image(self):
        body = b"\xe9app-image-bytes"
        with tempfile.TemporaryDirectory() as tmp:
            image = pathlib.Path(tmp) / "signet_one.bin"
            image.write_bytes(body)
            opener = RecordingOpener(FakeResponse(b'{"ok":true}'))
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = dw.cmd_ota(opener, "http://dev", str(image))
        self.assertEqual(rc, 0)
        self.assertEqual(json.loads(out.getvalue()), {"ok": True})
        (req, timeout), = opener.calls
        self.assertEqual(req.full_url, "http://dev/api/ota")
        self.assertEqual(req.get_method(), "POST")
        self.assertEqual(req.data, body)
        self.assertEqual(timeout, dw.OTA_TIMEOUT)
        headers = {k.lower(): v for k, v in req.headers.items()}
        self.assertEqual(headers["content-type"], "application/octet-stream")
        self.assertEqual(headers["content-length"], str(len(body)))
        self.assertEqual(headers["x-signet-request"], "1")
        self.assertEqual(headers["x-mira-request"], "1")

        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = dw.cmd_ota(RecordingOpener(FakeResponse()), "http://dev",
                            "/nonexistent/signet_one.bin")
        self.assertEqual(rc, 1)
        self.assertIn("cannot read image", err.getvalue())

    def test_ota_help_warns_app_image_only(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            with self.assertRaises(SystemExit) as raised:
                dw.main(["ota", "--help"])
        self.assertEqual(raised.exception.code, 0)
        help_text = out.getvalue()
        self.assertIn("app image only", help_text)
        self.assertIn("not the merged", help_text)
        self.assertIn("build/signet_one.bin", help_text)

    def test_main_rejects_invalid_base(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as raised:
                dw.main(["--base", "ftp://device", "status"])
        self.assertEqual(raised.exception.code, 2)
        self.assertIn("http:// or https://", err.getvalue())


if __name__ == "__main__":
    unittest.main()
