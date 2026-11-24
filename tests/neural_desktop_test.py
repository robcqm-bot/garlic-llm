"""Unit tests for pc/neural_desktop.py over a local mock Sidecar HTTP server."""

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

from pc.neural_desktop import NeuralDesktopSession  # noqa: E402
from pc.sidecar_sdk import SidecarClient  # noqa: E402


class _MockDesktopServer:
    def __init__(self) -> None:
        self.ops: list[dict] = []
        self._lock = threading.Lock()
        parent = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:
                return

            def do_POST(self) -> None:
                n = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(n).decode("utf-8"))
                op = body.get("op")
                with parent._lock:
                    parent.ops.append(body)
                if op == "ping":
                    reply = {"ok": True, "op": "ping", "version": 1}
                elif op == "capabilities":
                    reply = {"ok": True, "op": "capabilities", "ops_mask": 31}
                elif op == "memory-query":
                    reply = {"ok": True, "op": "memory-query", "hits": ["alpha", "beta" * 80]}
                elif op == "completion":
                    reply = {"ok": True, "op": "completion", "text": "grounded reply"}
                else:
                    reply = {"ok": True, "op": "event-emit", "accepted": True}
                raw = json.dumps(reply).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

        self._httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        port = self._httpd.server_address[1]
        self.base_url = f"http://127.0.0.1:{port}"
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._httpd.shutdown()
        self._httpd.server_close()
        self._thread.join(timeout=2.0)


class NeuralDesktopTests(unittest.TestCase):
    TOKEN = "tok_desktop_secret_9876543210"

    def setUp(self) -> None:
        self.srv = _MockDesktopServer()
        self.client = SidecarClient(self.srv.base_url, "desktop_app", self.TOKEN)
        self.sess = NeuralDesktopSession(self.client, "ws_alpha", max_context_chars=160)

    def tearDown(self) -> None:
        self.srv.close()

    def test_validation_and_token_hiding(self) -> None:
        with self.assertRaises(ValueError):
            NeuralDesktopSession(self.client, "bad/ws")
        with self.assertRaises(ValueError):
            NeuralDesktopSession(self.client, "ok_ws", max_context_chars=16)
        self.assertNotIn(self.TOKEN, repr(self.sess))

    def test_connect_grounded_flow_and_note(self) -> None:
        info = self.sess.connect()
        self.assertTrue(info["ping"]["ok"])
        self.assertEqual(info["capabilities"]["ops_mask"], 31)

        res = self.sess.ask_grounded("Where is KV cache?", max_tokens=64)
        self.assertEqual(res["workspace_id"], "ws_alpha")
        self.assertEqual(res["completion"]["text"], "grounded reply")

        note_res = self.sess.record_note("Pin experiment D5")
        self.assertTrue(note_res["accepted"])

        ops_seq = [r["op"] for r in self.srv.ops]
        self.assertEqual(
            ops_seq,
            ["ping", "capabilities", "memory-query", "completion", "event-emit", "event-emit"],
        )
        self.assertTrue(self.srv.ops[2]["payload"].startswith("ws:ws_alpha:"))
        self.assertLessEqual(len(self.srv.ops[3]["payload"]), 160)
        self.assertIn("ws_alpha", self.srv.ops[4]["payload"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
