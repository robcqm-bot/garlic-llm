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

import bench_modes  # noqa: E402
import ftp_fixtures  # noqa: E402
import ps4_gpu_profiler as prof  # noqa: E402


class EvaluationCleanupError(RuntimeError):
    def __init__(self, errors):
        self.cleanup_errors = tuple(errors)
        super().__init__("evaluation failed and fixture cleanup is incomplete")


def _cleanup_owned_pairs(host, port, names, result):
    for name in names:
        try:
            info = _ftp_delete_pair(host, port, name)
            result["deleted"].extend(info["deleted"])
            result["errors"].extend(info["errors"])
        except Exception:
            result["errors"].append("fixture cleanup failed: " + name)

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

CHAINCHECK_SYSTEM = (
    "You are a strict evidence auditor for a retrieval-augmented QA system. "
    "Decide whether the given passages, taken together, contain enough information "
    "to fully answer the question. Related-but-insufficient passages do NOT count."
)


def _cc_item(item_id: str, query: str, p1: str, p2: str, expected: str, category: str) -> dict[str, Any]:
    return {
        "id": item_id,
        "category": category,
        "kind": "yesno",
        "system": CHAINCHECK_SYSTEM,
        "prompt": (
            f"Question:\n{query}\n\n"
            f"Passages:\n[1] {p1}\n\n[2] {p2}\n\n"
            "Do the passages together contain sufficient evidence to answer the question? "
            "Answer with a single word: yes or no."
        ),
        "expected": expected,
    }


CHAINCHECK_RAG_TASKS: tuple[dict[str, Any], ...] = (
    # 3 clean 2-hop sufficient ("yes")
    _cc_item(
        "cc01_yes_clean_founder",
        "In what year was the university founded that employs the inventor of the Borealis Telescope?",
        "The Borealis Telescope was invented in 1998 by Dr. Helena Vance during her tenure as professor of optics at Northbridge Institute of Technology.",
        "Northbridge Institute of Technology was founded in 1912 as an engineering school in Ontario.",
        "yes",
        "clean_yes",
    ),
    _cc_item(
        "cc02_yes_clean_river",
        "Into which sea does the river flow that passes through the capital of Eldoria?",
        "Valenport has served as the capital city of Eldoria since 1840 and lies along both banks of the Silvermere River.",
        "Originating in the Dawn Peaks, the Silvermere River flows 420 km east before emptying into the Azure Sea.",
        "yes",
        "clean_yes",
    ),
    _cc_item(
        "cc03_yes_clean_film",
        "Who composed the musical score for the directorial debut of director Martin Kroll?",
        "Director Martin Kroll made his feature directorial debut with the 2004 mystery drama Harbor Glass.",
        "The musical score for the 2004 film Harbor Glass was composed by cellist Nadia Okafor.",
        "yes",
        "clean_yes",
    ),
    # 3 counterfactual / consistently-edited 2-hop sufficient ("yes")
    _cc_item(
        "cc04_yes_edited_capital",
        "Which mineral is the primary export of the province containing Mount Karakorin?",
        "Mount Karakorin rises inside Veridian Province, which under the revised administrative charter absorbed all alpine districts.",
        "Under the current charter, Veridian Province's primary industrial export is refined cobalt extracted from its northern valleys.",
        "yes",
        "edited_yes",
    ),
    _cc_item(
        "cc05_yes_edited_ceo",
        "Where is the headquarters of the company acquired by Solis Energy in 2023?",
        "In October 2023, Solis Energy completed the full acquisition of TidalGrid Systems.",
        "TidalGrid Systems maintains its corporate headquarters in Bergen, Norway.",
        "yes",
        "edited_yes",
    ),
    _cc_item(
        "cc06_yes_edited_award",
        "In which city did the recipient of the 2021 Larkin Prize for Botanics earn a doctorate?",
        "The 2021 Larkin Prize for Botanics was awarded to Prof. Tomas Lindqvist for his work on arctic mosses.",
        "Prof. Tomas Lindqvist earned his doctorate in plant genetics in Uppsala.",
        "yes",
        "edited_yes",
    ),
    # 3 broken-bridge / entity-mismatch counterfactual insufficient ("no")
    _cc_item(
        "cc07_no_broken_bridge_author",
        "Which publisher released the second novel written by the architect of the Orion Pavilion?",
        "The Orion Pavilion was designed by architect Clara Mendez, who later retired to write fiction including her debut novel Cedar Rain.",
        "The sequel novel Timber Mist by novelist Clara Navarro was released by Ashwood Press in 2019.",
        "no",
        "broken_bridge_no",
    ),
    _cc_item(
        "cc08_no_broken_bridge_composer",
        "How many movements are in the symphony premiered in the city where Anton Bregov died?",
        "Composer Anton Bregov spent his final years and died in Prague in 1894.",
        "Symphony No. 4 in D Minor, comprising five movements, had its world premiere in Vienna in 1894.",
        "no",
        "broken_bridge_no",
    ),
    _cc_item(
        "cc09_no_broken_bridge_team",
        "Who was the captain of the club that won the 2018 Crescent Cup?",
        "Northern Rovers defeated Albion United 2-0 in the 2018 Crescent Cup final.",
        "Albion United was captained throughout the 2018 season by midfielder Owen Brooks.",
        "no",
        "broken_bridge_no",
    ),
    # 3 missing-second-hop insufficient ("no")
    _cc_item(
        "cc10_no_missing_hop_mountain",
        "In what year did the climber who first ascended Kestrel Peak die?",
        "Kestrel Peak was first ascended in July 1956 by alpine guide Henrik Solberg.",
        "Kestrel Peak sits at 6,410 meters elevation in the Western Cordillera and attracts expeditions every summer.",
        "no",
        "missing_hop_no",
    ),
    _cc_item(
        "cc11_no_missing_hop_treaty",
        "Where was the chief negotiator of the 1968 Accord of Veria born?",
        "Ambassador Miriam Haddad served as the chief negotiator for the 1968 Accord of Veria.",
        "The 1968 Accord of Veria established joint fisheries monitoring and navigation rules across three coastal states.",
        "no",
        "missing_hop_no",
    ),
    _cc_item(
        "cc12_no_missing_hop_observatory",
        "What is the mirror diameter of the telescope installed at Redstone Observatory?",
        "Redstone Observatory commissioned its flagship optical instrument, the Meridian Reflector, in 2015.",
        "Redstone Observatory sits on an arid plateau at 2,800 meters altitude with clear skies over 300 nights per year.",
        "no",
        "missing_hop_no",
    ),
)

