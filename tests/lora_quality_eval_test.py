"""Unit tests for pc/lora_quality_eval.py."""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.lora_quality_eval as qeval  # noqa: E402


class _MockLoraConsole:
    def __init__(self, key: str) -> None:
        self.key = key
        self.active: str | None = None
        self.used = 0
        self.hw = 0
        self.budget = 16 << 20
        self.sizes = {
            "chart-qa-real": 13107456,
            "qwen35-9b-terse": 164096,
            "chaincheck-judge": 6553856,
        }
        self.simulate_frag = False
        self.mid_pinned = False
        self.fail_on_adapter_chat = False
        self.bench_mode = "normal"
        self.cnt = 0
        self.last_system: str | None = None
        self.stats = {
            "api_completion_tokens": 0,
            "api_prompt_tokens": 0,
            "api_lora_prefill_dispatches": 0,
            "api_lora_decode_dispatches": 0,
            "spec_cycles": 0,
            "spec_proposed": 0,
            "api_spec_kept": 0,
            "tps_sum": 0.0,
            "tps_cnt": 0,
        }


def _handler(console: _MockLoraConsole):
    class H(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args) -> None:  # noqa: A002
            return

        def _ok(self) -> bool:
            return self.headers.get("Authorization") == f"Bearer {console.key}"

        def _reply(self, code: int, obj: dict) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:  # noqa: N802
            if not self._ok():
                self._reply(401, {"error": "unauthorized"})
                return
            if self.path == "/health":
                self._reply(200, {"status": "ok", "api_job_state": "idle"})
            elif self.path == "/v1/lora":
                entries = [{"name": console.active, "state": "active", "reserved": console.used, "refs": 0}] if console.active else []
                self._reply(200, {"active": console.active, "budget": 16 << 20, "policy_budget": 16 << 20, "used": console.used, "arena_high_water": console.hw, "entries": entries})
            elif self.path == "/v1/stats":
                c = console.stats
                mean_tps = c["tps_sum"] / c["tps_cnt"] if c["tps_cnt"] else 0.0
                self._reply(
                    200,
                    {
                        "ts": float(console.cnt),
                        "memory": {"flexible_pool_available": {"bytes": 30408704}},
                        "metrics": {
                            "api_completion_tokens": {"count": c["api_completion_tokens"]},
                            "api_prompt_tokens": {"count": c["api_prompt_tokens"]},
                            "api_lora_prefill_dispatches": {"count": c["api_lora_prefill_dispatches"]},
                            "api_lora_decode_dispatches": {"count": c["api_lora_decode_dispatches"]},
                            "spec_cycles": {"count": c["spec_cycles"]},
                            "spec_proposed": {"count": c["spec_proposed"]},
                            "api_spec_kept": {"count": c["api_spec_kept"]},
                            **({"api_tokens_per_second": {"count": c["tps_cnt"], "mean": mean_tps}} if c["tps_cnt"] else {}),
                        },
                    },
                )
            else:
                self._reply(404, {"error": "not found"})

        def do_POST(self) -> None:  # noqa: N802
            if not self._ok():
                self._reply(401, {"error": "unauthorized"})
                return
            n = int(self.headers.get("Content-Length", "0"))
            body = json.loads(self.rfile.read(n).decode("utf-8")) if n else {}
            if self.path == "/v1/lora/activate":
                nm = body["name"]
                need = console.sizes.get(nm, 1048576)
                if console.active != nm:
                    if console.used + need > console.budget:
                        self._reply(409, {"ok": False, "error": f"staging needs {need} bytes and the budget has {console.budget - console.used} left"})
                        return
                    if console.simulate_frag and console.mid_pinned and nm == "chart-qa-real":
                        self._reply(409, {"ok": False, "error": "the allocator refused the reservation"})
                        return
                    console.mid_pinned = (console.active == "chaincheck-judge" and nm == "qwen35-9b-terse")
                    console.hw = max(console.hw, console.used + need)
                    console.used = need
                    console.active = nm
                self._reply(200, {"ok": True, "active": console.active})
            elif self.path == "/v1/lora/deactivate":
                console.active = None
                console.used = 0
                console.mid_pinned = False
                self._reply(200, {"ok": True, "active": None})
            elif self.path == "/v1/chat/completions":
                if console.bench_mode == "lora_spec_fixed" and console.active is None:
                    self._reply(
                        503,
                        {
                            "error": {
                                "message": "lora_spec_fixed requires an active LoRA adapter.",
                                "type": "server_error",
                                "code": "lora_spec_requires_adapter",
                            }
                        },
                    )
                    return
                if console.fail_on_adapter_chat and console.active is not None:
                    self._reply(500, {"error": {"message": "injected failure", "type": "server_error", "code": "injected"}})
                    return
                msgs = body["messages"]
                console.last_system = msgs[0]["content"] if msgs and msgs[0].get("role") == "system" else None
                prompt = msgs[-1]["content"]
                # Find matching task answer; simulate adapter getting one extra question right and base getting q02 wrong.
                ans = "unknown"
                for item in qeval.CHART_QA_TASKS + qeval.MATH_TERSE_TASKS + qeval.CHAINCHECK_RAG_TASKS:
                    if item["prompt"] == prompt:
                        if item["id"] == "q02_diff" and console.active is None:
                            ans = "999"
                        elif item["id"] == "cc04_yes_edited_capital" and console.active != "chaincheck-judge":
                            ans = "no"
                        else:
                            ans = f"Final: {item['expected']}" if item["id"].startswith("m") else item["expected"]
                        break
                console.cnt += 1
                console.stats["api_prompt_tokens"] += 40
                console.stats["api_completion_tokens"] += 10 if (console.active == "qwen35-9b-terse") else (15 if prompt.endswith("line.") else 4)
                console.stats["tps_cnt"] += 1
                if console.active and console.bench_mode == "lora_spec_fixed":
                    console.stats["tps_sum"] += 46.0
                    console.stats["spec_cycles"] += 4
                    console.stats["spec_proposed"] += 8
                    console.stats["api_spec_kept"] += 7
                else:
                    console.stats["tps_sum"] += 22.0 if console.active else 40.0
                if console.active:
                    console.stats["api_lora_prefill_dispatches"] += 16
                    console.stats["api_lora_decode_dispatches"] += 64
                self._reply(
                    200,
                    {
                        "id": f"chat-{console.cnt}",
                        "choices": [{"index": 0, "message": {"role": "assistant", "content": ans}, "finish_reason": "stop"}],
                    },
                )

    return H


