"""Unit tests for pc/ps4_gpu_profiler.py with an in-process mock HTTP server."""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.ps4_gpu_profiler as profiler  # noqa: E402


class _MockConsole:
    def __init__(self, expected_key: str) -> None:
        self.expected_key = expected_key
        self.health_calls = 0
        self.state = {
            "prompt_tokens": 100,
            "completion_tokens": 50,
            "cycles": 10,
            "proposed": 40,
            "kept": 30,
            "draft_ms": 50,
            "verify_ms": 500,
            "prefill_sum": 0.4,
            "prefill_cnt": 1,
            "decode_sum": 2.0,
            "decode_cnt": 1,
            "tps_sum": 40.0,
            "tps_cnt": 1,
            "acc_sum": 0.75,
            "acc_cnt": 1,
        }
        self.req_index = 0

    def stats_payload(self) -> dict:
        s = self.state
        return {
            "ts": 10.0 + self.req_index,
            "memory": {
                "direct_pool_total": {"bytes": 4831838208},
                "flexible_pool_available": {"bytes": 30408704},
            },
            "metrics": {
                "api_prefill_attempts": {"count": self.req_index + 1},
                "api_prompt_tokens": {"count": s["prompt_tokens"]},
                "api_completion_tokens": {"count": s["completion_tokens"]},
                "spec_cycles": {"count": s["cycles"]},
                "spec_proposed": {"count": s["proposed"]},
                "api_spec_kept": {"count": s["kept"]},
                "spec_gpu_draft_ms": {"count": s["draft_ms"]},
                "spec_gpu_verify_ms": {"count": s["verify_ms"]},
                "api_prefill_seconds": {"count": s["prefill_cnt"], "mean": s["prefill_sum"] / s["prefill_cnt"]},
                "api_decode_seconds": {"count": s["decode_cnt"], "mean": s["decode_sum"] / s["decode_cnt"]},
                "api_tokens_per_second": {"count": s["tps_cnt"], "mean": s["tps_sum"] / s["tps_cnt"]},
                "spec_acceptance_rate": {"count": s["acc_cnt"], "mean": s["acc_sum"] / s["acc_cnt"]},
            },
        }


