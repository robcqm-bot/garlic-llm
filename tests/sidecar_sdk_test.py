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
    SidecarToolBridge,
    SidecarVersionError,
    selftest as sidecar_selftest,
)
from pc.rag_tools import FirewallPolicy  # noqa: E402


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
        self.assertEqual(self.client.memory_query("slot:1")["op"], "memory-query")
        self.assertEqual(self.client.event_emit("{\"ev\":1}")["op"], "event-emit")

        self.assertEqual(len(self.srv.requests), 5)
        for req in self.srv.requests:
            self.assertEqual(req["path"], "/v1/sidecar")
            self.assertEqual(req["auth"], f"Bearer {self.TOKEN}")
            self.assertEqual(req["app"], "mod_a")
            self.assertEqual(req["version"], "1")
            self.assertEqual(req["body"]["api_version"], 1)
            self.assertEqual(req["body"]["token"], self.TOKEN)
        self.assertEqual(self.srv.requests[2]["body"]["max_tokens"], 42)
        self.assertEqual(self.srv.requests[2]["body"]["payload"], "hello")

    def test_dual_credentials_and_reload(self) -> None:
        api_key = "ps4-api-key-0123456789"
        with self.assertRaises(ValueError) as bad_cm:
            SidecarClient(self.srv.base_url, "mod_a", self.TOKEN, api_key="bad key")
        self.assertNotIn("bad key", str(bad_cm.exception))

        dual = SidecarClient(
            self.srv.base_url,
            "mod_a",
            self.TOKEN,
            max_retries=2,
            retry_backoff_s=0.005,
            api_key=api_key,
        )
        self.assertNotIn(api_key, repr(dual))
        self.assertNotIn(api_key, str(dual))
        self.assertNotIn(self.TOKEN, repr(dual))

        self.assertEqual(dual.ping()["op"], "ping")
        self.assertEqual(self.srv.requests[-1]["path"], "/v1/sidecar")
        self.assertEqual(self.srv.requests[-1]["auth"], f"Bearer {api_key}")
        self.assertEqual(self.srv.requests[-1]["body"]["token"], self.TOKEN)

        self.srv.requests.clear()
        self.srv.scripted.append((200, {"ok": True, "fw_rules": 1, "fw_redact": 1, "clients": 1, "rejected": 0}))
        rel = dual.reload()
        self.assertTrue(rel["ok"])
        self.assertEqual(len(self.srv.requests), 1)
        self.assertEqual(self.srv.requests[0]["path"], "/v1/sidecar/reload")
        self.assertEqual(self.srv.requests[0]["auth"], f"Bearer {api_key}")

        self.srv.requests.clear()
        self.srv.scripted.append(
            (400, {"error": {"code": "invalid_firewall_policy", "message": f"bad {api_key} {self.TOKEN}"}})
        )
        self.srv.scripted.append((200, {"ok": True}))
        with self.assertRaises(SidecarError) as err_cm:
            dual.reload()
        self.assertEqual(err_cm.exception.status_code, 400)
        self.assertEqual(err_cm.exception.code, "invalid_firewall_policy")
        self.assertEqual(len(self.srv.requests), 1)
        self.assertNotIn(api_key, str(err_cm.exception))
        self.assertNotIn(self.TOKEN, str(err_cm.exception))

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

    def test_sidecar_tool_bridge_c_parity_quotas_rate_and_redaction(self) -> None:
        now = [100.0]
        policy = FirewallPolicy.from_text(
            "\n".join(
                [
                    "allow alice sidecar mod_a",
                    "redact MY_TOP_SECRET",
                ]
            )
        )
        bridge = SidecarToolBridge(
            self.client,
            policy,
            principal="alice",
            max_tokens_per_req=32,
            max_reqs_per_min=2,
            clock_fn=lambda: now[0],
        )
        self.assertEqual(bridge.ping()["op"], "ping")
        comp = bridge.completion("hello MY_TOP_SECRET", max_tokens=16)
        self.assertEqual(comp["op"], "completion")
        self.assertEqual(self.srv.requests[-1]["body"]["payload"], "hello <redacted>")

        # Exceeding per-request token limit fails closed with SidecarQuotaError
        with self.assertRaises(SidecarQuotaError):
            bridge.completion("too many tokens", max_tokens=64)

        # Exceeding 2 req/min window fails closed with SidecarRateError
        with self.assertRaises(SidecarRateError):
            bridge.ping()

        # Advance 61s and verify C-style reload works when allowed, while unpermitted principal denies
        now[0] += 61.0
        self.srv.scripted.append((200, {"ok": True, "fw_rules": 2, "fw_redact": 1, "clients": 1, "rejected": 0}))
        self.assertTrue(bridge.reload()["ok"])

        denied_bridge = SidecarToolBridge(self.client, policy, principal="untrusted_bob")
        with self.assertRaises(SidecarDeniedError):
            denied_bridge.ping()

    def test_sidecar_sdk_cli_selftest(self) -> None:
        res = sidecar_selftest()
        self.assertTrue(res.get("ok"))
        self.assertEqual(res.get("checks"), 6)
        self.assertEqual(res.get("bridge_redacted"), "info on <redacted> now")


if __name__ == "__main__":
    unittest.main(verbosity=2)
