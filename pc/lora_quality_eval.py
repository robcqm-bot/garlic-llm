#!/usr/bin/env python3
"""Paired Base vs LoRA held-out quality & throughput evaluator (Adaptive Runtime Phase 1 / §6 #4).

Runs a deterministic 10-question Chart-QA & numeric extraction benchmark against Garlic API:
  1) Base before (`base_before`),
  2) `POST /v1/lora/activate` (optionally staging/cleaning `/data/<name>.lora.{bin,json}` over FTP),
  3) Adapter active (`adapter`),
  4) `POST /v1/lora/deactivate`,
  5) Base after (`base_after`) to verify exact deterministic restoration.

Waits for `/health` == idle between every request (safe for 1.49 post-200 race), captures
`/v1/stats` deltas and `/v1/lora` arena checkpoints, and reports quality delta honestly
without masking neutral or negative deltas.
"""

from __future__ import annotations

import argparse
import datetime
import ftplib
import io
import json
import os
import re
import statistics
import sys
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT / "pc") not in sys.path:
    sys.path.insert(0, str(ROOT / "pc"))

import ps4_gpu_profiler as prof  # noqa: E402

CHART_QA_TASKS: tuple[dict[str, Any], ...] = (
    {
        "id": "q01_bar_max",
        "kind": "str",
        "prompt": (
            "Chart data (Monthly Sales in USD thousands): Jan=120, Feb=185, Mar=164, Apr=198, May=175.\n"
            "Which month had the highest sales? Reply with only the 3-letter month abbreviation."
        ),
        "expected": "Apr",
    },
    {
        "id": "q02_diff",
        "kind": "int",
        "prompt": (
            "Chart table (Units Produced): Q1=420, Q2=515, Q3=490, Q4=610.\n"
            "How many more units were produced in Q4 than in Q1? Reply with only the integer."
        ),
        "expected": "190",
    },
    {
        "id": "q03_sum",
        "kind": "int",
        "prompt": (
            "Stacked bar chart (Server Errors by Day): Mon=12, Tue=8, Wed=19, Thu=7, Fri=14.\n"
            "What is the total number of errors from Mon through Fri? Reply with only the integer."
        ),
        "expected": "60",
    },
    {
        "id": "q04_pct",
        "kind": "int",
        "prompt": (
            "Pie chart (Budget Share Total=200): Compute=90, Storage=50, Network=40, Misc=20.\n"
            "What percentage of the total budget goes to Compute? Reply with only the integer percent (no % sign)."
        ),
        "expected": "45",
    },
    {
        "id": "q05_min",
        "kind": "str",
        "prompt": (
            "Line chart (Latency ms by Region): us-east=28, us-west=41, eu-central=23, ap-south=64.\n"
            "Which region has the lowest latency? Reply with only the exact region name."
        ),
        "expected": "eu-central",
    },
    {
        "id": "q06_mean",
        "kind": "float",
        "prompt": (
            "Bar series (Daily Active Thousands): Day1=14, Day2=18, Day3=22, Day4=26.\n"
            "What is the arithmetic mean across the 4 days? Reply with only the number."
        ),
        "expected": "20",
    },
    {
        "id": "q07_threshold_count",
        "kind": "int",
        "prompt": (
            "Line chart (CPU Temp C at hours 1..6): 58, 63, 71, 69, 74, 65.\n"
            "How many readings are strictly greater than 68 C? Reply with only the integer."
        ),
        "expected": "3",
    },
    {
        "id": "q08_ratio",
        "kind": "float",
        "prompt": (
            "Grouped chart (Passes vs Fails): SuiteA=(80,20), SuiteB=(90,10), SuiteC=(75,25).\n"
            "For SuiteB, what is the ratio Passes/Fails? Reply with only the number."
        ),
        "expected": "9",
    },
    {
        "id": "q09_second_largest",
        "kind": "str",
        "prompt": (
            "Horizontal bar (Download MiB): Alpha=412, Beta=789, Gamma=655, Delta=530.\n"
            "Which item is the second largest? Reply with only the item name."
        ),
        "expected": "Gamma",
    },
    {
        "id": "q10_net_change",
        "kind": "int",
        "prompt": (
            "Line series (Balance USD): Start=500, Step1=+150, Step2=-80, Step3=+40.\n"
            "What is the final balance after Step3? Reply with only the integer."
        ),
        "expected": "610",
    },
)