SUITES["chaincheck-rag"] = CHAINCHECK_RAG_TASKS

BASE_PROBE_TASKS: tuple[dict[str, Any], ...] = (
    CHART_QA_TASKS[0],
    MATH_TERSE_TASKS[4],
    CHAINCHECK_RAG_TASKS[0],
)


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
    elif kind == "yesno":
        words = re.findall(r"[a-z]+", cleaned.lower())
        first = words[0] if words else ""
        extracted = first or None
        exp = expected.strip().lower()
        exact_match = re.sub(r"[^a-z]+", "", cleaned.lower()) == exp
        matched = (first in ("yes", "y")) if exp == "yes" else (first in ("no", "n"))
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
    with ftp_fixtures.connection(host, port) as ftp:
        staged = list(ftp_fixtures.stage_pair(ftp, pair_dir, name))
    return staged


def _ftp_delete_pair(host: str, port: int, name: str) -> dict[str, Any]:
    ftp_fixtures.validate_name(name)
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


def _with_ftp(host: str, port: int, fn: Any) -> Any:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=15)
    ftp.login()
    try:
        return fn(ftp)
    finally:
        try:
            ftp.quit()
        except Exception:
            ftp.close()


def _ftp_read_mode(host: str, port: int) -> bytes | None:
    return _with_ftp(host, port, lambda ftp: bench_modes.fetch(ftp, bench_modes.MODE))


def _ftp_write_mode(host: str, port: int, value: bytes | None) -> None:
    _with_ftp(host, port, lambda ftp: bench_modes.restore(ftp, bench_modes.MODE, value))


