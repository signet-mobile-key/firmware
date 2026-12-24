#!/usr/bin/env python3
"""Status, serial console and OTA helper for Signet One over HTTP/HTTPS.

Stdlib only. TLS certificate and hostname verification stay enabled; use
--cafile PATH for a private CA instead of disabling verification.
"""

import argparse
import json
import math
import os
import ssl
import sys
import time
import urllib.error
import urllib.request
from urllib.parse import urlparse

DEFAULT_BASE = "http://192.168.4.1"
GET_TIMEOUT = 20
OTA_TIMEOUT = 300
DEFAULT_INTERVAL = 0.75
MAX_BACKOFF = 5.0


def uint32_arg(text):
    if not isinstance(text, str) or not text or not text.isascii() or not text.isdigit():
        raise argparse.ArgumentTypeError("must be a decimal uint32")
    value = int(text, 10)
    if value > 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("must fit in uint32")
    return value


def positive_float(text):
    try:
        value = float(text)
    except ValueError:
        raise argparse.ArgumentTypeError("must be a number")
    if not math.isfinite(value) or value <= 0:
        raise argparse.ArgumentTypeError("must be greater than zero")
    return value


def parse_header_u32(value):
    if value is None:
        return None
    value = value.strip()
    if not value or not value.isascii() or not value.isdigit():
        return None
    number = int(value, 10)
    if number > 0xFFFFFFFF:
        return None
    return number


def normalize_base(base):
    parsed = urlparse(base)
    if parsed.scheme.lower() not in ("http", "https") or not parsed.netloc:
        return None
    if parsed.query or parsed.fragment:
        return None
    return base.rstrip("/")


def make_opener(cafile):
    context = ssl.create_default_context(cafile=cafile) if cafile else ssl.create_default_context()
    return urllib.request.build_opener(urllib.request.HTTPSHandler(context=context))


def do_request(opener, url, method="GET", data=None, headers=None, timeout=GET_TIMEOUT):
    req = urllib.request.Request(url, data=data, method=method)
    req.add_header("User-Agent", "signet-device-web/1")
    for name, value in (headers or {}).items():
        req.add_header(name, value)
    return opener.open(req, timeout=timeout)


def cursor_moved_backwards(previous, current):
    if previous is None or current == previous:
        return False
    return ((previous - current) & 0xFFFFFFFF) < 0x80000000


def next_backoff(delay, interval):
    return min(max(delay * 2, interval), MAX_BACKOFF)


def silence_stdout():
    """Redirect stdout to /dev/null after the consumer closes the pipe."""
    try:
        devnull = os.open(os.devnull, os.O_WRONLY)
        try:
            os.dup2(devnull, sys.stdout.fileno())
        finally:
            os.close(devnull)
    except (OSError, ValueError, AttributeError):
        pass


def write_stdout(text):
    if not text:
        return True
    try:
        sys.stdout.write(text)
        sys.stdout.flush()
        return True
    except BrokenPipeError:
        silence_stdout()
        return False


def decode_json_text(raw):
    text = raw.decode("utf-8", errors="replace")
    try:
        return json.dumps(json.loads(text), indent=2)
    except ValueError:
        return text.rstrip("\n")


def describe_http_error(exc):
    raw = b""
    try:
        raw = exc.read()
    except Exception:
        pass
    detail = decode_json_text(raw) if raw else ""
    prefix = f"HTTP {exc.code} {exc.reason}"
    return f"{prefix}:\n{detail}" if detail else prefix


def print_json_response(raw, stream=None):
    if stream is None:
        stream = sys.stdout
    text = decode_json_text(raw)
    if stream is sys.stdout:
        write_stdout(text + "\n")
    else:
        print(text, file=stream)


def cmd_status(opener, base):
    try:
        with do_request(opener, base + "/api/status") as res:
            raw = res.read()
    except urllib.error.HTTPError as exc:
        print(f"device_web: status failed: {describe_http_error(exc)}", file=sys.stderr)
        return 1
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        print(f"device_web: status failed: {exc}", file=sys.stderr)
        return 1
    print_json_response(raw)
    return 0


def fetch_console(opener, base, after):
    url = base + "/api/console"
    if after is not None:
        url += "?after=" + str(after)
    with do_request(opener, url) as res:
        raw = res.read()
        cursor = parse_header_u32(res.headers.get("X-Signet-Console-Cursor"))
        dropped = parse_header_u32(res.headers.get("X-Signet-Console-Dropped"))
    return raw.decode("utf-8", errors="replace"), cursor, dropped


def warn_dropped(dropped):
    if dropped:
        print(f"device_web: warning: {dropped} console bytes were dropped before this output",
              file=sys.stderr)