MATH_TERSE_TASKS: tuple[dict[str, Any], ...] = (
    {
        "id": "m01_rate",
        "kind": "int",
        "prompt": (
            "A factory produces 18 widgets per hour for 5 hours on Monday and 24 widgets per hour for 4 hours on Tuesday. "
            "If 29 widgets fail inspection, how many passing widgets remain?\n"
            "Solve step by step concisely, then write Final: <integer> on the last line."
        ),
        "expected": "157",
    },
    {
        "id": "m02_system",
        "kind": "int",
        "prompt": (
            "Three notebooks and two pens cost 19 dollars. Two notebooks and two pens cost 14 dollars. "
            "How many dollars do five pens cost?\n"
            "Solve step by step concisely, then write Final: <integer> on the last line."
        ),
        "expected": "10",
    },
    {
        "id": "m03_percent",
        "kind": "int",
        "prompt": (
            "A server cluster drops memory use from 4800 MB to 3600 MB, then reclaims another 25 percent of the new usage. "
            "What is the final usage in MB?\n"
            "Solve step by step concisely, then write Final: <integer> on the last line."
        ),
        "expected": "2700",
    },
    {
        "id": "m04_sequence",
        "kind": "int",
        "prompt": (
            "The arithmetic sequence starts at 7 and increases by 6 each term (7, 13, 19, ...). "
            "What is the 15th term?\n"
            "Solve step by step concisely, then write Final: <integer> on the last line."
        ),
        "expected": "91",
    },
    {
        "id": "m05_speed",
        "kind": "int",
        "prompt": (
            "A train travels 210 km in 3 hours, waits 1 hour, then travels 150 km in 2 hours. "
            "What is the average speed over the full 6-hour trip in km/h?\n"
            "Solve step by step concisely, then write Final: <integer> on the last line."
        ),
        "expected": "60",
    },
    {
        "id": "m06_modulus",
        "kind": "int",
        "prompt": (
            "How many integers from 1 to 100 inclusive are divisible by 6 but not divisible by 4?\n"
            "Solve step by step concisely, then write Final: <integer> on the last line."
        ),
        "expected": "8",
    },
)

SUITES = {
    "chart-qa": CHART_QA_TASKS,
    "math-terse": MATH_TERSE_TASKS,
}


def score_response(text: str, expected: str, kind: str) -> dict[str, Any]:
    cleaned = text.strip()
    exact_match = cleaned.lower() == expected.strip().lower()
    extracted: str | None = None
    matched = False
    if kind in ("int", "float"):
        nums = re.findall(r"[-+]?\d+(?:,\d{3})*(?:\.\d+)?", cleaned)
        if nums:
            cand = nums[-1].replace(",", "")
            extracted = cand
            try:
                val = float(cand)
                exp_val = float(expected)
                tol = 1e-6 if kind == "int" else 1e-3
                matched = abs(val - exp_val) <= tol
            except ValueError:
                matched = False
    else:
        token = re.sub(r"[^a-z0-9-]+", "", cleaned.lower())
        exp_norm = re.sub(r"[^a-z0-9-]+", "", expected.lower())
        extracted = cleaned.splitlines()[0].strip() if cleaned else ""
        matched = (token == exp_norm) or bool(re.search(rf"(?<![a-z0-9]){re.escape(exp_norm)}(?![a-z0-9])", cleaned.lower()))
    return {
        "matched": bool(matched),
        "exact_match": bool(exact_match),
        "extracted": extracted,
    }