def _probe_once(
    client: prof.ProfilerClient,
    item: dict[str, Any],
    *,
    max_tokens: int,
    seed: int,
) -> dict[str, Any]:
    messages: list[dict[str, str]] = []
    if item.get("system"):
        messages.append({"role": "system", "content": item["system"]})
    messages.append({"role": "user", "content": item["prompt"]})
    client.wait_idle()
    before = client.get_json("/v1/stats")
    t0 = __import__("time").perf_counter()
    reply = client.post_json(
        "/v1/chat/completions",
        {
            "messages": messages,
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
    spec_cycles = prof.counter_delta(before, after, "spec_cycles")
    spec_proposed = prof.counter_delta(before, after, "spec_proposed")
    spec_kept = prof.counter_delta(before, after, "api_spec_kept")
    spec_accept_rate = (
        round(spec_kept / spec_proposed, 4)
        if (spec_proposed is not None and spec_proposed > 0 and spec_kept is not None)
        else None
    )
    return {
        "id": item["id"],
        "expected": item["expected"],
        "response_text": text,
        "scored": scored,
        "lora_prefill_dispatches": lora_pre,
        "lora_decode_dispatches": lora_dec,
        "spec_cycles": spec_cycles,
        "spec_proposed": spec_proposed,
        "spec_kept": spec_kept,
        "spec_accept_rate": spec_accept_rate,
        "derived": metrics["derived"],
    }


def _run_pass(
    client: prof.ProfilerClient,
    pass_name: str,
    tasks: tuple[dict[str, Any], ...],
    max_tokens: int,
    seed: int,
) -> dict[str, Any]:
    rows = [_probe_once(client, item, max_tokens=max_tokens, seed=seed) for item in tasks]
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
    adapter_bench_mode: str | None = None,
) -> dict[str, Any]:
    preflight_health = client.get_json("/health")
    preflight_lora = client.get_json("/v1/lora")
    if preflight_health.get("api_job_state") != "idle" or preflight_lora.get("used", 0) != 0 or preflight_lora.get("active") is not None:
        raise RuntimeError("quality evaluation requires idle API and an empty LoRA registry")
    staged_ftp_files: list[str] = []
    staged_names: list[str] = []
    cleanup_ftp: dict[str, Any] = {"deleted": [], "errors": []}
    activated = False
    hotswap_checkpoint: dict[str, Any] | None = None
    orig_mode: bytes | None = None
    mode_written = False
    mode_restored: bool | None = None

    if adapter_bench_mode is not None:
        if not ftp_host:
            raise ValueError("--ftp-host is required when --adapter-bench-mode is set")
        orig_mode = _ftp_read_mode(ftp_host, ftp_port)

    try:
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

        if adapter_bench_mode is not None and ftp_host:
            mode_written = True
            _ftp_write_mode(ftp_host, ftp_port, (adapter_bench_mode + "\n").encode("ascii"))

        adapter_pass = _run_pass(client, "adapter", tasks, max_tokens=max_tokens, seed=seed)

        if mode_written and ftp_host:
            _ftp_write_mode(ftp_host, ftp_port, orig_mode)
            mode_written = False
            mode_restored = True

        client.wait_idle()
        deact_resp = client.post_json("/v1/lora/deactivate", {})
        if not deact_resp.get("ok"):
            raise RuntimeError(f"failed to deactivate {adapter_name}: {deact_resp}")
        activated = False
        client.wait_idle()
        lora_after_deact = client.get_json("/v1/lora")

        base_after = _run_pass(client, "base_after", tasks, max_tokens=max_tokens, seed=seed)
    finally:
        primary_error = sys.exc_info()[1]
        if mode_written and ftp_host:
            try:
                _ftp_write_mode(ftp_host, ftp_port, orig_mode)
                mode_written = False
                mode_restored = True
            except Exception as exc:
                mode_restored = False
                cleanup_ftp["errors"].append(f"{bench_modes.MODE}: {exc}")
        if activated:
            try:
                client.wait_idle()
                client.post_json("/v1/lora/deactivate", {})
                client.wait_idle()
            except Exception:
                cleanup_ftp["errors"].append("adapter deactivation failed during cleanup")
        if staged_names and ftp_host:
            _cleanup_owned_pairs(ftp_host, ftp_port, staged_names, cleanup_ftp)
        if primary_error is not None and cleanup_ftp["errors"]:
            raise EvaluationCleanupError(cleanup_ftp["errors"]) from primary_error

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
    prop_sum = sum((r.get("spec_proposed") or 0) for r in adapter_pass["items"])
    kept_sum = sum((r.get("spec_kept") or 0) for r in adapter_pass["items"])
    adapter_spec_accept_rate = round(kept_sum / prop_sum, 4) if prop_sum > 0 else None
    summary = {
        "adapter": adapter_name,
        "adapter_bench_mode": adapter_bench_mode,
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
        "adapter_spec_accept_rate": adapter_spec_accept_rate,
        "bench_mode_restored": mode_restored,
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


def _post_json_raw(client: prof.ProfilerClient, path: str, payload: dict[str, Any]) -> tuple[int, dict[str, Any] | str]:
    raw = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        client.base_url + path,
        data=raw,
        headers=client._headers(json_body=True),
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=client.timeout) as resp:
            return int(resp.status), json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        body = exc.read(1024).decode("utf-8", errors="replace").replace(client._key, "<redacted>")
        try:
            parsed: dict[str, Any] | str = json.loads(body)
        except ValueError:
            parsed = body
        return int(exc.code), parsed


def _activate_with_optional_defrag(
    client: prof.ProfilerClient,
    name: str,
    *,
    allow_defrag_deactivate: bool,
) -> tuple[float, bool, str | None]:
    """Activate an adapter, optionally recovering via /deactivate on HTTP 409 external arena fragmentation."""
    client.wait_idle()
    t0 = __import__("time").perf_counter()
    st, body = _post_json_raw(client, "/v1/lora/activate", {"name": name})
    defrag_fallback = False
    direct_409_error: str | None = None
    if (
        allow_defrag_deactivate
        and st == 409
        and isinstance(body, dict)
        and "allocator refused" in str(body.get("error", ""))
    ):
        defrag_fallback = True
        direct_409_error = str(body.get("error"))
        client.wait_idle()
        deact = client.post_json("/v1/lora/deactivate", {})
        if not deact.get("ok"):
            raise RuntimeError(f"defrag fallback deactivate failed before {name}: {deact}")
        client.wait_idle()
        st, body = _post_json_raw(client, "/v1/lora/activate", {"name": name})
    elapsed = __import__("time").perf_counter() - t0
    if st != 200 or not isinstance(body, dict) or not body.get("ok"):
        raise RuntimeError(f"POST /v1/lora/activate ({name}) -> HTTP {st}: {body}")
    return round(elapsed, 4), defrag_fallback, direct_409_error


def evaluate_swap_chain(
    client: prof.ProfilerClient,
    chain: list[str],
    *,
    cycles: int = 1,
    pair_dir: Path | None = None,
    overflow_check_pair: tuple[str, str] | None = None,
    allow_defrag_deactivate: bool = False,
    ftp_host: str | None = None,
    ftp_port: int = 2121,
    max_tokens: int = 64,
    seed: int = 42,
    adapter_bench_mode: str | None = None,
) -> dict[str, Any]:
    if not chain or cycles < 1:
        raise ValueError("chain must be non-empty and cycles >= 1")
    preflight_health = client.get_json("/health")
    preflight_lora = client.get_json("/v1/lora")
    if preflight_health.get("api_job_state") != "idle" or preflight_lora.get("used", 0) != 0 or preflight_lora.get("active") is not None:
        raise RuntimeError("swap evaluation requires idle API and an empty LoRA registry")
    unique_names = list(dict.fromkeys([*chain, *(overflow_check_pair or ())]))
    staged_ftp_files: list[str] = []
    staged_names: list[str] = []
    cleanup_ftp: dict[str, Any] = {"deleted": [], "errors": []}
    activated = False
    orig_mode: bytes | None = None
    mode_written = False
    mode_restored: bool | None = None

    if adapter_bench_mode is not None:
        if not ftp_host:
            raise ValueError("--ftp-host is required when --adapter-bench-mode is set")
        orig_mode = _ftp_read_mode(ftp_host, ftp_port)

    hops: list[dict[str, Any]] = []
    overflow_probe: dict[str, Any] | None = None
    try:
        if pair_dir is not None:
            if not ftp_host:
                raise ValueError("--ftp-host is required when --pair-dir is set")
            for nm in unique_names:
                staged_ftp_files.extend(_ftp_stage_pair(ftp_host, ftp_port, nm, pair_dir))
                staged_names.append(nm)
        base_before = _run_pass(client, "base_before", BASE_PROBE_TASKS, max_tokens=max_tokens, seed=seed)
        probe_by_adapter = {
            "chart-qa-real": BASE_PROBE_TASKS[0],
            "qwen35-9b-terse": BASE_PROBE_TASKS[1],
            "chaincheck-judge": BASE_PROBE_TASKS[2],
        }
        ref_by_adapter_task: dict[tuple[str, str], str] = {}
        global_idx = 0
        for cycle in range(1, cycles + 1):
            for step_idx, name in enumerate(chain):
                act_s, defrag_fallback, direct_409_error = _activate_with_optional_defrag(
                    client,
                    name,
                    allow_defrag_deactivate=allow_defrag_deactivate,
                )
                activated = True
                client.wait_idle()
                lora_snap = client.get_json("/v1/lora")
                if lora_snap.get("active") != name:
                    raise RuntimeError(f"expected active={name}, got {lora_snap}")
                if adapter_bench_mode is not None and not mode_written and ftp_host:
                    mode_written = True
                    _ftp_write_mode(ftp_host, ftp_port, (adapter_bench_mode + "\n").encode("ascii"))
                task = probe_by_adapter.get(name, BASE_PROBE_TASKS[global_idx % len(BASE_PROBE_TASKS)])
                probe = _probe_once(client, task, max_tokens=max_tokens, seed=seed)
                sha = probe["derived"]["response_sha256"]
                prev_sha = ref_by_adapter_task.setdefault((name, task["id"]), sha)
                hops.append(
                    {
                        "hop": global_idx + 1,
                        "cycle": cycle,
                        "step": step_idx + 1,
                        "adapter": name,
                        "defrag_fallback": defrag_fallback,
                        "direct_409_error": direct_409_error,
                        "activate_wall_s": act_s,
                        "used_bytes": lora_snap.get("used"),
                        "budget_bytes": lora_snap.get("budget"),
                        "arena_high_water": lora_snap.get("arena_high_water"),
                        "entries_count": len(lora_snap.get("entries", [])),
                        "probe_id": task["id"],
                        "matched": probe["scored"]["matched"],
                        "lora_prefill_dispatches": probe["lora_prefill_dispatches"],
                        "lora_decode_dispatches": probe["lora_decode_dispatches"],
                        "spec_proposed": probe["spec_proposed"],
                        "spec_kept": probe["spec_kept"],
                        "spec_accept_rate": probe["spec_accept_rate"],
                        "decode_tok_per_s": probe["derived"]["decode_tok_per_s"],
                        "response_sha256": sha,
                        "repeatable_on_reentry": sha == prev_sha,
                    }
                )
                global_idx += 1

        if overflow_check_pair is not None:
            first_big, second_overflow = overflow_check_pair
            _, ov_defrag, _ = _activate_with_optional_defrag(
                client,
                first_big,
                allow_defrag_deactivate=allow_defrag_deactivate,
            )
            activated = True
            client.wait_idle()
            before_ov = client.get_json("/v1/lora")
            probe_first = _probe_once(client, probe_by_adapter.get(first_big, BASE_PROBE_TASKS[0]), max_tokens=max_tokens, seed=seed)

            client.wait_idle()
            ov_status, ov_body = _post_json_raw(client, "/v1/lora/activate", {"name": second_overflow})
            client.wait_idle()
            after_ov = client.get_json("/v1/lora")
            probe_after_ov = _probe_once(client, probe_by_adapter.get(first_big, BASE_PROBE_TASKS[0]), max_tokens=max_tokens, seed=seed)
            preserved = (
                ov_status >= 400
                and isinstance(ov_body, dict)
                and ov_body.get("ok") is False
                and after_ov.get("active") == first_big
                and after_ov.get("used") == before_ov.get("used")
                and probe_after_ov["derived"]["response_sha256"] == probe_first["derived"]["response_sha256"]
            )
            overflow_probe = {
                "active_first": first_big,
                "attempted_second": second_overflow,
                "pre_activate_defrag_used": ov_defrag,
                "http_status": ov_status,
                "response": ov_body,
                "used_before_bytes": before_ov.get("used"),
                "used_after_bytes": after_ov.get("used"),
                "active_after": after_ov.get("active"),
                "inference_sha_before": probe_first["derived"]["response_sha256"],
                "inference_sha_after": probe_after_ov["derived"]["response_sha256"],
                "fail_closed_preserved": preserved,
            }

        if mode_written and ftp_host:
            _ftp_write_mode(ftp_host, ftp_port, orig_mode)
            mode_written = False
            mode_restored = True

        client.wait_idle()
        deact_resp = client.post_json("/v1/lora/deactivate", {})
        if not deact_resp.get("ok"):
            raise RuntimeError(f"failed final deactivate: {deact_resp}")
        activated = False
        client.wait_idle()
        lora_after_deact = client.get_json("/v1/lora")
        base_after = _run_pass(client, "base_after", BASE_PROBE_TASKS, max_tokens=max_tokens, seed=seed)
    finally:
        primary_error = sys.exc_info()[1]
        if mode_written and ftp_host:
            try:
                _ftp_write_mode(ftp_host, ftp_port, orig_mode)
                mode_written = False
                mode_restored = True
            except Exception as exc:
                mode_restored = False
                cleanup_ftp["errors"].append(f"{bench_modes.MODE}: {exc}")
        if activated:
            try:
                client.wait_idle()
                client.post_json("/v1/lora/deactivate", {})
                client.wait_idle()
            except Exception:
                cleanup_ftp["errors"].append("adapter deactivation failed during cleanup")
        if pair_dir is not None and ftp_host:
            _cleanup_owned_pairs(ftp_host, ftp_port, staged_names, cleanup_ftp)
        if primary_error is not None and cleanup_ftp["errors"]:
            raise EvaluationCleanupError(cleanup_ftp["errors"]) from primary_error

    restored = sum(
        1 for a, c in zip(base_before["items"], base_after["items"]) if a["response_text"] == c["response_text"]
    )
    reentries = [h for h in hops if not h["repeatable_on_reentry"]]
    tps_vals = [h["decode_tok_per_s"] for h in hops if h["decode_tok_per_s"] is not None]
    accept_vals = [h["spec_accept_rate"] for h in hops if h.get("spec_accept_rate") is not None]
    summary = {
        "chain": chain,
        "cycles": cycles,
        "adapter_bench_mode": adapter_bench_mode,
        "unique_specialists": unique_names,
        "total_hops": len(hops),
        "defrag_fallback_count": sum(1 for h in hops if h["defrag_fallback"]),
        "all_hops_dispatched": all((h["lora_decode_dispatches"] or 0) > 0 for h in hops),
        "all_reentries_repeatable": len(reentries) == 0,
        "arena_high_water": max((h["arena_high_water"] or 0) for h in hops) if hops else None,
        "median_hop_decode_tok_s": round(statistics.median(tps_vals), 3) if tps_vals else None,
        "median_hop_spec_accept_rate": round(statistics.median(accept_vals), 4) if accept_vals else None,
        "bench_mode_restored": mode_restored,
        "overflow_guard_passed": overflow_probe["fail_closed_preserved"] if overflow_probe else None,
        "base_exact_restored": restored,
        "base_probes_count": len(BASE_PROBE_TASKS),
        "post_deactivate_used": lora_after_deact.get("used"),
        "post_deactivate_active": lora_after_deact.get("active"),
        "ftp_cleanup": cleanup_ftp,
    }
    return {
        "schema_version": 1,
        "kind": "lora_multi_specialist_hotswap",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": client.base_url,
        "preflight": {"health": preflight_health, "lora": preflight_lora},
        "summary": summary,
        "hops": hops,
        "overflow_probe": overflow_probe,
        "lora_deactivated_checkpoint": lora_after_deact,
        "passes": {"base_before": base_before, "base_after": base_after},
        "postflight": {"health": client.get_json("/health"), "lora": client.get_json("/v1/lora")},
    }


def sanitize_report(report: dict[str, Any]) -> dict[str, Any]:
    out = json.loads(json.dumps(report))
    out["base_url"] = "http://<ps4-lan>:8080"
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base-url", "--url", dest="base_url", default="http://192.168.137.2:8080")
    ap.add_argument("--key-file", type=Path, required=True)
    ap.add_argument("--adapter-name", "--adapter", dest="adapter_name", default="chart-qa-real")
    ap.add_argument("--stage-dir", "--pair-dir", dest="stage_dir", type=Path, default=None)
    ap.add_argument("--swap-from", default=None)
    ap.add_argument("--swap-from-dir", type=Path, default=None)
    ap.add_argument("--swap-chain", default=None, help="Comma-separated adapter chain for round-robin hot-swap.")
    ap.add_argument("--cycles", type=int, default=1)
    ap.add_argument("--overflow-check-pair", default=None, help="Comma-separated A,B pair to test arena overflow refusal.")
    ap.add_argument("--allow-defrag-deactivate", action="store_true", help="Opt-in deactivate+retry if direct hot-swap hits 409 external fragmentation.")
    ap.add_argument("--suite", choices=tuple(SUITES.keys()), default="chart-qa")
    ap.add_argument("--adapter-bench-mode", choices=("normal", "lora_spec_fixed"), default=None)
    ap.add_argument("--ftp-host", default="192.168.137.2")
    ap.add_argument("--ftp-port", type=int, default=2121)
    ap.add_argument("--max-tokens", type=int, default=64)
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)

    key = prof.load_key(args.key_file)
    client = prof.ProfilerClient(args.base_url, key, timeout=args.timeout)
    if args.swap_chain:
        chain = [x.strip() for x in args.swap_chain.split(",") if x.strip()]
        ov_pair: tuple[str, str] | None = None
        if args.overflow_check_pair:
            parts = [x.strip() for x in args.overflow_check_pair.split(",") if x.strip()]
            if len(parts) != 2:
                raise SystemExit("--overflow-check-pair must have exactly two adapter names: A,B")
            ov_pair = (parts[0], parts[1])
        report = evaluate_swap_chain(
            client,
            chain,
            cycles=args.cycles,
            pair_dir=args.stage_dir,
            overflow_check_pair=ov_pair,
            allow_defrag_deactivate=args.allow_defrag_deactivate,
            ftp_host=args.ftp_host if (args.stage_dir or args.adapter_bench_mode) else None,
            ftp_port=args.ftp_port,
            max_tokens=args.max_tokens,
            seed=args.seed,
            adapter_bench_mode=args.adapter_bench_mode,
        )
    else:
        report = evaluate_pair(
            client,
            args.adapter_name,
            stage_dir=args.stage_dir,
            swap_from=args.swap_from,
            swap_from_dir=args.swap_from_dir,
            ftp_host=args.ftp_host if (args.stage_dir or args.swap_from_dir or args.adapter_bench_mode) else None,
            ftp_port=args.ftp_port,
            max_tokens=args.max_tokens,
            seed=args.seed,
            tasks=SUITES[args.suite],
            adapter_bench_mode=args.adapter_bench_mode,
        )
    post = report["postflight"]
    report["complete"] = (post["health"].get("api_job_state") == "idle"
                          and post["lora"].get("used") == 0 and post["lora"].get("active") is None
                          and not report["summary"]["ftp_cleanup"]["errors"]
                          and report["summary"].get("bench_mode_restored") is not False)
    prof.atomic_write_json(args.out, report)
    if args.sanitized_out is not None:
        prof.atomic_write_json(args.sanitized_out, sanitize_report(report))
    print(json.dumps({"ok": report["complete"], "summary": report["summary"], "out": str(args.out)}))
    return 0 if report["complete"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
