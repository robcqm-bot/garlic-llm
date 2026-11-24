"""Unit tests for pc/validate_150_hardware.py."""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.validate_150_hardware as v150  # noqa: E402


class _Mock150Console:
    def __init__(self, key: str, *, inject_503_on_cycle: int | None = None, cold_boot_drop: bool = False, leak_per_cycle: bool = False) -> None:
        self.key = key
        self.inject_503_on_cycle = inject_503_on_cycle
        self.cold_boot_drop = cold_boot_drop
        self.leak_per_cycle = leak_per_cycle
        self.active: str | None = None
        self.used = 0
        self.lock = threading.Lock()
        self.gpu_running = False
        self.chat_count = 0
        self.deact_count = 0

    @property
    def state_name(self) -> str:
        with self.lock:
            return "running" if self.gpu_running else "idle"


def _make_handler(console: _Mock150Console):
    paths = {p: {} for p in v150.EXPECTED_ROUTES}

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args) -> None:  # noqa: A002
            return

        def _auth(self) -> bool:
            return self.headers.get("Authorization") == f"Bearer {console.key}"

        def _send(self, code: int, obj: Any) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:  # noqa: N802
            if not self._auth():
                self._send(401, {"error": {"code": "invalid_api_key"}})
                return
            if self.path == "/health":
                self._send(200, {"status": "ok", "api_job_state": console.state_name})
            elif self.path == "/openapi.json":
                self._send(200, {"openapi": "3.1.0", "info": {"version": "1.50"}, "paths": paths})
            elif self.path == "/v1/lora":
                with console.lock:
                    act = console.active
                    used = console.used
                self._send(200, {"active": act, "budget": 16777216, "policy_budget": 16777216, "used": used, "entries": []})
            elif self.path == "/v1/experts":
                self._send(
                    200,
                    {
                        "catalog": {"arena_budget": 16777216, "resident_bytes": 0, "count": 0, "experts": []},
                        "rejected_on_load": 0,
                        "quant_budget": {
                            "status": "ok",
                            "fits_budget": True,
                            "direct_limit_mib": 4512,
                            "direct_used_mib": 4510,
                            "headroom_mib": 2,
                            "lora_arena_mib": 16,
                            "q3s_layer_count": 0,
                            "perf_benchmark_pending": False,
                        },
                    },
                )
            elif self.path == "/v1/stats":
                with console.lock:
                    if console.leak_per_cycle:
                        flex = 33554432 - console.deact_count * 65536
                    elif console.cold_boot_drop and console.chat_count == 0:
                        flex = 33554432
                    else:
                        flex = 30408704
                self._send(
                    200,
                    {
                        "memory": {
                            "direct_pool_total": {"bytes": 4831838208},
                            "flexible_pool_available": {"bytes": flex},
                        },
                        "metrics": {"lora_activated": {"count": 1}},
                    },
                )
            else:
                self._send(404, {"error": {"code": "not_found"}})

        def do_POST(self) -> None:  # noqa: N802
            n = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(n).decode("utf-8", errors="replace") if n else ""
            if not self._auth():
                self._send(401, {"error": {"code": "invalid_api_key"}})
                return
            try:
                body = json.loads(raw) if raw else {}
            except json.JSONDecodeError:
                self._send(400, {"error": {"code": "invalid_body"}})
                return
            if not isinstance(body, dict):
                self._send(400, {"error": {"code": "invalid_body"}})
                return

            if self.path == "/v1/sidecar":
                if "app_id" not in body or "op" not in body:
                    self._send(400, {"error": {"code": "invalid_body"}})
                else:
                    self._send(403, {"error": {"code": "sidecar_denied"}})
                return
            if self.path == "/v1/experts/route":
                self._send(404, {"error": {"code": "expert_not_found"}})
                return
            if self.path == "/v1/chat/completions":
                max_tok = body.get("max_tokens", 16)
                if max_tok >= 64:
                    with console.lock:
                        console.gpu_running = True
                    time.sleep(0.18)
                    with console.lock:
                        console.gpu_running = False
                with console.lock:
                    console.chat_count += 1
                self._send(200, {"choices": [{"message": {"content": "1. ok"}}]})
                return
            if self.path == "/v1/lora/activate":
                with console.lock:
                    if console.inject_503_on_cycle and console.chat_count >= console.inject_503_on_cycle:
                        self._send(503, {"error": {"code": "busy"}})
                        return
                    console.active = body.get("name")
                    console.used = 164096
                self._send(200, {"ok": True, "active": console.active})
                return
            if self.path == "/v1/lora/deactivate":
                with console.lock:
                    console.active = None
                    console.used = 0
                    console.deact_count += 1
                self._send(200, {"ok": True, "active": None})
                return
            self._send(404, {"error": {"code": "not_found"}})

    return Handler