def _make_handler(console: _MockConsole):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args) -> None:  # noqa: A002
            return

        def _auth_ok(self) -> bool:
            return self.headers.get("Authorization") == f"Bearer {console.expected_key}"

        def _reply(self, code: int, obj: dict) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:  # noqa: N802
            if not self._auth_ok():
                self._reply(401, {"error": "unauthorized"})
                return
            if self.path == "/health":
                console.health_calls += 1
                state = "running" if console.health_calls % 3 == 2 else "idle"
                self._reply(200, {"status": "ok", "api_job_state": state})
            elif self.path == "/v1/stats":
                self._reply(200, console.stats_payload())
            elif self.path == "/v1/lora":
                self._reply(200, {"active": None, "budget": 16 << 20, "policy_budget": 16 << 20, "used": 0, "arena_high_water": 0, "entries": []})
            else:
                self._reply(404, {"error": "not found"})

        def do_POST(self) -> None:  # noqa: N802
            if not self._auth_ok():
                self._reply(401, {"error": "unauthorized"})
                return
            n = int(self.headers.get("Content-Length", "0"))
            body = json.loads(self.rfile.read(n).decode("utf-8"))
            console.req_index += 1
            ptok = max(20, len(body["messages"][0]["content"]) // 4)
            ctok = int(body.get("max_tokens", 64))
            # Slightly higher tps in later requests to test drift calculation.
            tps = 40.0 + (console.req_index * 0.5)
            pref = 0.2 + ptok * 0.0005
            dec = ctok / tps
            s = console.state
            s["prompt_tokens"] += ptok
            s["completion_tokens"] += ctok
            s["cycles"] += 32
            s["proposed"] += 128
            s["kept"] += 96
            s["draft_ms"] += 180
            s["verify_ms"] += 2100
            s["prefill_sum"] += pref
            s["prefill_cnt"] += 1
            s["decode_sum"] += dec
            s["decode_cnt"] += 1
            s["tps_sum"] += tps
            s["tps_cnt"] += 1
            s["acc_sum"] += 0.75
            s["acc_cnt"] += 1
            self._reply(
                200,
                {
                    "id": f"chatcmpl-{console.req_index}",
                    "choices": [{"index": 0, "message": {"role": "assistant", "content": "ok"}, "finish_reason": "stop"}],
                    "usage": {"prompt_tokens": ptok, "completion_tokens": ctok},
                },
            )

    return Handler


class Ps4GpuProfilerTests(unittest.TestCase):
    def test_sample_delta_recovery_and_modes(self) -> None:
        key = "secret-unit-test-key-123"
        console = _MockConsole(key)
        srv = ThreadingHTTPServer(("127.0.0.1", 0), _make_handler(console))
        th = threading.Thread(target=srv.serve_forever, daemon=True)
        th.start()
        try:
            url = f"http://127.0.0.1:{srv.server_address[1]}"
            with tempfile.TemporaryDirectory() as tmp:
                tmp_path = Path(tmp)
                key_file = tmp_path / "key.txt"
                key_file.write_text(key + "\n", encoding="utf-8")
                sweep_out = tmp_path / "sweep.json"
                san_out = tmp_path / "sweep-san.json"
                rc = profiler.main(
                    [
                        "--base-url", url,
                        "--key-file", str(key_file),
                        "--mode", "gpu04-sweep",
                        "--sizes", "short,med",
                        "--workloads", "code,prose",
                        "--max-tokens", "64",
                        "--out", str(sweep_out),
                        "--sanitized-out", str(san_out),
                    ]
                )
                self.assertEqual(rc, 0)
                sweep_raw = sweep_out.read_text(encoding="utf-8")
                self.assertNotIn(key, sweep_raw)
                sweep = json.loads(sweep_raw)
                self.assertEqual(len(sweep["runs"]), 4)
                first = sweep["runs"][0]["derived"]
                self.assertAlmostEqual(first["decode_tok_per_s"], 40.5, places=3)
                self.assertEqual(first["spec_cycles"], 32)
                self.assertEqual(first["flexible_pool_available_bytes"], 30408704)
                san = json.loads(san_out.read_text(encoding="utf-8"))
                self.assertEqual(san["base_url"], "http://<ps4-lan>:8080")
                self.assertNotIn("counters", san["runs"][0])

                drift_out = tmp_path / "drift.json"
                rc2 = profiler.main(
                    [
                        "--base-url", url,
                        "--key-file", str(key_file),
                        "--mode", "gpu01-drift",
                        "--runs", "8",
                        "--max-tokens", "64",
                        "--out", str(drift_out),
                    ]
                )
                self.assertEqual(rc2, 0)
                drift = json.loads(drift_out.read_text(encoding="utf-8"))
                self.assertEqual(drift["summary"]["runs"], 8)
                self.assertGreater(drift["summary"]["decode_tok_s_drift_pct"], 0.0)
                self.assertEqual(drift["summary"]["flex_free_drift_bytes"], 0)

                slept: list[float] = []
                client = profiler.ProfilerClient(url, key)
                pt_direct = profiler.run_gpu02_power_transitions(
                    client,
                    idle_gaps=[2.0, 5.0],
                    warmup_runs=1,
                    warm_runs=2,
                    max_tokens=32,
                    seed=42,
                    sleep_fn=lambda s: slept.append(s),
                )
                self.assertEqual(slept, [2.0, 5.0])
                self.assertEqual(pt_direct["summary"]["pairs_count"], 2)
                self.assertEqual(pt_direct["summary"]["warm_baseline_runs"], 2)
                self.assertIn("cold_minus_warm_median_wall_ms", pt_direct["summary"])
                self.assertIn("PENDING_HARDWARE", pt_direct["summary"]["hardware_registers_status"])
                self.assertEqual(pt_direct["summary"]["flex_free_drift_bytes"], 0)

                pt_out = tmp_path / "pt.json"
                pt_san_out = tmp_path / "pt-san.json"
                rc3 = profiler.main(
                    [
                        "--url", url,
                        "--key-file", str(key_file),
                        "--mode", "power-transitions",
                        "--idle-gaps", "0,0",
                        "--warmup-runs", "1",
                        "--warm-runs", "2",
                        "--max-tokens", "32",
                        "--seed", "42",
                        "--out", str(pt_out),
                        "--sanitized-out", str(pt_san_out),
                    ]
                )
                self.assertEqual(rc3, 0)
                pt_san = json.loads(pt_san_out.read_text(encoding="utf-8"))
                self.assertEqual(pt_san["base_url"], "http://<ps4-lan>:8080")
                self.assertEqual(len(pt_san["pairs"]), 2)
                self.assertEqual(pt_san["runs"][0]["phase"], "warmup")
                self.assertEqual(pt_san["runs"][3]["phase"], "cold_wake")
        finally:
            srv.shutdown()
            srv.server_close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
