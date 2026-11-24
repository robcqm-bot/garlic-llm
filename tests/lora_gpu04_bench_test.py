#!/usr/bin/env python3
"""Unit tests for pc/lora_gpu04_bench.py (offline, deterministic)."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))

import lora_gpu04_bench as g04  # noqa: E402


def _make_stats(
    *,
    prompt_tok: int,
    comp_tok: int,
    prefill_s: float,
    decode_s: float,
    cycles: int = 0,
    proposed: int = 0,
    kept: int = 0,
    lora_pf: int = 0,
    lora_dec: int = 0,
    lora_norm: int = 0,
    flex_bytes: int = 30408704,
    samples_count: int = 1,
) -> dict[str, Any]:
    tps = (comp_tok / decode_s) if decode_s > 0 else 0.0
    return {
        "metrics": {
            "api_prompt_tokens": {"count": prompt_tok},
            "api_completion_tokens": {"count": comp_tok},
            "api_prefill_seconds": {"count": samples_count, "mean": prefill_s},
            "api_decode_seconds": {"count": samples_count, "mean": decode_s},
            "api_tokens_per_second": {"count": samples_count, "mean": tps},
            "spec_cycles": {"count": cycles},
            "spec_proposed": {"count": proposed},
            "api_spec_kept": {"count": kept},
            "api_lora_prefill_dispatches": {"count": lora_pf},
            "api_lora_decode_dispatches": {"count": lora_dec},
            "lora_normal_requests": {"count": lora_norm},
        },
        "memory": {
            "flexible_pool_available": {"bytes": flex_bytes},
            "direct_pool_total": {"bytes": 4729077760},
        },
    }


class FakeClient:
    def __init__(self, fail_on_ctx: int | None = None) -> None:
        self.active: str | None = None
        self.used = 0
        self.fail_on_ctx = fail_on_ctx
        self.bench_mode: bytes | None = None
        self.ptok = 0
        self.ctok = 0
        self.pf_sum = 0.0
        self.pf_cnt = 0
        self.dec_sum = 0.0
        self.dec_cnt = 0
        self.cyc = 0
        self.lpf = 0
        self.ldec = 0
        self.lnorm = 0
        self.lspec = 0

    def get_json(self, path: str, timeout: float = 10.0) -> dict[str, Any]:
        if path == "/health":
            return {"status": "ok", "api_job_state": "idle"}
        if path == "/v1/lora":
            rank = {"qwen35-9b-terse": 1, "chart-qa-real": 32}.get(self.active or "", 0)
            entries = (
                [{"name": self.active, "state": "active", "rank": rank, "tensors": 192, "used": self.used}]
                if self.active
                else []
            )
            return {"active": self.active, "used": self.used, "entries": entries}
        if path == "/v1/stats":
            mean_pf = self.pf_sum / self.pf_cnt if self.pf_cnt else 0.0
            mean_dec = self.dec_sum / self.dec_cnt if self.dec_cnt else 0.0
            mean_tps = (48.0 / mean_dec) if mean_dec > 0 else 0.0
            return {
                "metrics": {
                    "api_prompt_tokens": {"count": self.ptok},
                    "api_completion_tokens": {"count": self.ctok},
                    "api_prefill_seconds": {"count": self.pf_cnt, "mean": mean_pf},
                    "api_decode_seconds": {"count": self.dec_cnt, "mean": mean_dec},
                    "api_tokens_per_second": {"count": self.dec_cnt, "mean": mean_tps},
                    "spec_cycles": {"count": self.cyc},
                    "api_lora_prefill_dispatches": {"count": self.lpf},
                    "api_lora_decode_dispatches": {"count": self.ldec},
                    "lora_normal_requests": {"count": self.lnorm},
                    "lora_spec_requests": {"count": self.lspec},
                },
                "memory": {
                    "flexible_pool_available": {"bytes": 30408704},
                    "direct_pool_total": {"bytes": 4729077760},
                },
            }
        raise AssertionError(f"unexpected GET {path}")

    def post_json(self, path: str, payload: dict[str, Any]) -> dict[str, Any]:
        if path == "/v1/lora/activate":
            self.active = payload["name"]
            self.used = 196864 if self.active == "qwen35-9b-terse" else 13107456
            rank = 1 if self.active == "qwen35-9b-terse" else 32
            return {"active": self.active, "used": self.used, "rank": rank, "tensors": 192}
        if path == "/v1/lora/deactivate":
            self.active = None
            self.used = 0
            return {"active": None, "used": 0}
        if path == "/v1/chat/completions":
            content = payload["messages"][0]["content"]
            # Estimate target token count from header `[Workload=code target_tokens=N]`.
            tok = int(content.split("target_tokens=")[1].split("]")[0])
            if self.fail_on_ctx is not None and self.active is not None and tok == self.fail_on_ctx:
                raise RuntimeError("simulated PS4 turn error")
            self.ptok += tok
            self.ctok += 48
            self.pf_cnt += 1
            self.dec_cnt += 1
            self.pf_sum += 0.002 * tok
            if self.active is None and self.bench_mode is None:
                # base_mtp_k2 faster decode
                self.cyc += 24
                self.dec_sum += 48.0 / 26.0
            elif self.active is not None and self.bench_mode == b"lora_spec_fixed\n":
                self.cyc += 24
                self.dec_sum += 48.0 / 24.0
                self.lpf += 192
                self.ldec += 192 * 24
                self.lspec += 1
            else:
                # K=0 normal; rank=32 slightly slower than base_normal_k0
                self.dec_sum += 48.0 / (18.0 if self.active is None else 16.5)
                if self.active is not None:
                    self.lpf += 192
                    self.ldec += 192 * 48
                    self.lnorm += 1
            return {"choices": [{"finish_reason": "length", "message": {"content": "ok"}}]}
        raise AssertionError(f"unexpected POST {path}")

    def wait_idle(self) -> int:
        return 1


class LoraGpu04BenchTests(unittest.TestCase):
    def test_parse_helpers(self) -> None:
        self.assertEqual(g04.parse_context_sizes("64, 512, 1024, 2048"), [64, 512, 1024, 2048])
        self.assertEqual(g04.parse_csv("a, b , c"), ["a", "b", "c"])
        with self.assertRaises(ValueError):
            g04.parse_context_sizes("0,64")

    def test_summarize_scaling_deltas_and_sanitize(self) -> None:
        empty_before = _make_stats(prompt_tok=0, comp_tok=0, prefill_s=0.0, decode_s=0.0, samples_count=0)
        reply = {"choices": [{"finish_reason": "length", "message": {"content": "done"}}]}
        runs = {
            "base_mtp_k2": [
                {
                    "config": "base_mtp_k2",
                    "target_prompt_tokens": 64,
                    **__import__("ps4_gpu_profiler").compute_run_metrics(
                        empty_before,
                        _make_stats(prompt_tok=64, comp_tok=48, prefill_s=0.2, decode_s=2.0, cycles=24, proposed=48, kept=30),
                        2.25,
                        reply,
                    ),
                }
            ],
            "base_normal_k0": [
                {
                    "config": "base_normal_k0",
                    "target_prompt_tokens": 64,
                    **__import__("ps4_gpu_profiler").compute_run_metrics(
                        empty_before,
                        _make_stats(prompt_tok=64, comp_tok=48, prefill_s=0.2, decode_s=2.5),
                        2.75,
                        reply,
                    ),
                }
            ],
            "chart-qa-real": [
                {
                    "config": "chart-qa-real",
                    "target_prompt_tokens": 64,
                    **__import__("ps4_gpu_profiler").compute_run_metrics(
                        empty_before,
                        _make_stats(prompt_tok=64, comp_tok=48, prefill_s=0.22, decode_s=3.0),
                        3.25,
                        reply,
                    ),
                }
            ],
        }
        for cfg_rows in runs.values():
            for row in cfg_rows:
                d = row["derived"]
                d["prefill_tok_per_s"] = round(d["prompt_tokens"] / d["prefill_seconds"], 3)
                d["lora_prefill_dispatches"] = 192 if row["config"] == "chart-qa-real" else 0
                d["lora_decode_dispatches"] = 9216 if row["config"] == "chart-qa-real" else 0

        summary = g04.summarize_gpu04_scaling(
            runs, {"chart-qa-real": {"rank": 32, "used_bytes": 13107456, "tensors": 192}}
        )
        c_row = summary["configs"]["chart-qa-real"]["by_target_tokens"]["64"]
        # 16.0 tok/s vs 19.2 tok/s => -16.67%
        self.assertEqual(c_row["decode_tok_s_delta_vs_base_normal_pct"], -16.67)
        # 16.0 tok/s vs 24.0 tok/s => -33.33%
        self.assertEqual(c_row["decode_tok_s_delta_vs_base_mtp_pct"], -33.33)
        self.assertEqual(c_row["prefill_ms_delta_vs_base_normal_pct"], 10.0)

        sanitized = g04.sanitize_report({"base_url": "http://192.168.137.2:8080", "summary": summary})
        self.assertEqual(sanitized["base_url"], "http://192.0.2.1:8080")
        self.assertNotIn("192.168.", json.dumps(sanitized))

    def test_matrix_happy_path_and_cleanup_on_failure(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            td = Path(tmp)
            pair_dir = td / "pair"
            pair_dir.mkdir()
            for name in ("qwen35-9b-terse", "chart-qa-real"):
                (pair_dir / f"{name}.lora.bin").write_bytes(b"bin")
                (pair_dir / f"{name}.lora.json").write_text("{}", encoding="utf-8")

            client = FakeClient()
            staged: set[str] = set()
            deleted: list[str] = []

            def fake_upload(_h: str, _fp: int, _pd: Path, name: str) -> dict[str, int]:
                staged.add(name)
                return {f"/data/{name}.lora.bin": 3}

            def fake_delete(_h: str, _fp: int, name: str) -> dict[str, Any]:
                staged.discard(name)
                deleted.append(name)
                return {"deleted": [f"/data/{name}.lora.bin"], "errors": []}

            def fake_set_mode(_h: str, _fp: int, val: bytes | None) -> None:
                client.bench_mode = val

            out_file = td / "out.json"
            report = g04.run_gpu04_lora_matrix(
                host="192.168.137.2",
                port=8080,
                ftp_port=2121,
                key="dummy",
                pair_dir=pair_dir,
                adapters=["qwen35-9b-terse", "chart-qa-real"],
                context_sizes=[64, 512],
                workload="code",
                max_tokens=48,
                seed=17,
                out_path=out_file,
                include_lora_spec_fixed=True,
                client_factory=lambda _u, _k: client,
                ftp_fetch_mode=lambda _h, _fp: client.bench_mode,
                ftp_set_mode=fake_set_mode,
                ftp_upload_pair=fake_upload,
                ftp_delete_pair=fake_delete,
                ftp_leftovers=lambda _h, _fp: sorted(staged),
            )
            self.assertTrue(report["complete"])
            self.assertEqual(
                set(report["runs"].keys()),
                {
                    "base_mtp_k2",
                    "base_normal_k0",
                    "qwen35-9b-terse",
                    "qwen35-9b-terse:lora_spec_fixed",
                    "chart-qa-real",
                    "chart-qa-real:lora_spec_fixed",
                },
            )
            self.assertEqual(report["summary"]["configs"]["chart-qa-real"]["rank"], 32)
            self.assertEqual(report["summary"]["configs"]["chart-qa-real:lora_spec_fixed"]["by_target_tokens"]["64"]["lora_decode_dispatches"], 4608)
            self.assertIsNone(client.active)
            self.assertEqual(client.used, 0)
            self.assertIsNone(client.bench_mode)
            self.assertEqual(staged, set())
            self.assertEqual(deleted, ["qwen35-9b-terse", "chart-qa-real"])
            self.assertTrue(out_file.is_file())

            # Failure during active adapter turn must still deactivate, delete FTP pair, and restore bench_mode.
            bad_client = FakeClient(fail_on_ctx=512)
            bad_staged: set[str] = set()
            with self.assertRaises(RuntimeError):
                g04.run_gpu04_lora_matrix(
                    host="192.168.137.2",
                    port=8080,
                    ftp_port=2121,
                    key="dummy",
                    pair_dir=pair_dir,
                    adapters=["chart-qa-real"],
                    context_sizes=[64, 512],
                    workload="code",
                    max_tokens=48,
                    seed=17,
                    out_path=td / "fail.json",
                    client_factory=lambda _u, _k: bad_client,
                    ftp_fetch_mode=lambda _h, _fp: bad_client.bench_mode,
                    ftp_set_mode=lambda _h, _fp, v: setattr(bad_client, "bench_mode", v),
                    ftp_upload_pair=lambda _h, _fp, _pd, n: (bad_staged.add(n) or {n: 1}),
                    ftp_delete_pair=lambda _h, _fp, n: (bad_staged.discard(n) or {"deleted": [n], "errors": []}),
                    ftp_leftovers=lambda _h, _fp: sorted(bad_staged),
                )
            self.assertIsNone(bad_client.active)
            self.assertEqual(bad_client.used, 0)
            self.assertIsNone(bad_client.bench_mode)
            self.assertEqual(bad_staged, set())


if __name__ == "__main__":
    unittest.main()