class LoraQualityEvalTests(unittest.TestCase):
    def test_scoring_and_paired_run(self) -> None:
        self.assertTrue(qeval.score_response("The result is 1,900.", "1900", "int")["matched"])
        self.assertFalse(qeval.score_response("1901", "1900", "int")["matched"])
        self.assertTrue(qeval.score_response("eu-central", "eu-central", "str")["matched"])
        self.assertFalse(qeval.score_response("us-east", "eu-central", "str")["matched"])

        key = "unit-lora-eval-key-789"
        console = _MockLoraConsole(key)
        srv = ThreadingHTTPServer(("127.0.0.1", 0), _handler(console))
        th = threading.Thread(target=srv.serve_forever, daemon=True)
        th.start()
        try:
            url = f"http://127.0.0.1:{srv.server_address[1]}"
            with tempfile.TemporaryDirectory() as tmp:
                tmp_path = Path(tmp)
                key_file = tmp_path / "key.txt"
                key_file.write_text(key, encoding="utf-8")
                out = tmp_path / "eval.json"
                rc = qeval.main(
                    [
                        "--base-url", url,
                        "--key-file", str(key_file),
                        "--adapter-name", "chart-qa-real",
                        "--out", str(out),
                    ]
                )
                self.assertEqual(rc, 0)
                raw = out.read_text(encoding="utf-8")
                self.assertNotIn(key, raw)
                rep = json.loads(raw)
                s = rep["summary"]
                self.assertEqual(s["base_before_correct"], 9)
                self.assertEqual(s["adapter_correct"], 10)
                self.assertTrue(s["quality_improvement_demonstrated"])
                self.assertEqual(s["adapter_diverged_from_base"], 1)
                self.assertEqual(s["base_exact_restored"], 10)
                self.assertEqual(s["arena_high_water"], 13107456)
                self.assertEqual(s["post_deactivate_used"], 0)

                out2 = tmp_path / "hotswap.json"
                rc2 = qeval.main(
                    [
                        "--base-url", url,
                        "--key-file", str(key_file),
                        "--swap-from", "chart-qa-real",
                        "--adapter-name", "qwen35-9b-terse",
                        "--suite", "math-terse",
                        "--out", str(out2),
                    ]
                )
                self.assertEqual(rc2, 0)
                rep2 = json.loads(out2.read_text(encoding="utf-8"))
                s2 = rep2["summary"]
                self.assertTrue(s2["hotswap_tested"])
                self.assertEqual(s2["swap_from"], "chart-qa-real")
                self.assertEqual(s2["adapter_correct"], 6)
                self.assertLess(s2["completion_tokens_delta_pct"], 0.0)

                # ChainCheck yesno scoring + system prompt + 12 balanced tasks
                self.assertEqual(len(qeval.CHAINCHECK_RAG_TASKS), 12)
                self.assertTrue(qeval.score_response("Yes.", "yes", "yesno")["matched"])
                self.assertFalse(qeval.score_response("Yes.", "no", "yesno")["matched"])
                self.assertTrue(qeval.score_response("no, broken bridge", "no", "yesno")["matched"])
                out3 = tmp_path / "chaincheck.json"
                rc3 = qeval.main(
                    [
                        "--url", url,
                        "--key-file", str(key_file),
                        "--adapter", "chaincheck-judge",
                        "--suite", "chaincheck-rag",
                        "--max-tokens", "8",
                        "--seed", "42",
                        "--out", str(out3),
                    ]
                )
                self.assertEqual(rc3, 0)
                self.assertEqual(console.last_system, qeval.CHAINCHECK_SYSTEM)
                rep3 = json.loads(out3.read_text(encoding="utf-8"))
                self.assertEqual(rep3["summary"]["base_before_correct"], 11)
                self.assertEqual(rep3["summary"]["adapter_correct"], 12)
                self.assertEqual(rep3["summary"]["base_exact_restored"], 12)

                # 3-specialist round-robin --swap-chain + fail-closed --overflow-check-pair
                out4 = tmp_path / "swap3.json"
                rc4 = qeval.main(
                    [
                        "--url", url,
                        "--key-file", str(key_file),
                        "--swap-chain", "chart-qa-real,qwen35-9b-terse,chaincheck-judge,qwen35-9b-terse",
                        "--cycles", "2",
                        "--overflow-check-pair", "chart-qa-real,chaincheck-judge",
                        "--max-tokens", "64",
                        "--seed", "42",
                        "--out", str(out4),
                    ]
                )
                self.assertEqual(rc4, 0)
                rep4 = json.loads(out4.read_text(encoding="utf-8"))
                s4 = rep4["summary"]
                self.assertEqual(s4["total_hops"], 8)
                self.assertTrue(s4["all_hops_dispatched"])
                self.assertTrue(s4["all_reentries_repeatable"])
                self.assertTrue(s4["overflow_guard_passed"])
                self.assertEqual(rep4["overflow_probe"]["http_status"], 409)
                self.assertEqual(s4["base_exact_restored"], len(qeval.BASE_PROBE_TASKS))
                self.assertEqual(s4["post_deactivate_used"], 0)
                self.assertEqual(s4["defrag_fallback_count"], 0)

                # Simulate PS4 1.49 external arena fragmentation: fail-closed by default, recovers with --allow-defrag-deactivate.
                console.simulate_frag = True
                out5 = tmp_path / "swap3-frag-fail.json"
                with self.assertRaisesRegex(RuntimeError, "allocator refused"):
                    qeval.main(
                        [
                            "--url", url,
                            "--key-file", str(key_file),
                            "--swap-chain", "chart-qa-real,qwen35-9b-terse,chaincheck-judge,qwen35-9b-terse",
                            "--cycles", "2",
                            "--out", str(out5),
                        ]
                    )
                out6 = tmp_path / "swap3-frag-ok.json"
                rc6 = qeval.main(
                    [
                        "--url", url,
                        "--key-file", str(key_file),
                        "--swap-chain", "chart-qa-real,qwen35-9b-terse,chaincheck-judge,qwen35-9b-terse",
                        "--cycles", "2",
                        "--allow-defrag-deactivate",
                        "--overflow-check-pair", "chart-qa-real,chaincheck-judge",
                        "--out", str(out6),
                    ]
                )
                self.assertEqual(rc6, 0)
                rep6 = json.loads(out6.read_text(encoding="utf-8"))
                self.assertEqual(rep6["summary"]["defrag_fallback_count"], 1)
                self.assertEqual(rep6["hops"][4]["direct_409_error"], "the allocator refused the reservation")
                self.assertTrue(rep6["hops"][4]["defrag_fallback"])
                self.assertTrue(rep6["summary"]["overflow_guard_passed"])
        finally:
            srv.shutdown()
            srv.server_close()

    def test_adapter_bench_mode_pair_swap_and_error_restore(self) -> None:
        key = "unit-lora-spec-key-321"
        console = _MockLoraConsole(key)
        srv = ThreadingHTTPServer(("127.0.0.1", 0), _handler(console))
        th = threading.Thread(target=srv.serve_forever, daemon=True)
        th.start()
        mode_store: dict[str, bytes | None] = {"value": b"fixed\n"}
        writes: list[bytes | None] = []

        def fake_read(host: str, port: int) -> bytes | None:
            return mode_store["value"]

        def fake_write(host: str, port: int, val: bytes | None) -> None:
            writes.append(val)
            mode_store["value"] = val
            console.bench_mode = val.decode("ascii").strip() if val is not None else "normal"

        console.bench_mode = "fixed"
        try:
            url = f"http://127.0.0.1:{srv.server_address[1]}"
            with (
                tempfile.TemporaryDirectory() as tmp,
                mock.patch.object(qeval, "_ftp_read_mode", side_effect=fake_read),
                mock.patch.object(qeval, "_ftp_write_mode", side_effect=fake_write),
            ):
                tmp_path = Path(tmp)
                key_file = tmp_path / "key.txt"
                key_file.write_text(key, encoding="utf-8")

                # 1. Paired evaluation with --adapter-bench-mode lora_spec_fixed (prior mode fixed\n restored before deactivate).
                out_pair = tmp_path / "pair-spec.json"
                san_pair = tmp_path / "pair-spec-san.json"
                rc = qeval.main(
                    [
                        "--base-url", url,
                        "--key-file", str(key_file),
                        "--adapter-name", "qwen35-9b-terse",
                        "--suite", "math-terse",
                        "--adapter-bench-mode", "lora_spec_fixed",
                        "--ftp-host", "127.0.0.1",
                        "--out", str(out_pair),
                        "--sanitized-out", str(san_pair),
                    ]
                )
                self.assertEqual(rc, 0)
                self.assertEqual(writes, [b"lora_spec_fixed\n", b"fixed\n"])
                self.assertEqual(mode_store["value"], b"fixed\n")
                self.assertEqual(console.bench_mode, "fixed")
                rep = json.loads(out_pair.read_text(encoding="utf-8"))
                s = rep["summary"]
                self.assertEqual(s["adapter_bench_mode"], "lora_spec_fixed")
                self.assertTrue(s["bench_mode_restored"])
                self.assertEqual(s["adapter_spec_accept_rate"], 0.875)
                self.assertIsNone(rep["passes"]["base_before"]["items"][0]["spec_accept_rate"])
                self.assertEqual(rep["passes"]["adapter"]["items"][0]["spec_proposed"], 8)
                self.assertEqual(rep["passes"]["adapter"]["items"][0]["spec_kept"], 7)
                self.assertEqual(rep["passes"]["adapter"]["items"][0]["spec_accept_rate"], 0.875)
                self.assertEqual(json.loads(san_pair.read_text(encoding="utf-8"))["base_url"], "http://<ps4-lan>:8080")

                # 2. Swap chain with --adapter-bench-mode lora_spec_fixed when prior mode was absent (None).
                writes.clear()
                mode_store["value"] = None
                console.bench_mode = "normal"
                out_swap = tmp_path / "swap-spec.json"
                rc2 = qeval.main(
                    [
                        "--base-url", url,
                        "--key-file", str(key_file),
                        "--swap-chain", "chart-qa-real,qwen35-9b-terse,chaincheck-judge,qwen35-9b-terse",
                        "--cycles", "2",
                        "--overflow-check-pair", "chart-qa-real,chaincheck-judge",
                        "--adapter-bench-mode", "lora_spec_fixed",
                        "--ftp-host", "127.0.0.1",
                        "--out", str(out_swap),
                    ]
                )
                self.assertEqual(rc2, 0)
                self.assertEqual(writes, [b"lora_spec_fixed\n", None])
                self.assertIsNone(mode_store["value"])
                self.assertEqual(console.bench_mode, "normal")
                rep2 = json.loads(out_swap.read_text(encoding="utf-8"))
                s2 = rep2["summary"]
                self.assertEqual(s2["adapter_bench_mode"], "lora_spec_fixed")
                self.assertTrue(s2["bench_mode_restored"])
                self.assertEqual(s2["median_hop_spec_accept_rate"], 0.875)
                self.assertTrue(s2["overflow_guard_passed"])
                self.assertEqual(rep2["hops"][0]["spec_proposed"], 8)
                self.assertEqual(rep2["hops"][0]["spec_kept"], 7)

                # 3. Error rollback in evaluate_pair: exception during adapter chat must restore prior mode & deactivate.
                writes.clear()
                mode_store["value"] = b"fixed\n"
                console.bench_mode = "fixed"
                console.fail_on_adapter_chat = True
                with self.assertRaises(RuntimeError):
                    qeval.main(
                        [
                            "--base-url", url,
                            "--key-file", str(key_file),
                            "--adapter-name", "qwen35-9b-terse",
                            "--suite", "math-terse",
                            "--adapter-bench-mode", "lora_spec_fixed",
                            "--ftp-host", "127.0.0.1",
                            "--out", str(tmp_path / "err-pair.json"),
                        ]
                    )
                self.assertEqual(writes, [b"lora_spec_fixed\n", b"fixed\n"])
                self.assertIsNone(console.active)
                console.fail_on_adapter_chat = False

                # 4. Error rollback in evaluate_swap_chain: 409 on hop 5 must restore None & deactivate.
                writes.clear()
                mode_store["value"] = None
                console.bench_mode = "normal"
                console.simulate_frag = True
                with self.assertRaisesRegex(RuntimeError, "allocator refused"):
                    qeval.main(
                        [
                            "--base-url", url,
                            "--key-file", str(key_file),
                            "--swap-chain", "chart-qa-real,qwen35-9b-terse,chaincheck-judge,qwen35-9b-terse",
                            "--cycles", "2",
                            "--adapter-bench-mode", "lora_spec_fixed",
                            "--ftp-host", "127.0.0.1",
                            "--out", str(tmp_path / "err-swap.json"),
                        ]
                    )
                self.assertEqual(writes, [b"lora_spec_fixed\n", None])
                self.assertIsNone(console.active)
        finally:
            srv.shutdown()
            srv.server_close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