def cmd_console(opener, base, after):
    try:
        text, cursor, dropped = fetch_console(opener, base, after)
    except urllib.error.HTTPError as exc:
        print(f"device_web: console failed: {describe_http_error(exc)}", file=sys.stderr)
        return 1
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        print(f"device_web: console failed: {exc}", file=sys.stderr)
        return 1
    if cursor is None:
        print("device_web: console failed: missing or invalid cursor header", file=sys.stderr)
        return 1
    warn_dropped(dropped)
    if text and not write_stdout(text):
        return 0
    return 0


def cmd_console_follow(opener, base, after, interval):
    cursor = after
    retry_delay = interval
    try:
        while True:
            try:
                text, next_cursor, dropped = fetch_console(opener, base, cursor)
                if next_cursor is None:
                    raise ValueError("missing or invalid cursor header")
            except urllib.error.HTTPError as exc:
                if exc.code < 500:
                    print(f"device_web: console failed: {describe_http_error(exc)}", file=sys.stderr)
                    return 1
                print(f"device_web: console server error: {describe_http_error(exc)}; "
                      f"retrying in {retry_delay:.2f}s", file=sys.stderr)
                time.sleep(retry_delay)
                retry_delay = next_backoff(retry_delay, interval)
                continue
            except ValueError as exc:
                print(f"device_web: console failed: {exc}", file=sys.stderr)
                return 1
            except (urllib.error.URLError, TimeoutError, OSError) as exc:
                print(f"device_web: console unavailable: {exc}; "
                      f"retrying in {retry_delay:.2f}s", file=sys.stderr)
                time.sleep(retry_delay)
                retry_delay = next_backoff(retry_delay, interval)
                continue

            if cursor_moved_backwards(cursor, next_cursor):
                print("device_web: warning: console cursor moved backwards; device may have restarted",
                      file=sys.stderr)
            warn_dropped(dropped)
            if text and not write_stdout(text):
                return 0
            cursor = next_cursor
            retry_delay = interval
            time.sleep(interval)
    except KeyboardInterrupt:
        return 130
    except BrokenPipeError:
        silence_stdout()
        return 0


def cmd_ota(opener, base, image):
    try:
        with open(image, "rb") as handle:
            body = handle.read()
    except OSError as exc:
        print(f"device_web: cannot read image: {exc}", file=sys.stderr)
        return 1
    headers = {
        "Content-Type": "application/octet-stream",
        "Content-Length": str(len(body)),
        "X-Signet-Request": "1",
        "X-MIRA-Request": "1",
    }
    try:
        with do_request(opener, base + "/api/ota", method="POST", data=body,
                        headers=headers, timeout=OTA_TIMEOUT) as res:
            raw = res.read()
    except urllib.error.HTTPError as exc:
        print(f"device_web: OTA failed: {describe_http_error(exc)}", file=sys.stderr)
        return 1
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        print(f"device_web: OTA failed: {exc}", file=sys.stderr)
        return 1
    print_json_response(raw)
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Query status, stream the web serial console, or upload OTA firmware."
    )
    parser.add_argument(
        "--base",
        default=DEFAULT_BASE,
        metavar="URL",
        help="device portal base URL (default: %(default)s)",
    )
    parser.add_argument(
        "--cafile",
        metavar="PATH",
        help="CA certificate bundle for HTTPS verification (default: system trust)",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("status", help="GET /api/status and pretty-print JSON")

    p_console = sub.add_parser("console", help="GET /api/console")
    p_console.add_argument("--after", type=uint32_arg, default=None, metavar="N",
                           help="only return output after uint32 cursor N")
    p_console.add_argument("--follow", action="store_true",
                           help="keep polling and print new output")
    p_console.add_argument("--interval", type=positive_float, default=DEFAULT_INTERVAL,
                           metavar="SEC", help="follow poll interval (default: %(default)s)")

    p_ota = sub.add_parser(
        "ota",
        help="POST an app image to /api/ota",
        description="Upload an ESP-IDF app image to /api/ota.",
        epilog=("Use the app image only (build/signet_one.bin), not the merged "
                "release image (dist/signet_one-<version>.bin or "
                "build/signet_one_merged.bin). The merged image is only for "
                "browser/Web Serial flashing and has the wrong layout for /api/ota."),
    )
    p_ota.add_argument(
        "image",
        metavar="IMAGE",
        help="app image file (build/signet_one.bin), not the merged release image",
    )

    args = parser.parse_args(argv)
    base = normalize_base(args.base)
    if base is None:
        parser.error("--base must be an http:// or https:// URL without query/fragment")
    try:
        opener = make_opener(args.cafile)
    except (OSError, ssl.SSLError) as exc:
        print(f"device_web: cannot load CA file: {exc}", file=sys.stderr)
        return 2

    try:
        if args.command == "status":
            return cmd_status(opener, base)
        if args.command == "console":
            if args.follow:
                return cmd_console_follow(opener, base, args.after, args.interval)
            return cmd_console(opener, base, args.after)
        if args.command == "ota":
            return cmd_ota(opener, base, args.image)
    except BrokenPipeError:
        silence_stdout()
        return 0
    return 2


if __name__ == "__main__":
    sys.exit(main())