def _ftp_stage_pair(host: str, port: int, name: str, pair_dir: Path) -> list[str]:
    staged: list[str] = []
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=15)
    ftp.login()
    try:
        for ext in (".lora.bin", ".lora.json"):
            local_path = pair_dir / f"{name}{ext}"
            remote_path = f"/data/{name}{ext}"
            data = local_path.read_bytes()
            ftp.storbinary("STOR " + remote_path, io.BytesIO(data), blocksize=256 * 1024)
            if ftp.size(remote_path) != len(data):
                raise RuntimeError(f"FTP staged size mismatch for {remote_path}")
            staged.append(remote_path)
    finally:
        try:
            ftp.quit()
        except Exception:
            ftp.close()
    return staged


def _ftp_delete_pair(host: str, port: int, name: str) -> dict[str, Any]:
    deleted: list[str] = []
    errors: list[str] = []
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=15)
    ftp.login()
    try:
        listing = {p.rsplit("/", 1)[-1] for p in ftp.nlst("/data")}
        for ext in (".lora.bin", ".lora.json"):
            fname = f"{name}{ext}"
            remote_path = f"/data/{fname}"
            if fname in listing:
                try:
                    ftp.delete(remote_path)
                    deleted.append(remote_path)
                except Exception as exc:
                    errors.append(f"{remote_path}: {exc}")
    finally:
        try:
            ftp.quit()
        except Exception:
            ftp.close()
    return {"deleted": deleted, "errors": errors}


def _run_pass(
    client: prof.ProfilerClient,
    pass_name: str,
    tasks: tuple[dict[str, Any], ...],
    max_tokens: int,
    seed: int,
) -> dict[str, Any]:
    rows = []
    for item in tasks:
        client.wait_idle()
        before = client.get_json("/v1/stats")
        t0 = __import__("time").perf_counter()
        reply = client.post_json(
            "/v1/chat/completions",
            {
                "messages": [{"role": "user", "content": item["prompt"]}],
                "temperature": 0,
                "seed": seed,
                "max_tokens": max_tokens,
                "stream": False,
            },
        )
        wall_s = __import__("time").perf_counter() - t0
        client.wait_idle()
        after = client.get_json("/v1/stats")
        metrics = prof.compute_run_metrics(before, after, wall_s, reply)
        text = reply.get("choices", [{}])[0].get("message", {}).get("content", "")
        scored = score_response(text, item["expected"], item["kind"])
        lora_dec = prof.counter_delta(before, after, "api_lora_decode_dispatches")
        lora_pre = prof.counter_delta(before, after, "api_lora_prefill_dispatches")
        rows.append(
            {
                "id": item["id"],
                "expected": item["expected"],
                "response_text": text,
                "scored": scored,
                "lora_prefill_dispatches": lora_pre,
                "lora_decode_dispatches": lora_dec,
                "derived": metrics["derived"],
            }
        )
    correct = sum(1 for r in rows if r["scored"]["matched"])
    tps_vals = [r["derived"]["decode_tok_per_s"] for r in rows if r["derived"].get("decode_tok_per_s") is not None]
    wall_vals = [r["derived"]["wall_seconds"] for r in rows]
    return {
        "pass": pass_name,
        "total": len(rows),
        "correct": correct,
        "accuracy": round(correct / len(rows), 4) if rows else 0.0,
        "median_decode_tok_s": round(statistics.median(tps_vals), 3) if tps_vals else None,
        "median_wall_s": round(statistics.median(wall_vals), 4) if wall_vals else None,
        "items": rows,
    }


