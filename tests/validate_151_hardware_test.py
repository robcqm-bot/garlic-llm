#!/usr/bin/env python3
"""Unit tests for pc/validate_151_hardware.py (offline mock HTTP + FTP)."""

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

import pc.validate_151_hardware as v151  # noqa: E402


class _Mock151Console:
    def __init__(
        self,
        key: str,
        *,
        allow_bad_reload_pass: bool = False,
        allow_neg_guard_200: bool = False,
        leak_per_spec: bool = False,
    ) -> None:
        self.key = key
        self.allow_bad_reload_pass = allow_bad_reload_pass
        self.allow_neg_guard_200 = allow_neg_guard_200
        self.leak_per_spec = leak_per_spec
        self.lock = threading.Lock()
        self.gpu_running = False
        self.active: str | None = None
        self.used = 0
        self.ftp_files: dict[str, bytes] = {}
        self.catalog_loaded = 0
        self.chat_count = 0
        self.spec_count = 0
        self.ptok = 0
        self.ctok = 0
        self.pf_sum = 0.0
        self.dec_sum = 0.0
        self.tps_sum = 0.0
        self.cyc = 0
        self.prop = 0
        self.kept = 0
        self.lnorm = 0
        self.lspec = 0
        self.bm_spec = 0
        self.lpf = 0
        self.ldec = 0

    @property
    def state_name(self) -> str:
        with self.lock:
            return "running" if self.gpu_running else "idle"


