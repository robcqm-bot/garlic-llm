#!/usr/bin/env python3
"""Tests for pc/garlic_web.py (Garlic Studio local PC web UI)."""

from __future__ import annotations

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from pc import garlic_web
from pc import rag_library


SECRET_KEY_SENTINEL = "GARLIC_TEST_SECRET_KEY_NEVER_LEAK_998877"


def _make_mock_ps4():
    state = {
        "active_lora": None,
        "route_bodies": [],
        "rag_bodies": [],
        "chat_bodies": [],
        "auth_headers": [],
    }

    class MockPs4Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, format, *args):
            return

        def _send(self, status: int, obj: dict):
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self):
            state["auth_headers"].append(self.headers.get("Authorization"))
            if self.headers.get("Authorization") != f"Bearer {SECRET_KEY_SENTINEL}":
                self._send(401, {"error": {"message": "unauthorized"}})
                return
            if self.path == "/health":
                self._send(200, {"status": "ok", "api_job_state": "idle"})
            elif self.path == "/v1/models":
                self._send(200, {"object": "list", "data": [{"id": "Qwen3.5-9B"}]})
            elif self.path == "/v1/lora":
                self._send(200, {
                    "active": state["active_lora"],
                    "budget": 16777216,
                    "policy_budget": 16777216,
                    "used": 163840 if state["active_lora"] else 0,
                    "arena_high_water": 163840,
                    "entries": [],
                })
            elif self.path == "/v1/experts":
                self._send(200, {
                    "catalog": {
                        "arena_budget": 16777216,
                        "resident_bytes": 163840 if state["active_lora"] else 0,
                        "count": 1,
                        "experts": [{
                            "name": "qwen35-9b-terse",
                            "domain": "math",
                            "size_bytes": 163840,
                            "arena_bytes": 163840,
                            "rank": 1,
                            "quality_delta_bps": 1667,
                            "hw_validated": True,
                            "resident": state["active_lora"] == "qwen35-9b-terse",
                        }],
                    },
                    "quant_budget": {
                        "status": "ok",
                        "fits_budget": True,
                        "direct_limit_mib": 4512,
                        "direct_used_mib": 4120,
                        "headroom_mib": 392,
                        "lora_arena_mib": 16,
                    },
                })
            elif self.path == "/v1/thermal":
                self._send(200, {
                    "ok": True,
                    "mode": "observe",
                    "source": "manual",
                    "state": "NORMAL",
                    "transitions": 0,
                    "cfg": {"temp_preventive_mc": 72000, "temp_protect_mc": 82000},
                })
            elif self.path == "/v1/rag":
                self._send(200, {"ok": True, "initialized": True, "doc_count": 219, "total_bytes": 65536, "path": "/data/rag.grag"})
            elif self.path == "/v1/kvcache":
                self._send(200, {"ok": True, "initialized": True, "block_count": 0, "n_layers": 32, "ctx_limit": 16384, "live_prefix_len": 0})
            elif self.path == "/v1/tools":
                self._send(200, {"ok": True, "initialized": True, "tools": [{"name": "echo"}, {"name": "lora_status"}]})
            elif self.path == "/openapi.json":
                self._send(200, {"info": {"version": "1.78"}})
            elif self.path == "/v1/stats":
                self._send(200, {
                    "ts": 120.5,
                    "memory": {"direct_pool_total": {"bytes": 4731174912}, "flexible_pool_available": {"bytes": 30408704}},
                    "metrics": {
                        "api_tokens_per_second": {"count": 4, "mean": 44.8, "p95": 46.1},
                        "api_prefill_seconds": {"count": 4, "mean": 0.42, "p95": 0.65},
                        "api_prefill_attempts": {"count": 4},
                        "spec_acceptance_rate": {"count": 4, "mean": 0.78},
                    },
                })
            else:
                self._send(404, {"error": {"message": "not found"}})

        def do_POST(self):
            if self.headers.get("Authorization") != f"Bearer {SECRET_KEY_SENTINEL}":
                self._send(401, {"error": {"message": "unauthorized"}})
                return
            length = int(self.headers.get("Content-Length") or 0)
            body = json.loads(self.rfile.read(length).decode("utf-8")) if length else {}

            if self.path == "/v1/lora/activate":
                state["active_lora"] = body.get("name")
                self._send(200, {"ok": True, "active": state["active_lora"]})
            elif self.path == "/v1/lora/deactivate":
                state["active_lora"] = None
                self._send(200, {"ok": True, "active": None})
            elif self.path == "/v1/experts/reload":
                self._send(200, {"ok": True, "reloaded": True})
            elif self.path == "/v1/experts/route":
                state["route_bodies"].append(body)
                self._send(200, {
                    "ok": True,
                    "selected": "qwen35-9b-terse",
                    "domain": body.get("domain", "math"),
                    "already_resident": False,
                    "evict": [],
                    "resident_after_bytes": 163840,
                })
            elif self.path == "/v1/rag":
                state["rag_bodies"].append(body)
                self._send(200, {
                    "ok": True,
                    "action": "query",
                    "count": 1,
                    "hits": [{
                        "id": "G1",
                        "topic": "survival",
                        "title": "Pack .grag PS4",
                        "score_x1000": 2450,
                        "text": "Hervir el agua durante al menos un minuto para desinfectarla.",
                    }],
                })
            elif self.path == "/v1/kvcache":
                self._send(200, {"ok": True, "action": "probe", "valid_len": 1, "full_layers": 8, "recurrent_layers": 24, "total_expected_bytes": 65536})
            elif self.path == "/v1/chat/completions":
                state["chat_bodies"].append(body)
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()
                chunks = [
                    {"choices": [{"delta": {"reasoning_content": "Revisando el fragmento [S1]."}}]},
                    {"choices": [{"delta": {"content": "El control PID usa anti-windup "}}]},
                    {"choices": [{"delta": {"content": "mediante back-calculation [S1]."}, "finish_reason": "stop"}],
                     "usage": {"prompt_tokens": 90, "completion_tokens": 12, "total_tokens": 102}},
                ]
                for ch in chunks:
                    self.wfile.write(f"data: {json.dumps(ch)}\n\n".encode("utf-8"))
                self.wfile.write(b"data: [DONE]\n\n")
                self.wfile.flush()
            else:
                self._send(404, {"error": {"message": "not found"}})

    srv = ThreadingHTTPServer(("127.0.0.1", 0), MockPs4Handler)
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    return srv, state


