#!/usr/bin/env python3
"""Unit tests for pc/validate_153_hardware.py (offline mock HTTP + FTP)."""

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

import pc.validate_153_hardware as v153  # noqa: E402


class _Mock153Console:
    def __init__(
        self,
        key: str,
        *,
        ignore_killswitch: bool = False,
        allow_bad_firewall_reload: bool = False,
    ) -> None:
        self.key = key
        self.ignore_killswitch = ignore_killswitch
        self.allow_bad_firewall_reload = allow_bad_firewall_reload
        self.lock = threading.Lock()
        self.gpu_running = False
        self.active: str | None = None
        self.used = 0
        self.ftp_files: dict[str, bytes] = {}
        self.fw_rules = 0
        self.fw_redact = 0
        self.clients: dict[str, tuple[str, str, int, int, int]] = {}
        self.seen_tokens: list[str] = []
        self.chat_count = 0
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


def _make_handler(console: _Mock153Console):
    paths = {p: {} for p in v153.EXPECTED_ROUTES_153}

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
                self._send(200, {"openapi": "3.1.0", "info": {"version": "1.53"}, "paths": paths})
            elif self.path == "/v1/lora":
                with console.lock:
                    act, used = console.active, console.used
                self._send(200, {"active": act, "budget": 16777216, "used": used, "entries": []})
            elif self.path == "/v1/stats":
                with console.lock:
                    flex = 33554432 if console.chat_count < 2 else 30408704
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

            if self.path == "/v1/sidecar/reload":
                with console.lock:
                    fw_data = console.ftp_files.get(v153.FIREWALL_REMOTE_PATH)
                    rules, redacts = 0, 0
                    if fw_data:
                        lines = [l.strip() for l in fw_data.decode("utf-8", errors="replace").splitlines() if l.strip()]
                        for line in lines:
                            if line.startswith("#"):
                                continue
                            if line.startswith(("allow ", "deny ")):
                                rules += 1
                            elif line.startswith("redact "):
                                redacts += 1
                            else:
                                if console.allow_bad_firewall_reload:
                                    continue
                                self._send(400, {"error": {"code": "invalid_firewall_policy"}})
                                return
                    next_clients: dict[str, tuple[str, str, int, int, int]] = {}
                    rejected = 0
                    sc_data = console.ftp_files.get(v153.SIDECAR_CLIENTS_REMOTE_PATH)
                    if sc_data:
                        for line in sc_data.decode("utf-8", errors="replace").splitlines():
                            s = line.strip()
                            if not s or s.startswith("#"):
                                continue
                            parts = s.split()
                            if len(parts) == 6:
                                app_id, principal, tok, mask_s, mtok_s, mrpm_s = parts
                                next_clients[app_id] = (principal, tok, int(mask_s, 16), int(mtok_s), int(mrpm_s))
                                console.seen_tokens.append(tok)
                            else:
                                rejected += 1
                    console.fw_rules = rules
                    console.fw_redact = redacts
                    console.clients = next_clients
                    self._send(
                        200,
                        {
                            "ok": True,
                            "fw_rules": rules,
                            "fw_redact": redacts,
                            "clients": len(next_clients),
                            "rejected": rejected,
                        },
                    )
                return

            if self.path == "/v1/sidecar":
                with console.lock:
                    if console.fw_rules == 0 or not console.clients:
                        self._send(403, {"error": {"code": "sidecar_denied"}})
                        return
                    app_id = body.get("app_id", "")
                    tok = body.get("token", "")
                    op = body.get("op", "")
                    entry = console.clients.get(app_id)
                    if not entry or entry[1] != tok:
                        self._send(401, {"error": {"code": "sidecar_auth"}})
                        return
                    op_bits = {
                        "ping": 0x01,
                        "capabilities": 0x02,
                        "completion": 0x04,
                        "memory-query": 0x08,
                        "event-emit": 0x10,
                    }
                    bit = op_bits.get(op, 0)
                    if not (entry[2] & bit):
                        self._send(403, {"error": {"code": "sidecar_denied"}})
                        return
                    if op == "ping":
                        self._send(200, {"ok": True, "op": "ping", "version": 1})
                    elif op == "capabilities":
                        self._send(200, {"ok": True, "op": "capabilities", "version": 1, "ops": ["ping", "capabilities", "memory-query"]})
                    elif op == "memory-query":
                        self._send(200, {"ok": True, "op": "memory-query", "version": 1, "direct_total_bytes": 4729077760, "flex_available_bytes": 30408704})
                    else:
                        self._send(400, {"error": {"code": "unsupported"}})
                return

            if self.path == "/v1/lora/activate":
                with console.lock:
                    console.active = body["name"]
                    console.used = 164096
                self._send(200, {"ok": True, "active": body["name"]})
                return

            if self.path == "/v1/lora/deactivate":
                with console.lock:
                    console.active = None
                    console.used = 0
                self._send(200, {"ok": True, "active": None})
                return

            if self.path == "/v1/chat/completions":
                mode = console.ftp_files.get("/data/garlic_bench_mode.txt", b"").decode("ascii", errors="ignore").strip()
                kill = console.ftp_files.get(v153.LORA_SPEC_REMOTE_PATH, b"").decode("ascii", errors="ignore")
                lora_spec_default_on = console.ignore_killswitch or not kill.startswith("0")
                use_lora_spec = console.active is not None and (
                    mode == "lora_spec_fixed" or (mode == "" and lora_spec_default_on)
                )
                with console.lock:
                    console.gpu_running = True
                time.sleep(0.05)
                with console.lock:
                    console.gpu_running = False
                    console.chat_count += 1
                    console.ptok += 24
                    console.ctok += 32
                    console.pf_sum += 0.25
                    if console.active is None:
                        console.cyc += 12
                        console.prop += 24
                        console.kept += 20
                        console.dec_sum += 0.7
                        console.tps_sum += 46.5
                    elif use_lora_spec:
                        console.cyc += 12
                        console.prop += 24
                        console.kept += 20
                        console.dec_sum += 0.7
                        console.tps_sum += 46.8
                        console.lspec += 1
                        console.bm_spec += 1
                        console.lpf += 192
                        console.ldec += 96
                    else:
                        console.dec_sum += 1.3
                        console.tps_sum += 25.5
                        console.lnorm += 1
                        console.lpf += 192
                        console.ldec += 256
                self._send(200, {"choices": [{"finish_reason": "length", "message": {"content": "18*5=90\nAnswer: 157"}}]})
                return

            self._send(404, {"error": {"code": "not_found"}})

    return Handler


