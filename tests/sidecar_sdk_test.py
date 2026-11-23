"""Unit tests for pc/sidecar_sdk.py against a local mock HTTP server."""

from __future__ import annotations

import json
import sys
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from pc.sidecar_sdk import (  # noqa: E402
    SidecarAuthError,
    SidecarClient,
    SidecarDeniedError,
    SidecarError,
    SidecarQuotaError,
    SidecarRateError,
    SidecarVersionError,
)


class _MockSidecarServer:
    def __init__(self) -> None:
        self.requests: list[dict] = []
        self.scripted: list[tuple[int, dict]] = []
        self._lock = threading.Lock()
        parent = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:
                return

            def do_POST(self) -> None:
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length).decode("utf-8")
                body = json.loads(raw) if raw else {}
                rec = {
                    "path": self.path,
                    "auth": self.headers.get("Authorization", ""),
                    "app": self.headers.get("X-Garlic-Sidecar-App", ""),
                    "version": self.headers.get("X-Garlic-Sidecar-Version", ""),
                    "body": body,
                }
                with parent._lock:
                    parent.requests.append(rec)
                    status, reply = (
                        parent.scripted.pop(0)
                        if parent.scripted
                        else (200, {"ok": True, "op": body.get("op"), "version": 1})
                    )
                encoded = json.dumps(reply).encode("utf-8")
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(encoded)))
                self.end_headers()
                self.wfile.write(encoded)

        self._httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        port = self._httpd.server_address[1]
        self.base_url = f"http://127.0.0.1:{port}"
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._httpd.shutdown()
        self._httpd.server_close()
        self._thread.join(timeout=2.0)


class SidecarSdkTests(unittest.TestCase):
    TOKEN = "tok_mod_secret_0123456789abcdef"

    def setUp(self) -> None:
        self.srv = _MockSidecarServer()
        self.client = SidecarClient(
            self.srv.base_url,
            "mod_a",
            self.TOKEN,
            max_retries=2,
            retry_backoff_s=0.005,
        )

    def tearDown(self) -> None:
        self.srv.close()

    def test_host_policy_and_token_redaction(self) -> None:
        with self.assertRaises(ValueError):
            SidecarClient("http://8.8.8.8:8080", "mod_a", self.TOKEN)
        SidecarClient("http://192.168.137.2:8080", "mod_a", self.TOKEN)
        SidecarClient("http://8.8.8.8:8080", "mod_a", self.TOKEN, allow_remote=True)

        with self.assertRaises(ValueError) as cm:
            SidecarClient(self.srv.base_url, "mod_a", "bad short")
        self.assertNotIn("bad short", str(cm.exception))
        self.assertNotIn(self.TOKEN, repr(self.client))
        self.assertNotIn(self.TOKEN, str(self.client))

    def test_all_operations_and_headers(self) -> None:
        self.assertEqual(self.client.ping()["op"], "ping")
        self.assertEqual(self.client.capabilities()["op"], "capabilities")
        self.assertEqual(self.client.completion("hello", max_tokens=42)["op"], "completion")
        self.assertEqual(self.client.memory_query("slot:1")["op"], "memory_query")
        self.assertEqual(self.client.event_emit("{\"ev\":1}")["op"], "event_emit")

        self.assertEqual(len(self.srv.requests), 5)
        for req in self.srv.requests:
            self.assertEqual(req["path"], "/v1/sidecar")
            self.assertEqual(req["auth"], f"Bearer {self.TOKEN}")
            self.assertEqual(req["app"], "mod_a")
            self.assertEqual(req["version"], "1")
            self.assertEqual(req["body"]["api_version"], 1)
        self.assertEqual(self.srv.requests[2]["body"]["max_tokens"], 42)
        self.assertEqual(self.srv.requests[2]["body"]["payload"], "hello")

    def test_error_mapping_and_secret_scrub(self) -> None:
        cases = [
            (401, SidecarAuthError),
            (403, SidecarDeniedError),
            (429, SidecarRateError),
            (402, SidecarQuotaError),
            (413, SidecarQuotaError),
            (426, SidecarVersionError),
            (500, SidecarError),
        ]
        for status, exc_type in cases:
            self.srv.scripted.append(
                (status, {"error": {"code": "c", "message": f"bad {self.TOKEN}"}})
            )
            with self.assertRaises(exc_type) as cm:
                self.client.completion("x", max_tokens=8)
            self.assertEqual(cm.exception.status_code, status)
            self.assertNotIn(self.TOKEN, str(cm.exception))

    def test_retry_idempotent_only(self) -> None:
        self.srv.scripted.append((503, {"error": {"message": "busy"}}))
        self.srv.scripted.append((200, {"ok": True, "op": "ping"}))
        res = self.client.ping()
        self.assertTrue(res["ok"])
        self.assertEqual(len(self.srv.requests), 2)

        self.srv.requests.clear()
        self.srv.scripted.append((503, {"error": {"message": "busy"}}))
        self.srv.scripted.append((200, {"ok": True, "op": "completion"}))
        with self.assertRaises(SidecarError):
            self.client.completion("once", max_tokens=8)
        self.assertEqual(len(self.srv.requests), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