def evaluate_pair(
    client: prof.ProfilerClient,
    adapter_name: str,
    *,
    stage_dir: Path | None = None,
    swap_from: str | None = None,
    swap_from_dir: Path | None = None,
    ftp_host: str | None = None,
    ftp_port: int = 2121,
    max_tokens: int = 64,
    seed: int = 17,
    tasks: tuple[dict[str, Any], ...] = CHART_QA_TASKS,
) -> dict[str, Any]:
    preflight_health = client.get_json("/health")
    preflight_lora = client.get_json("/v1/lora")
    staged_ftp_files: list[str] = []
    staged_names: list[str] = []
    cleanup_ftp: dict[str, Any] = {"deleted": [], "errors": []}
    activated = False
    hotswap_checkpoint: dict[str, Any] | None = None

    if swap_from_dir is not None and swap_from is not None:
        if not ftp_host:
            raise ValueError("--ftp-host is required when --swap-from-dir is set")
        staged_ftp_files.extend(_ftp_stage_pair(ftp_host, ftp_port, swap_from, swap_from_dir))
        staged_names.append(swap_from)
    if stage_dir is not None:
        if not ftp_host:
            raise ValueError("--ftp-host is required when --stage-dir is set")
        staged_ftp_files.extend(_ftp_stage_pair(ftp_host, ftp_port, adapter_name, stage_dir))
        staged_names.append(adapter_name)

    try:
        base_before = _run_pass(client, "base_before", tasks, max_tokens=max_tokens, seed=seed)

        if swap_from is not None:
            client.wait_idle()
            sw_resp = client.post_json("/v1/lora/activate", {"name": swap_from})
            if not sw_resp.get("ok"):
                raise RuntimeError(f"failed to activate swap_from {swap_from}: {sw_resp}")
            activated = True
            client.wait_idle()
            hotswap_checkpoint = client.get_json("/v1/lora")
            if hotswap_checkpoint.get("active") != swap_from:
                raise RuntimeError(f"swap_from check failed: {hotswap_checkpoint}")

        client.wait_idle()
        act_resp = client.post_json("/v1/lora/activate", {"name": adapter_name})
        if not act_resp.get("ok"):
            raise RuntimeError(f"failed to activate {adapter_name}: {act_resp}")
        activated = True
        client.wait_idle()
        lora_active_state = client.get_json("/v1/lora")

        adapter_pass = _run_pass(client, "adapter", tasks, max_tokens=max_tokens, seed=seed)

        client.wait_idle()
        deact_resp = client.post_json("/v1/lora/deactivate", {})
        if not deact_resp.get("ok"):
            raise RuntimeError(f"failed to deactivate {adapter_name}: {deact_resp}")
        activated = False
        client.wait_idle()
        lora_after_deact = client.get_json("/v1/lora")

        base_after = _run_pass(client, "base_after", tasks, max_tokens=max_tokens, seed=seed)
    finally:
        if activated:
            try:
                client.wait_idle()
                client.post_json("/v1/lora/deactivate", {})
                client.wait_idle()
            except Exception:
                pass
        if staged_names and ftp_host:
            for nm in staged_names:
                res = _ftp_delete_pair(ftp_host, ftp_port, nm)
                cleanup_ftp["deleted"].extend(res["deleted"])
                cleanup_ftp["errors"].extend(res["errors"])

    diverged = sum(
        1
        for a, b in zip(base_before["items"], adapter_pass["items"])
        if a["response_text"] != b["response_text"]
    )
    restored = sum(
        1
        for a, c in zip(base_before["items"], base_after["items"])
        if a["response_text"] == c["response_text"]
    )
    base_ctok = sum(r["derived"].get("completion_tokens", 0) for r in base_before["items"])
    adp_ctok = sum(r["derived"].get("completion_tokens", 0) for r in adapter_pass["items"])
    tok_delta_pct = round(((adp_ctok - base_ctok) / base_ctok) * 100.0, 2) if base_ctok > 0 else None
    base_tps = base_before["median_decode_tok_s"]
    adp_tps = adapter_pass["median_decode_tok_s"]
    summary = {
        "adapter": adapter_name,
        "swap_from": swap_from,
        "hotswap_tested": swap_from is not None,
        "hotswap_prior_used_bytes": hotswap_checkpoint.get("used") if hotswap_checkpoint else None,
        "hotswap_target_used_bytes": lora_active_state.get("used"),
        "tasks_count": len(tasks),
        "base_before_correct": base_before["correct"],
        "base_before_accuracy": base_before["accuracy"],
        "adapter_correct": adapter_pass["correct"],
        "adapter_accuracy": adapter_pass["accuracy"],
        "accuracy_delta": round(adapter_pass["accuracy"] - base_before["accuracy"], 4),
        "quality_improvement_demonstrated": adapter_pass["correct"] > base_before["correct"],
        "base_completion_tokens": base_ctok,
        "adapter_completion_tokens": adp_ctok,
        "completion_tokens_delta_pct": tok_delta_pct,
        "base_after_correct": base_after["correct"],
        "adapter_diverged_from_base": diverged,
        "base_exact_restored": restored,
        "base_restored_ratio": round(restored / len(tasks), 4) if tasks else 0.0,
        "base_median_tok_s": base_tps,
        "adapter_median_tok_s": adp_tps,
        "adapter_vs_base_tok_s_ratio": round(adp_tps / base_tps, 4) if (base_tps and adp_tps) else None,
        "arena_high_water": lora_active_state.get("arena_high_water"),
        "post_deactivate_used": lora_after_deact.get("used"),
        "post_deactivate_active": lora_after_deact.get("active"),
        "ftp_cleanup": cleanup_ftp,
    }
    return {
        "schema_version": 1,
        "kind": "lora_paired_quality_eval",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": client.base_url,
        "adapter_name": adapter_name,
        "swap_from": swap_from,
        "staged_ftp_files": staged_ftp_files,
        "preflight": {"health": preflight_health, "lora": preflight_lora},
        "hotswap_from_checkpoint": hotswap_checkpoint,
        "lora_active_checkpoint": lora_active_state,
        "lora_deactivated_checkpoint": lora_after_deact,
        "summary": summary,
        "passes": {"base_before": base_before, "adapter": adapter_pass, "base_after": base_after},
        "postflight": {"health": client.get_json("/health"), "lora": client.get_json("/v1/lora")},
    }