def _run_with_mock(console: _Mock153Console, tmp: Path, out_name: str, *, sanitize: Path | None = None, stage_collision: bool = False) -> int:
    srv = ThreadingHTTPServer(("127.0.0.1", 0), _make_handler(console))
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    port = srv.server_address[1]
    key_file = tmp / "key.txt"
    key_file.write_text(console.key, encoding="utf-8")
    pair_dir = tmp / "pair"
    pair_dir.mkdir(exist_ok=True)
    (pair_dir / "qwen35-9b-terse.lora.bin").write_bytes(b"bin")
    (pair_dir / "qwen35-9b-terse.lora.json").write_text("{}", encoding="utf-8")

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
        if stage_collision:
            console.ftp_files[f"/data/{name}.lora.bin"] = b"owner fixture"
            raise FileExistsError("fixture appeared after preflight")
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
        "--out",
        str(tmp / out_name),
    ]
    if sanitize is not None:
        argv += ["--sanitized-out", str(sanitize)]
    try:
        with (
            mock.patch.object(v153.v151, "ftp_upload_bytes", side_effect=fake_up),
            mock.patch.object(v153.v151, "ftp_delete_if_present", side_effect=fake_del),
            mock.patch.object(v153.v151, "ftp_read_optional_bytes", side_effect=fake_read),
            mock.patch.object(v153.v151, "ftp_write_mode", side_effect=fake_write_mode),
            mock.patch.object(v153.v150, "ftp_upload_adapter_pair", side_effect=fake_up_pair),
            mock.patch.object(v153.v150, "ftp_delete_adapter_pair", side_effect=fake_del_pair),
            mock.patch.object(v153.v150, "ftp_list_lora_leftovers", side_effect=fake_left),
        ):
            return v153.main(argv)
    finally:
        srv.shutdown()
        srv.server_close()


class Validate153Tests(unittest.TestCase):
    def test_staging_collision_does_not_delete_unowned_pair(self):
        console = _Mock153Console("unit-secret-153")
        with tempfile.TemporaryDirectory(prefix="v153-collision-") as td:
            with self.assertRaises(FileExistsError):
                _run_with_mock(console, Path(td), "collision.json", stage_collision=True)
        self.assertEqual(console.ftp_files, {"/data/qwen35-9b-terse.lora.bin": b"owner fixture"})
        self.assertIsNone(console.active)
    def test_happy_path_and_negative_controls(self) -> None:
        secret = "unit-secret-153"
        with tempfile.TemporaryDirectory(prefix="v153-test-") as td:
            tmp = Path(td)
            san = tmp / "sanitized.json"
            c_ok = _Mock153Console(secret)
            self.assertEqual(_run_with_mock(c_ok, tmp, "ok.json", sanitize=san), 0)
            raw_txt = (tmp / "ok.json").read_text(encoding="utf-8")
            san_txt = san.read_text(encoding="utf-8")
            self.assertNotIn(secret, san_txt)
            self.assertNotIn("192.168.", san_txt)
            self.assertTrue(c_ok.seen_tokens)
            for tok in c_ok.seen_tokens:
                self.assertNotIn(tok, raw_txt)
                self.assertNotIn(tok, san_txt)
            doc = json.loads(san_txt)
            self.assertTrue(doc["ok"])
            self.assertEqual(doc["checks"]["steady_flex_drift_bytes"], 0)
            self.assertTrue(doc["checks"]["lora_spec_default_and_killswitch"]["passed"])
            self.assertTrue(doc["checks"]["sidecar_reload_and_live_200"]["passed"])
            self.assertEqual(c_ok.ftp_files, {})

            # Negative control 1: kill-switch ignored -> rc=1
            c_kill = _Mock153Console(secret, ignore_killswitch=True)
            self.assertEqual(_run_with_mock(c_kill, tmp, "kill-fail.json", sanitize=None), 1)

            # Negative control 2: malformed firewall reload fails to return 400 -> rc=1
            c_fw = _Mock153Console(secret, allow_bad_firewall_reload=True)
            self.assertEqual(_run_with_mock(c_fw, tmp, "fw-fail.json", sanitize=None), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