def _make_handler(console: _Mock151Console):
    paths = {p: {} for p in v151.EXPECTED_ROUTES_151}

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
                self._send(200, {"openapi": "3.1.0", "info": {"version": "1.51"}, "paths": paths})
            elif self.path == "/v1/lora":
                with console.lock:
                    act, used = console.active, console.used
                self._send(200, {"active": act, "budget": 16777216, "used": used, "entries": []})
            elif self.path == "/v1/experts":
                with console.lock:
                    n = console.catalog_loaded
                experts = [{"name": "qwen35-9b-terse"}] * n
                self._send(200, {"catalog": {"count": n, "experts": experts}})
            elif self.path == "/v1/stats":
                with console.lock:
                    if console.chat_count == 0:
                        flex = 33554432
                    elif console.chat_count <= 2 and not console.leak_per_spec:
                        flex = 34603008 - console.chat_count * 1048576
                    elif console.leak_per_spec:
                        flex = 30408704 - console.spec_count * 65536
                    else:
                        flex = 30408704
                    cnt = max(1, console.chat_count)
                    metrics = {
                        "api_prompt_tokens": {"count": console.ptok},
                        "api_completion_tokens": {"count": console.ctok},
                        "api_prefill_seconds": {"count": console.chat_count, "mean": console.pf_sum / cnt},
                        "api_decode_seconds": {"count": console.chat_count, "mean": console.dec_sum / cnt},
                        "api_tokens_per_second": {"count": console.chat_count, "mean": console.tps_sum / cnt},
                        "spec_cycles": {"count": console.cyc},
                        "spec_proposed": {"count": console.prop},
                        "api_spec_kept": {"count": console.kept},
                        "lora_normal_requests": {"count": console.lnorm},
                        "lora_spec_requests": {"count": console.lspec},
                        "bench_mode_lora_spec_fixed": {"count": console.bm_spec},
                        "api_lora_prefill_dispatches": {"count": console.lpf},
                        "api_lora_decode_dispatches": {"count": console.ldec},
                    }
                self._send(200, {"metrics": metrics, "memory": {"flexible_pool_available": {"bytes": flex}}})
            else:
                self._send(404, {"error": {"code": "not_found"}})

        def do_POST(self) -> None:  # noqa: N802
            length = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(length)
            if not self._auth():
                self._send(401, {"error": {"code": "invalid_api_key"}})
                return
            body = json.loads(raw.decode("utf-8")) if raw else {}
            if self.path == "/v1/experts/reload":
                with console.lock:
                    data = console.ftp_files.get(v151.EXPERTS_REMOTE_PATH)
                    if data is None:
                        console.catalog_loaded = 0
                        self._send(200, {"ok": True, "file_present": False, "loaded": 0, "rejected": 0, "catalog": {"count": 0}})
                        return
                    try:
                        parsed = json.loads(data.decode("utf-8"))
                        n = len(parsed.get("experts", []))
                        console.catalog_loaded = n
                        self._send(200, {"ok": True, "file_present": True, "loaded": n, "rejected": 0, "catalog": {"count": n}})
                    except Exception:
                        if console.allow_bad_reload_pass:
                            console.catalog_loaded = 0
                            self._send(200, {"ok": True, "file_present": True, "loaded": 0, "rejected": 0, "catalog": {"count": 0}})
                        else:
                            self._send(400, {"error": {"code": "invalid_experts_catalog"}})
                return
            if self.path == "/v1/experts/route":
                with console.lock:
                    n = console.catalog_loaded
                if n <= 0:
                    self._send(404, {"error": {"code": "expert_not_found"}})
                else:
                    self._send(200, {"ok": True, "selected": "qwen35-9b-terse", "evict": []})
                return
            if self.path == "/v1/lora/activate":
                with console.lock:
                    console.active = body["name"]
                    console.used = 164096
                self._send(200, {"active": body["name"], "used": 164096})
                return
            if self.path == "/v1/lora/deactivate":
                with console.lock:
                    console.active = None
                    console.used = 0
                self._send(200, {"active": None, "used": 0})
                return
            if self.path == "/v1/chat/completions":
                mode = console.ftp_files.get("/data/garlic_bench_mode.txt", b"").decode("ascii", errors="ignore").strip()
                if mode == "lora_spec_fixed" and console.active is None and not console.allow_neg_guard_200:
                    self._send(503, {"error": {"code": "lora_spec_requires_adapter"}})
                    return
                with console.lock:
                    console.gpu_running = True
                time.sleep(0.05)
                with console.lock:
                    console.gpu_running = False
                    console.chat_count += 1
                    console.ptok += 24
                    console.ctok += 48
                    console.pf_sum += 0.3
                    if console.active is None:
                        console.cyc += 18
                        console.prop += 36
                        console.kept += 30
                        console.dec_sum += 1.0
                        console.tps_sum += 48.0
                    elif mode == "lora_spec_fixed":
                        console.spec_count += 1
                        console.cyc += 20
                        console.prop += 40
                        console.kept += 28
                        console.dec_sum += 1.8
                        console.tps_sum += 26.7
                        console.lspec += 1
                        console.bm_spec += 1
                        console.lpf += 192
                        console.ldec += 192 * 20
                    else:
                        console.dec_sum += 3.0
                        console.tps_sum += 16.0
                        console.lnorm += 1
                        console.lpf += 192
                        console.ldec += 192 * 48
                self._send(200, {"choices": [{"finish_reason": "length", "message": {"content": "deterministic ok"}}]})
                return
            self._send(404, {"error": {"code": "not_found"}})

    return Handler