def sanitize_report(report: dict[str, Any]) -> dict[str, Any]:
    out = json.loads(json.dumps(report))
    out["base_url"] = "http://<ps4-lan>:8080"
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base-url", default="http://192.168.137.2:8080")
    ap.add_argument("--key-file", type=Path, required=True)
    ap.add_argument("--adapter-name", default="chart-qa-real")
    ap.add_argument("--stage-dir", type=Path, default=None)
    ap.add_argument("--swap-from", default=None)
    ap.add_argument("--swap-from-dir", type=Path, default=None)
    ap.add_argument("--suite", choices=tuple(SUITES.keys()), default="chart-qa")
    ap.add_argument("--ftp-host", default="192.168.137.2")
    ap.add_argument("--ftp-port", type=int, default=2121)
    ap.add_argument("--max-tokens", type=int, default=64)
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)

    key = prof.load_key(args.key_file)
    client = prof.ProfilerClient(args.base_url, key, timeout=args.timeout)
    report = evaluate_pair(
        client,
        args.adapter_name,
        stage_dir=args.stage_dir,
        swap_from=args.swap_from,
        swap_from_dir=args.swap_from_dir,
        ftp_host=args.ftp_host if (args.stage_dir or args.swap_from_dir) else None,
        ftp_port=args.ftp_port,
        max_tokens=args.max_tokens,
        tasks=SUITES[args.suite],
    )
    prof.atomic_write_json(args.out, report)
    if args.sanitized_out is not None:
        prof.atomic_write_json(args.sanitized_out, sanitize_report(report))
    print(json.dumps({"ok": True, "summary": report["summary"], "out": str(args.out)}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