class Validate150Tests(unittest.TestCase):
    def test_full_pass_and_sanitized_receipt_and_fail_closed_503(self) -> None:
        key = "unit-secret-key-xyz"
        with tempfile.TemporaryDirectory(prefix="v150-test-") as td:
            root = Path(td)
            key_file = root / "key.txt"
            key_file.write_text(key, encoding="utf-8")
            stage_dir = root / "pair"
            stage_dir.mkdir()
            (stage_dir / "qwen35-9b-terse.lora.bin").write_bytes(b"abc" * 100)
            (stage_dir / "qwen35-9b-terse.lora.json").write_text('{"name":"qwen35-9b-terse"}', encoding="utf-8")

            console = _Mock150Console(key, cold_boot_drop=True)
            srv = ThreadingHTTPServer(("127.0.0.1", 0), _make_handler(console))
            th = threading.Thread(target=srv.serve_forever, daemon=True)
            th.start()
            port = srv.server_address[1]
            out_json = root / "raw.json"
            san_json = root / "san.json"

            try:
                with (
                    mock.patch.object(v150, "ftp_upload_adapter_pair", return_value={"/data/qwen35-9b-terse.lora.bin": 300}),
                    mock.patch.object(v150, "ftp_delete_adapter_pair", return_value={"deleted": ["/data/qwen35-9b-terse.lora.bin"], "errors": []}),
                    mock.patch.object(v150, "ftp_list_lora_leftovers", return_value=[]),
                    mock.patch.object(
                        v150,
                        "ftp_read_log_excerpt",
                        return_value={"line_count": 2, "selected_lines": ["starting", "api: listening 192.168.137.2:8080"]},
                    ),
                ):
                    rc = v150.main(
                        [
                            "--base-url",
                            f"http://127.0.0.1:{port}",
                            "--key-file",
                            str(key_file),
                            "--ftp-host",
                            "192.168.137.2",
                            "--stage-dir",
                            str(stage_dir),
                            "--race-cycles",
                            "3",
                            "--out",
                            str(out_json),
                            "--sanitized-out",
                            str(san_json),
                        ]
                    )
                self.assertEqual(rc, 0)
                san_text = san_json.read_text(encoding="utf-8")
                self.assertNotIn(key, san_text)
                self.assertNotIn("192.168.", san_text)
                san_obj = json.loads(san_text)
                self.assertTrue(san_obj["ok"])
                self.assertTrue(san_obj["checks"]["cpu_isolation_during_gpu_decode"]["saw_running_state"])
                self.assertEqual(san_obj["checks"]["zero_wait_503_race_8865018"]["http_503_busy_count"], 0)
                self.assertEqual(san_obj["checks"]["stats_and_boot_log"]["flex_boot_to_end_delta_bytes"], -3145728)
                self.assertEqual(san_obj["checks"]["stats_and_boot_log"]["flex_steady_drift_bytes"], 0)
            finally:
                srv.shutdown()
                srv.server_close()

            # Per-cycle flexible pool leak must fail closed even after warmup
            console_leak = _Mock150Console(key, leak_per_cycle=True)
            srv_leak = ThreadingHTTPServer(("127.0.0.1", 0), _make_handler(console_leak))
            th_leak = threading.Thread(target=srv_leak.serve_forever, daemon=True)
            th_leak.start()
            port_leak = srv_leak.server_address[1]
            try:
                with (
                    mock.patch.object(v150, "ftp_upload_adapter_pair", return_value={"/data/qwen35-9b-terse.lora.bin": 300}),
                    mock.patch.object(v150, "ftp_delete_adapter_pair", return_value={"deleted": [], "errors": []}),
                    mock.patch.object(v150, "ftp_list_lora_leftovers", return_value=[]),
                    mock.patch.object(v150, "ftp_read_log_excerpt", return_value={"line_count": 1, "selected_lines": ["starting"]}),
                ):
                    rc_leak = v150.main(
                        [
                            "--base-url",
                            f"http://127.0.0.1:{port_leak}",
                            "--key-file",
                            str(key_file),
                            "--ftp-host",
                            "127.0.0.1",
                            "--stage-dir",
                            str(stage_dir),
                            "--race-cycles",
                            "3",
                            "--out",
                            str(root / "leak.json"),
                        ]
                    )
                self.assertEqual(rc_leak, 1)
            finally:
                srv_leak.shutdown()
                srv_leak.server_close()

            # Negative control: simulated 503 busy must fail closed with exit code 1
            console_bad = _Mock150Console(key, inject_503_on_cycle=2)
            srv2 = ThreadingHTTPServer(("127.0.0.1", 0), _make_handler(console_bad))
            th2 = threading.Thread(target=srv2.serve_forever, daemon=True)
            th2.start()
            port2 = srv2.server_address[1]
            try:
                with (
                    mock.patch.object(v150, "ftp_upload_adapter_pair", return_value={"/data/qwen35-9b-terse.lora.bin": 300}),
                    mock.patch.object(v150, "ftp_delete_adapter_pair", return_value={"deleted": [], "errors": []}),
                    mock.patch.object(v150, "ftp_list_lora_leftovers", return_value=[]),
                    mock.patch.object(v150, "ftp_read_log_excerpt", return_value={"line_count": 1, "selected_lines": ["starting"]}),
                ):
                    rc2 = v150.main(
                        [
                            "--base-url",
                            f"http://127.0.0.1:{port2}",
                            "--key-file",
                            str(key_file),
                            "--ftp-host",
                            "127.0.0.1",
                            "--stage-dir",
                            str(stage_dir),
                            "--race-cycles",
                            "2",
                            "--out",
                            str(root / "bad.json"),
                        ]
                    )
                self.assertEqual(rc2, 1)
            finally:
                srv2.shutdown()
                srv2.server_close()


if __name__ == "__main__":
    unittest.main()