def _run_with_mock(console: _Mock151Console, tmp: Path, out_name: str, *, sanitize: Path | None = None) -> int:
    srv = ThreadingHTTPServer(("127.0.0.1", 0), _make_handler(console))
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    port = srv.server_address[1]
    key_file = tmp / "key.txt"
    key_file.write_text(console.key, encoding="utf-8")
    pair_dir = tmp / "pair"
    pair_dir.mkdir(exist_ok=True)
    for name in ("qwen35-9b-terse", "chart-qa-real"):
        (pair_dir / f"{name}.lora.bin").write_bytes(b"bin")
        (pair_dir / f"{name}.lora.json").write_text("{}", encoding="utf-8")
    cat_file = tmp / "catalog.json"
    cat_file.write_text(json.dumps({"experts": [{"name": "a"}, {"name": "b"}, {"name": "c"}]}), encoding="utf-8")

    def fake_up(_h: str, _fp: int, remote: str, data: bytes) -> int:
        console.ftp_files[remote] = data
        return len(data)

    def fake_del(_h: str, _fp: int, remote: str) -> bool:
        return console.ftp_files.pop(remote, None) is not None

    def fake_read(_h: str, _fp: int, remote: str) -> bytes | None:
        return console.ftp_files.get(remote)

    def fake_write_mode(_h: str, _fp: int, val: bytes | None) -> None:
        if val is None:
            console.ftp_files.pop("/data/garlic_bench_mode.txt", None)
        else:
            console.ftp_files["/data/garlic_bench_mode.txt"] = val

    def fake_up_pair(_h: str, _fp: int, _pd: Path, name: str) -> dict[str, int]:
        console.ftp_files[f"/data/{name}.lora.bin"] = b"x"
        return {f"/data/{name}.lora.bin": 1}

    def fake_del_pair(_h: str, _fp: int, name: str) -> dict[str, Any]:
        console.ftp_files.pop(f"/data/{name}.lora.bin", None)
        return {"deleted": [f"/data/{name}.lora.bin"], "errors": []}

    def fake_left(_h: str, _fp: int) -> list[str]:
        return sorted(k for k in console.ftp_files if ".lora." in k)

    argv = [
        "--base-url",
        f"http://127.0.0.1:{port}",
        "--key-file",
        str(key_file),
        "--ftp-host",
        "192.168.137.2",
        "--pair-dir",
        str(pair_dir),
        "--catalog-file",
        str(cat_file),
        "--adapters",
        "qwen35-9b-terse,chart-qa-real",
        "--out",
        str(tmp / out_name),
    ]
    if sanitize is not None:
        argv += ["--sanitized-out", str(sanitize)]
    try:
        with (
            mock.patch.object(v151, "ftp_upload_bytes", side_effect=fake_up),
            mock.patch.object(v151, "ftp_delete_if_present", side_effect=fake_del),
            mock.patch.object(v151, "ftp_read_optional_bytes", side_effect=fake_read),
            mock.patch.object(v151, "ftp_write_mode", side_effect=fake_write_mode),
            mock.patch.object(v151.v150, "ftp_upload_adapter_pair", side_effect=fake_up_pair),
            mock.patch.object(v151.v150, "ftp_delete_adapter_pair", side_effect=fake_del_pair),
            mock.patch.object(v151.v150, "ftp_list_lora_leftovers", side_effect=fake_left),
        ):
            return v151.main(argv)
    finally:
        srv.shutdown()
        srv.server_close()


class Validate151Tests(unittest.TestCase):
    def test_happy_path_and_negative_controls(self) -> None:
        secret = "unit-secret-151"
        with tempfile.TemporaryDirectory(prefix="v151-test-") as td:
            tmp = Path(td)
            san = tmp / "sanitized.json"
            c_ok = _Mock151Console(secret)
            self.assertEqual(_run_with_mock(c_ok, tmp, "ok.json", sanitize=san), 0)
            san_txt = san.read_text(encoding="utf-8")
            self.assertNotIn(secret, san_txt)
            self.assertNotIn("192.168.", san_txt)
            doc = json.loads(san_txt)
            self.assertTrue(doc["ok"])
            self.assertEqual(doc["checks"]["lora_spec_fixed_paired"]["steady_flex_drift_bytes"], 0)
            self.assertEqual(doc["checks"]["lora_spec_fixed_paired"]["flex_total_span_bytes"], 3145728)
            self.assertEqual(c_ok.ftp_files, {})

            # Negative control 1: reload failure to fail closed must return rc=1
            c_bad_rel = _Mock151Console(secret, allow_bad_reload_pass=True)
            self.assertEqual(_run_with_mock(c_bad_rel, tmp, "badrel.json", sanitize=None), 1)

            # Negative control 2: flexible pool drift during spec runs must fail closed
            c_leak = _Mock151Console(secret, leak_per_spec=True)
            self.assertEqual(_run_with_mock(c_leak, tmp, "leak.json", sanitize=None), 1)

            # Negative control 3: unguarded lora_spec_fixed without LoRA must fail closed
            c_neg = _Mock151Console(secret, allow_neg_guard_200=True)
            self.assertEqual(_run_with_mock(c_neg, tmp, "neg.json", sanitize=None), 1)


if __name__ == "__main__":
    unittest.main()