def _build_temp_sqlite(path: Path):
    conn = rag_library.connect(path)
    try:
        meta = json.dumps({"title": "Manual de Control PID", "edition": "2026", "artifact_sha256": "0" * 64})
        conn.execute("INSERT INTO sources VALUES(?, ?, ?)", ("pid-book", "0" * 64, meta))
        text = "En un controlador PID, el integral windup ocurre cuando el actuador se satura; el metodo de back-calculation corrige el integrador."
        cur = conn.execute(
            "INSERT INTO chunks(key, source, domain, historical, tier, locator, url, text, structure) VALUES(?,?,?,?,?,?,?,?,?)",
            ("Kpid001", "pid-book", "engineering", 0, 1, "cap:3", "https://example.test/pid", text, '{"kind":"prose","heading":"Anti-windup"}'),
        )
        conn.execute("INSERT INTO search(rowid, text) VALUES(?, ?)", (cur.lastrowid, "Anti-windup\n" + text))
        conn.commit()
    finally:
        conn.close()


class GarlicWebTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.key_file = self.root / "api-key.txt"
        self.key_file.write_text(SECRET_KEY_SENTINEL + "\n", encoding="utf-8")
        self.sqlite_path = self.root / "knowledge.sqlite"
        _build_temp_sqlite(self.sqlite_path)
        self.ps4_srv, self.ps4_state = _make_mock_ps4()
        ps4_port = self.ps4_srv.server_address[1]
        self.app_state = garlic_web.WebAppState(
            ps4_url=f"http://127.0.0.1:{ps4_port}",
            key_file=self.key_file,
            sqlite_path=self.sqlite_path,
            kiwix_config=self.root / "missing-kiwix.json",
            kiwix_xml=self.root / "missing-kiwix.xml",
            kiwix_exe=self.root / "missing-kiwix.exe",
        )
        self.web_srv = garlic_web.create_server("127.0.0.1", 0, state=self.app_state)
        self.web_thread = threading.Thread(target=self.web_srv.serve_forever, daemon=True)
        self.web_thread.start()
        self.base = f"http://127.0.0.1:{self.web_srv.server_address[1]}"

    def tearDown(self):
        self.web_srv.shutdown()
        self.web_srv.server_close()
        self.app_state.shutdown()
        self.ps4_srv.shutdown()
        self.ps4_srv.server_close()
        self.tmp.cleanup()

    def _get_json(self, path: str):
        with urllib.request.urlopen(self.base + path, timeout=5) as r:
            return r.status, json.loads(r.read().decode("utf-8"))

    def _post_json(self, path: str, body: dict, headers: dict | None = None):
        req = urllib.request.Request(
            self.base + path,
            data=json.dumps(body).encode("utf-8"),
            method="POST",
            headers={"Content-Type": "application/json", **(headers or {})},
        )
        with urllib.request.urlopen(req, timeout=5) as r:
            return r.status, r.read().decode("utf-8")

    def test_security_host_origin_traversal_and_no_secret_leak(self):
        with self.assertRaises(ValueError):
            garlic_web.create_server("0.0.0.0", 0, state=self.app_state, allow_lan_bind=False)

        req_bad_host = urllib.request.Request(self.base + "/api/overview", headers={"Host": "evil.example:8787"})
        with self.assertRaises(urllib.error.HTTPError) as ctx:
            urllib.request.urlopen(req_bad_host, timeout=5)
        self.assertEqual(ctx.exception.code, 403)

        with self.assertRaises(urllib.error.HTTPError) as ctx2:
            self._post_json("/api/config", {}, headers={"Origin": "https://evil.example"})
        self.assertEqual(ctx2.exception.code, 403)

        with self.assertRaises(urllib.error.HTTPError) as ctx3:
            urllib.request.urlopen(self.base + "/../garlic_web.py", timeout=5)
        self.assertIn(ctx3.exception.code, (403, 404))

        _, raw_ov = self._get_json("/api/overview")
        self.assertNotIn(SECRET_KEY_SENTINEL, json.dumps(raw_ov))
        self.assertTrue(raw_ov["security"]["api_key_loaded"])

    def test_static_assets_and_garlic_brand_svg(self):
        for path, ctype_prefix in [("/", "text/html"), ("/styles.css", "text/css"), ("/app.js", "application/javascript")]:
            with urllib.request.urlopen(self.base + path, timeout=5) as r:
                self.assertEqual(r.status, 200)
                self.assertTrue(r.headers.get("Content-Type", "").startswith(ctype_prefix))
                text = r.read().decode("utf-8")
                self.assertNotIn(SECRET_KEY_SENTINEL, text)
                if path == "/":
                    self.assertIn("M50,15", text)
                    self.assertIn("Garlic", text)

    def test_overview_stats_and_offline_degradation(self):
        code, ov = self._get_json("/api/overview")
        self.assertEqual(code, 200)
        self.assertTrue(ov["ps4"]["auth_ok"])
        self.assertEqual(ov["ps4"]["version"], "1.78")
        self.assertEqual(ov["ps4"]["models"], ["Qwen3.5-9B"])
        self.assertTrue(ov["sqlite"]["available"])
        self.assertEqual(ov["sqlite"]["chunks"], 1)
        self.assertEqual(ov["sqlite"]["domains"]["engineering"], 1)

        # Simulate PS4 offline
        self.app_state.update_config({"ps4_url": "http://127.0.0.1:1"})
        code2, ov2 = self._get_json("/api/overview")
        self.assertEqual(code2, 200)
        self.assertFalse(ov2["ps4"]["reachable"])

    def test_experts_lora_and_no_null_domain_wire_contract(self):
        _, exp = self._get_json("/api/experts")
        self.assertEqual(exp["experts_status"]["catalog"]["count"], 1)

        st_act, _ = self._post_json("/api/lora/activate", {"name": "qwen35-9b-terse"})
        self.assertEqual(st_act, 200)
        self.assertEqual(self.ps4_state["active_lora"], "qwen35-9b-terse")

        st_route, route_raw = self._post_json("/api/experts/route", {"domain": None, "require_hw_validated": True})
        self.assertEqual(st_route, 200)
        self.assertIn("qwen35-9b-terse", route_raw)
        # Critical PS4 JSON parser rule: "domain": null must NEVER be sent.
        self.assertNotIn("domain", self.ps4_state["route_bodies"][-1])

        st_deact, _ = self._post_json("/api/lora/deactivate", {})
        self.assertEqual(st_deact, 200)
        self.assertIsNone(self.ps4_state["active_lora"])

    def test_unified_rag_search_and_streaming_chat(self):
        _, rag_raw = self._post_json(
            "/api/rag/search",
            {"query": "¿Qué es el integral windup en un controlador PID?", "sources": ["sqlite", "console"], "domain": "auto", "k": 4},
        )
        rag_res = json.loads(rag_raw)
        self.assertEqual(rag_res["effective_domain"], "engineering")
        self.assertEqual(len(rag_res["hits"]), 2)
        backends = {h["backend"] for h in rag_res["hits"]}
        self.assertEqual(backends, {"sqlite-bm25", "console-grag"})

        _, sse_raw = self._post_json(
            "/api/chat/stream",
            {
                "messages": [{"role": "user", "content": "¿Qué es el integral windup en un controlador PID?"}],
                "rag": {"mode": "auto", "domain": "auto", "k": 2, "use_kiwix": False},
            },
        )
        self.assertIn("event: sources", sse_raw)
        self.assertIn("Kpid001", sse_raw)
        self.assertIn("event: delta", sse_raw)
        self.assertIn("Revisando el fragmento [S1].", sse_raw)
        self.assertIn("event: done", sse_raw)
        self.assertIn('"cited_ids": ["S1"]', sse_raw)

        # Verify PS4 received packed RAG context + stream=true
        sent_payload = self.ps4_state["chat_bodies"][-1]
        self.assertTrue(sent_payload["stream"])
        self.assertIn("<reference_documents>", sent_payload["messages"][-1]["content"])

        _, stats = self._get_json("/api/stats")
        self.assertEqual(len(stats["tok_s_history"]), 1)
        self.assertEqual(stats["kvcache"]["n_layers"], 32)
        self.assertEqual(len(stats["tools"]["tools"]), 2)

        st_kv, kv_raw = self._post_json("/api/kvcache/probe", {"valid_len": 1})
        self.assertEqual(st_kv, 200)
        self.assertEqual(json.loads(kv_raw)["full_layers"], 8)


def main() -> int:
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(GarlicWebTests)
    res = unittest.TextTestRunner(verbosity=2).run(suite)
    return 0 if res.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
