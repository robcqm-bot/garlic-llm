#!/usr/bin/env python3
"""Non-mutating GPU-01 & GPU-04 hardware profiler for Garlic LLM (Adaptive Runtime Phase 2).

Measures sustained decode/verify drift (GPU-01) and context-length prefill vs decode
scaling across workloads (GPU-04) via authenticated GET /health, GET /v1/stats, GET /v1/lora,
and POST /v1/chat/completions. Waits for /health idle between requests to remain safe on 1.49.
Never reads/writes API keys into reports and executes zero quarantined or mutating FTP calls.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import math
import os
import statistics
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

COUNTER_KEYS = (
    "api_prefill_attempts",
    "api_prompt_tokens",
    "api_completion_tokens",
    "api_spec_kept",
    "spec_cycles",
    "spec_proposed",
    "spec_gpu_draft_ms",
    "spec_gpu_verify_ms",
    "api_rejected",
)

SAMPLE_KEYS = (
    "api_prefill_seconds",
    "api_decode_seconds",
    "api_tokens_per_second",
    "spec_acceptance_rate",
    "spec_accepted_prefix",
    "spec_step_seconds",
    "spec_draft_seconds",
    "spec_verify_seconds",
)

SIZE_PRESETS = {
    "short": 40,
    "med": 256,
    "long": 1024,
    "xl": 2048,
    "xxl": 3500,
}


def load_key(path: Path) -> str:
    raw = path.read_bytes().strip(b"\r\n ")
    if not 1 <= len(raw) <= 248 or any(b < 33 or b > 126 for b in raw):
        raise ValueError("invalid API key file")
    return raw.decode("ascii")


def atomic_write_json(path: Path, payload: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.parent / f".{path.name}.{os.getpid()}.tmp"
    text = json.dumps(payload, indent=2) + "\n"
    tmp.write_text(text, encoding="utf-8", newline="\n")
    os.replace(tmp, path)


def build_prompt(workload: str, approx_tokens: int) -> str:
    """Build deterministic code/prose/repetitive prompts scaled near approx_tokens."""
    if approx_tokens < 16:
        raise ValueError("approx_tokens must be >= 16")
    if workload == "code":
        unit = (
            "def combine_metrics(items):\n"
            "    total = 0\n"
            "    for x in items:\n"
            "        total += (x * 3) ^ 7\n"
            "    return total\n\n"
        )
        tail = (
            "Write a compact C99 function int binary_search_i32(const int *a, int n, int key) "
            "that returns the matching index or -1. Output code only."
        )
    elif workload == "prose":
        unit = (
            "The console maintains separate direct and flexible memory pools across inference turns, "
            "keeping cached transformer states bounded within the configured attention budget.\n"
        )
        tail = (
            "In three short bullet points, summarize the role of bounded memory pools and deterministic "
            "profiling during hardware characterization."
        )
    elif workload == "repetitive":
        unit = "token_01 token_02 token_03 token_04 token_05 token_06 token_07 token_08\n"
        tail = "Continue counting sequentially from 1 to 64, one integer per line, with no extra commentary."
    else:
        raise ValueError(f"unsupported workload: {workload}")

    # ~4 chars per token heuristic for repeating block; clamp cleanly.
    target_chars = max(0, (approx_tokens - 28) * 4)
    reps = max(0, target_chars // len(unit))
    header = f"[Workload={workload} target_tokens={approx_tokens}]\n"
    body = (unit * reps)[:target_chars]
    return f"{header}{body}\n{tail}".strip()


def counter_delta(before: dict[str, Any], after: dict[str, Any], name: str) -> int | None:
    bm = before.get("metrics", {}) if isinstance(before, dict) else {}
    am = after.get("metrics", {}) if isinstance(after, dict) else {}
    if name not in am:
        return 0 if name not in bm else None
    try:
        aval = int(am[name]["count"])
        bval = int(bm[name]["count"]) if name in bm else 0
    except (KeyError, TypeError, ValueError):
        return None
    if aval < bval:
        return None
    return aval - bval


def sample_delta(before: dict[str, Any], after: dict[str, Any], name: str) -> dict[str, Any] | None:
    """Recover single-run mean value from cumulative telemetry {count, mean} snapshots."""
    bm = before.get("metrics", {}) if isinstance(before, dict) else {}
    am = after.get("metrics", {}) if isinstance(after, dict) else {}
    if name not in am:
        return None
    try:
        ac = int(am[name]["count"])
        amean = float(am[name]["mean"])
        bc = int(bm[name]["count"]) if name in bm else 0
        bmean = float(bm[name]["mean"]) if name in bm else 0.0
    except (KeyError, TypeError, ValueError):
        return None
    dc = ac - bc
    if dc <= 0 or not math.isfinite(amean) or not math.isfinite(bmean):
        return None
    val = (amean * ac - bmean * bc) / dc
    return {"count_delta": dc, "recovered_mean": round(val, 6)}


def compute_run_metrics(
    before_stats: dict[str, Any],
    after_stats: dict[str, Any],
    wall_seconds: float,
    response: dict[str, Any],
) -> dict[str, Any]:
    counters = {k: counter_delta(before_stats, after_stats, k) for k in COUNTER_KEYS}
    samples = {k: sample_delta(before_stats, after_stats, k) for k in SAMPLE_KEYS}
    usage = response.get("usage") if isinstance(response.get("usage"), dict) else {}
    choices = response.get("choices") if isinstance(response.get("choices"), list) else []
    finish_reason = choices[0].get("finish_reason") if choices and isinstance(choices[0], dict) else None
    content = (
        choices[0].get("message", {}).get("content", "")
        if choices and isinstance(choices[0], dict) and isinstance(choices[0].get("message"), dict)
        else ""
    )

    ptok = counters.get("api_prompt_tokens") or usage.get("prompt_tokens") or 0
    ctok = counters.get("api_completion_tokens") or usage.get("completion_tokens") or 0
    cycles = counters.get("spec_cycles") or 0
    proposed = counters.get("spec_proposed") or 0
    kept = counters.get("api_spec_kept") or 0
    draft_ms = counters.get("spec_gpu_draft_ms") or 0
    verify_ms = counters.get("spec_gpu_verify_ms") or 0

    prefill_s = (samples.get("api_prefill_seconds") or {}).get("recovered_mean")
    decode_s = (samples.get("api_decode_seconds") or {}).get("recovered_mean")
    tps = (samples.get("api_tokens_per_second") or {}).get("recovered_mean")
    if tps is None and decode_s and decode_s > 0 and ctok > 0:
        tps = round(ctok / decode_s, 3)

    mem_after = after_stats.get("memory", {}) if isinstance(after_stats, dict) else {}
    flex_avail = None
    direct_total = None
    if isinstance(mem_after.get("flexible_pool_available"), dict):
        flex_avail = mem_after["flexible_pool_available"].get("bytes")
    if isinstance(mem_after.get("direct_pool_total"), dict):
        direct_total = mem_after["direct_pool_total"].get("bytes")

    derived = {
        "prompt_tokens": int(ptok),
        "completion_tokens": int(ctok),
        "wall_seconds": round(wall_seconds, 4),
        "client_tok_per_s": round(ctok / wall_seconds, 3) if wall_seconds > 0 and ctok > 0 else 0.0,
        "prefill_seconds": round(prefill_s, 4) if prefill_s is not None else None,
        "prefill_ms_per_prompt_token": round((prefill_s * 1000.0) / ptok, 4) if prefill_s and ptok > 0 else None,
        "decode_seconds": round(decode_s, 4) if decode_s is not None else None,
        "decode_tok_per_s": round(tps, 3) if tps is not None else None,
        "spec_cycles": int(cycles),
        "spec_proposed": int(proposed),
        "spec_kept": int(kept),
        "spec_accept_ratio": round(kept / proposed, 4) if proposed > 0 else None,
        "effective_tok_per_cycle": round(ctok / cycles, 3) if cycles > 0 and ctok > 0 else None,
        "draft_ms_per_cycle": round(draft_ms / cycles, 3) if cycles > 0 else None,
        "verify_ms_per_cycle": round(verify_ms / cycles, 3) if cycles > 0 else None,
        "gpu_verify_share": round(verify_ms / (draft_ms + verify_ms), 4) if (draft_ms + verify_ms) > 0 else None,
        "flexible_pool_available_bytes": flex_avail,
        "direct_pool_total_bytes": direct_total,
        "finish_reason": finish_reason,
        "response_chars": len(content),
        "response_sha256": hashlib.sha256(content.encode("utf-8")).hexdigest()[:16],
    }
    return {"counters": counters, "samples": samples, "derived": derived}


class ProfilerClient:
    """Minimal authenticated HTTP client with /health idle synchronization."""

    def __init__(self, base_url: str, key: str, timeout: float = 120.0) -> None:
        self.base_url = base_url.rstrip("/")
        self._key = key
        self.timeout = float(timeout)

    def _headers(self, json_body: bool = False) -> dict[str, str]:
        hdr = {"Authorization": f"Bearer {self._key}"}
        if json_body:
            hdr["Content-Type"] = "application/json"
        return hdr

    def get_json(self, path: str, timeout: float = 10.0) -> dict[str, Any]:
        req = urllib.request.Request(self.base_url + path, headers=self._headers())
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                return json.loads(resp.read().decode("utf-8"))
        except urllib.error.HTTPError as exc:
            body = exc.read(512).decode("utf-8", errors="replace").replace(self._key, "<redacted>")
            raise RuntimeError(f"GET {path} -> HTTP {exc.code}: {body}") from None

    def post_json(self, path: str, payload: dict[str, Any]) -> dict[str, Any]:
        raw = json.dumps(payload).encode("utf-8")
        req = urllib.request.Request(self.base_url + path, data=raw, headers=self._headers(json_body=True), method="POST")
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                return json.loads(resp.read().decode("utf-8"))
        except urllib.error.HTTPError as exc:
            body = exc.read(512).decode("utf-8", errors="replace").replace(self._key, "<redacted>")
            raise RuntimeError(f"POST {path} -> HTTP {exc.code}: {body}") from None

    def wait_idle(self, deadline_s: float = 30.0, poll_s: float = 0.05) -> int:
        polls = 0
        end = time.monotonic() + deadline_s
        while True:
            polls += 1
            h = self.get_json("/health", timeout=5.0)
            if isinstance(h, dict) and h.get("status") == "ok" and h.get("api_job_state") == "idle":
                return polls
            if time.monotonic() >= end:
                raise TimeoutError(f"/health did not become idle within {deadline_s:.1f}s (last={h})")
            time.sleep(poll_s)


def _execute_probe(
    client: ProfilerClient,
    label: str,
    prompt: str,
    max_tokens: int,
    seed: int,
) -> dict[str, Any]:
    polls_before = client.wait_idle()
    before = client.get_json("/v1/stats")
    t0 = time.perf_counter()
    reply = client.post_json(
        "/v1/chat/completions",
        {
            "messages": [{"role": "user", "content": prompt}],
            "temperature": 0,
            "seed": seed,
            "max_tokens": max_tokens,
            "stream": False,
        },
    )
    wall_s = time.perf_counter() - t0
    polls_after = client.wait_idle()
    after = client.get_json("/v1/stats")
    metrics = compute_run_metrics(before, after, wall_s, reply)
    return {
        "label": label,
        "idle_polls_before": polls_before,
        "idle_polls_after": polls_after,
        "prompt_chars": len(prompt),
        **metrics,
    }


def _pct_change(first: float | None, last: float | None) -> float | None:
    if first is None or last is None or first == 0:
        return None
    return round(((last - first) / first) * 100.0, 2)


def summarize_drift(runs: list[dict[str, Any]]) -> dict[str, Any]:
    if not runs:
        return {"runs": 0}
    q = max(1, len(runs) // 4)
    first_q = runs[:q]
    last_q = runs[-q:]

    def _med(items: list[dict[str, Any]], key: str) -> float | None:
        vals = [r["derived"][key] for r in items if r["derived"].get(key) is not None]
        return round(statistics.median(vals), 4) if vals else None

    tps_all = [r["derived"]["decode_tok_per_s"] for r in runs if r["derived"].get("decode_tok_per_s") is not None]
    flex_vals = [
        r["derived"]["flexible_pool_available_bytes"]
        for r in runs
        if isinstance(r["derived"].get("flexible_pool_available_bytes"), int)
    ]
    by_workload: dict[str, Any] = {}
    for wk in sorted({r.get("workload", "unknown") for r in runs}):
        sub = [r for r in runs if r.get("workload") == wk]
        sub_tps = [r["derived"]["decode_tok_per_s"] for r in sub if r["derived"].get("decode_tok_per_s") is not None]
        sq = max(1, len(sub) // 4)
        q1_tps = _med(sub[:sq], "decode_tok_per_s")
        q4_tps = _med(sub[-sq:], "decode_tok_per_s")
        by_workload[wk] = {
            "count": len(sub),
            "median_decode_tok_s": round(statistics.median(sub_tps), 3) if sub_tps else None,
            "q1_decode_tok_s": q1_tps,
            "q4_decode_tok_s": q4_tps,
            "q1_to_q4_pct": _pct_change(q1_tps, q4_tps),
            "median_verify_ms_per_cycle": _med(sub, "verify_ms_per_cycle"),
            "median_draft_ms_per_cycle": _med(sub, "draft_ms_per_cycle"),
        }

    q1_v = _med(first_q, "verify_ms_per_cycle")
    q4_v = _med(last_q, "verify_ms_per_cycle")
    q1_t = _med(first_q, "decode_tok_per_s")
    q4_t = _med(last_q, "decode_tok_per_s")
    return {
        "runs": len(runs),
        "quartile_size": q,
        "overall_median_decode_tok_s": round(statistics.median(tps_all), 3) if tps_all else None,
        "q1_median_decode_tok_s": q1_t,
        "q4_median_decode_tok_s": q4_t,
        "decode_tok_s_drift_pct": _pct_change(q1_t, q4_t),
        "q1_median_verify_ms_per_cycle": q1_v,
        "q4_median_verify_ms_per_cycle": q4_v,
        "verify_ms_drift_pct": _pct_change(q1_v, q4_v),
        "flex_free_min_bytes": min(flex_vals) if flex_vals else None,
        "flex_free_max_bytes": max(flex_vals) if flex_vals else None,
        "flex_free_drift_bytes": (max(flex_vals) - min(flex_vals)) if flex_vals else None,
        "by_workload": by_workload,
    }


def run_gpu04_sweep(
    client: ProfilerClient,
    sizes: list[str],
    workloads: list[str],
    max_tokens: int,
    seed: int = 17,
) -> dict[str, Any]:
    preflight_health = client.get_json("/health")
    preflight_lora = client.get_json("/v1/lora")
    runs = []
    for wk in workloads:
        for sz_name in sizes:
            target_tok = SIZE_PRESETS[sz_name]
            prompt = build_prompt(wk, target_tok)
            entry = _execute_probe(client, f"{wk}:{sz_name}", prompt, max_tokens=max_tokens, seed=seed)
            entry["workload"] = wk
            entry["size_preset"] = sz_name
            entry["target_prompt_tokens"] = target_tok
            runs.append(entry)
    postflight_lora = client.get_json("/v1/lora")
    return {
        "schema_version": 1,
        "kind": "ps4_gpu04_context_sweep",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": client.base_url,
        "preflight": {"health": preflight_health, "lora": preflight_lora},
        "config": {"sizes": sizes, "workloads": workloads, "max_tokens": max_tokens, "temperature": 0, "seed": seed},
        "runs": runs,
        "postflight": {"health": client.get_json("/health"), "lora": postflight_lora},
    }


def run_gpu01_drift(
    client: ProfilerClient,
    total_runs: int,
    max_tokens: int,
    prompt_tokens: int = 128,
    seed: int = 17,
) -> dict[str, Any]:
    if total_runs < 1:
        raise ValueError("total_runs must be >= 1")
    preflight_health = client.get_json("/health")
    preflight_lora = client.get_json("/v1/lora")
    prompts = {
        "code": build_prompt("code", prompt_tokens),
        "prose": build_prompt("prose", prompt_tokens),
    }
    runs = []
    for idx in range(total_runs):
        wk = "code" if idx % 2 == 0 else "prose"
        entry = _execute_probe(client, f"drift_{idx + 1:02d}_{wk}", prompts[wk], max_tokens=max_tokens, seed=seed)
        entry["iteration"] = idx + 1
        entry["workload"] = wk
        runs.append(entry)
    postflight_lora = client.get_json("/v1/lora")
    return {
        "schema_version": 1,
        "kind": "ps4_gpu01_sustained_drift",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": client.base_url,
        "preflight": {"health": preflight_health, "lora": preflight_lora},
        "config": {"runs": total_runs, "max_tokens": max_tokens, "prompt_tokens": prompt_tokens, "temperature": 0, "seed": seed},
        "summary": summarize_drift(runs),
        "runs": runs,
        "postflight": {"health": client.get_json("/health"), "lora": postflight_lora},
    }


def _diff_opt(a: float | None, b: float | None, scale: float = 1.0, places: int = 3) -> float | None:
    if a is None or b is None:
        return None
    return round((a - b) * scale, places)


def summarize_power_transitions(
    baseline_runs: list[dict[str, Any]],
    pairs: list[dict[str, Any]],
    all_runs: list[dict[str, Any]],
) -> dict[str, Any]:
    warm_walls_ms = [r["derived"]["wall_seconds"] * 1000.0 for r in baseline_runs if r["derived"].get("wall_seconds") is not None]
    warm_tps = [r["derived"]["decode_tok_per_s"] for r in baseline_runs if r["derived"].get("decode_tok_per_s") is not None]
    warm_med_wall_ms = round(statistics.median(warm_walls_ms), 3) if warm_walls_ms else None
    warm_med_tps = round(statistics.median(warm_tps), 3) if warm_tps else None

    def _pair_med(field: str) -> float | None:
        vals = [p["cold_minus_warm"][field] for p in pairs if p["cold_minus_warm"].get(field) is not None]
        return round(statistics.median(vals), 3) if vals else None

    med_delta_wall = _pair_med("wall_ms")
    flex_vals = [
        r["derived"]["flexible_pool_available_bytes"]
        for r in all_runs
        if isinstance(r["derived"].get("flexible_pool_available_bytes"), int)
    ]
    penalty = False
    if med_delta_wall is not None:
        if med_delta_wall > 50.0:
            penalty = True
        elif warm_med_wall_ms and warm_med_wall_ms > 0 and med_delta_wall > 0.05 * warm_med_wall_ms:
            penalty = True

    return {
        "pairs_count": len(pairs),
        "warm_baseline_runs": len(baseline_runs),
        "warm_baseline_median_wall_ms": warm_med_wall_ms,
        "warm_baseline_median_decode_tok_s": warm_med_tps,
        "cold_minus_warm_median_wall_ms": med_delta_wall,
        "cold_minus_warm_median_prefill_ms": _pair_med("prefill_ms"),
        "cold_minus_warm_median_decode_ms": _pair_med("decode_ms"),
        "cold_minus_warm_median_verify_ms_per_cycle": _pair_med("verify_ms_per_cycle"),
        "cold_minus_warm_median_draft_ms_per_cycle": _pair_med("draft_ms_per_cycle"),
        "cold_minus_warm_median_tok_s": _pair_med("decode_tok_per_s"),
        "flex_free_min_bytes": min(flex_vals) if flex_vals else None,
        "flex_free_max_bytes": max(flex_vals) if flex_vals else None,
        "flex_free_drift_bytes": (max(flex_vals) - min(flex_vals)) if flex_vals else None,
        "transition_penalty_detected": penalty,
        "hardware_registers_status": "PENDING_HARDWARE: direct GFX/SDMA C-state and SCLK registers unexposed in Orbis homebrew",
    }


def run_gpu02_power_transitions(
    client: ProfilerClient,
    idle_gaps: list[float],
    *,
    warmup_runs: int = 2,
    warm_runs: int = 4,
    max_tokens: int = 32,
    prompt_tokens: int = 64,
    seed: int = 17,
    sleep_fn: Any = time.sleep,
) -> dict[str, Any]:
    if not idle_gaps or any(g < 0 for g in idle_gaps):
        raise ValueError("idle_gaps must be a non-empty list of non-negative seconds")
    if warmup_runs < 0 or warm_runs < 1:
        raise ValueError("warmup_runs >= 0 and warm_runs >= 1 required")
    preflight_health = client.get_json("/health")
    preflight_lora = client.get_json("/v1/lora")
    prompt = build_prompt("code", prompt_tokens)
    runs: list[dict[str, Any]] = []
    baseline_runs: list[dict[str, Any]] = []
    pairs: list[dict[str, Any]] = []

    for i in range(warmup_runs):
        entry = _execute_probe(client, f"warmup_{i + 1}", prompt, max_tokens=max_tokens, seed=seed)
        entry["phase"] = "warmup"
        runs.append(entry)

    for i in range(warm_runs):
        entry = _execute_probe(client, f"warm_base_{i + 1}", prompt, max_tokens=max_tokens, seed=seed)
        entry["phase"] = "warm_baseline"
        runs.append(entry)
        baseline_runs.append(entry)

    for gap_s in idle_gaps:
        sleep_fn(gap_s)
        cold = _execute_probe(client, f"gap_{gap_s:g}s_cold", prompt, max_tokens=max_tokens, seed=seed)
        cold["phase"] = "cold_wake"
        cold["gap_seconds"] = gap_s
        runs.append(cold)

        warm = _execute_probe(client, f"gap_{gap_s:g}s_warm", prompt, max_tokens=max_tokens, seed=seed)
        warm["phase"] = "warm_followup"
        warm["gap_seconds"] = gap_s
        runs.append(warm)

        cd, wd = cold["derived"], warm["derived"]
        pairs.append(
            {
                "gap_seconds": gap_s,
                "cold_label": cold["label"],
                "warm_label": warm["label"],
                "cold_minus_warm": {
                    "wall_ms": _diff_opt(cd.get("wall_seconds"), wd.get("wall_seconds"), scale=1000.0),
                    "prefill_ms": _diff_opt(cd.get("prefill_seconds"), wd.get("prefill_seconds"), scale=1000.0),
                    "decode_ms": _diff_opt(cd.get("decode_seconds"), wd.get("decode_seconds"), scale=1000.0),
                    "verify_ms_per_cycle": _diff_opt(cd.get("verify_ms_per_cycle"), wd.get("verify_ms_per_cycle")),
                    "draft_ms_per_cycle": _diff_opt(cd.get("draft_ms_per_cycle"), wd.get("draft_ms_per_cycle")),
                    "decode_tok_per_s": _diff_opt(cd.get("decode_tok_per_s"), wd.get("decode_tok_per_s")),
                },
            }
        )

    postflight_lora = client.get_json("/v1/lora")
    return {
        "schema_version": 1,
        "kind": "ps4_gpu02_power_transitions",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": client.base_url,
        "preflight": {"health": preflight_health, "lora": preflight_lora},
        "config": {
            "idle_gaps_seconds": idle_gaps,
            "warmup_runs": warmup_runs,
            "warm_runs": warm_runs,
            "max_tokens": max_tokens,
            "prompt_tokens": prompt_tokens,
            "temperature": 0,
            "seed": seed,
        },
        "summary": summarize_power_transitions(baseline_runs, pairs, runs),
        "pairs": pairs,
        "runs": runs,
        "postflight": {"health": client.get_json("/health"), "lora": postflight_lora},
    }


def sanitize_report(report: dict[str, Any], *, redact_host: bool = True) -> dict[str, Any]:
    out = json.loads(json.dumps(report))
    if redact_host and "base_url" in out:
        out["base_url"] = "http://<ps4-lan>:8080"
    if "runs" in out:
        out["runs"] = [
            {
                k: r[k]
                for k in (
                    "label",
                    "iteration",
                    "phase",
                    "gap_seconds",
                    "workload",
                    "size_preset",
                    "target_prompt_tokens",
                    "prompt_chars",
                    "derived",
                )
                if k in r
            }
            for r in out["runs"]
        ]
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base-url", "--url", dest="base_url", default="http://192.168.137.2:8080")
    ap.add_argument("--key-file", type=Path, required=True)
    ap.add_argument("--mode", choices=("gpu04-sweep", "gpu01-drift", "power-transitions"), required=True)
    ap.add_argument("--sizes", default="short,med,long,xl,xxl")
    ap.add_argument("--workloads", default="code,prose,repetitive")
    ap.add_argument("--runs", type=int, default=24)
    ap.add_argument("--idle-gaps", default="2,5,15,30")
    ap.add_argument("--warmup-runs", type=int, default=2)
    ap.add_argument("--warm-runs", type=int, default=4)
    ap.add_argument("--max-tokens", type=int, default=96)
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--timeout", type=float, default=180.0)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)

    key = load_key(args.key_file)
    client = ProfilerClient(args.base_url, key, timeout=args.timeout)
    if args.mode == "gpu04-sweep":
        sizes = [s.strip() for s in args.sizes.split(",") if s.strip()]
        workloads = [w.strip() for w in args.workloads.split(",") if w.strip()]
        for s in sizes:
            if s not in SIZE_PRESETS:
                raise SystemExit(f"unknown size preset: {s}")
        report = run_gpu04_sweep(client, sizes=sizes, workloads=workloads, max_tokens=args.max_tokens, seed=args.seed)
    elif args.mode == "gpu01-drift":
        report = run_gpu01_drift(client, total_runs=args.runs, max_tokens=args.max_tokens, seed=args.seed)
    else:
        gaps = [float(x.strip()) for x in args.idle_gaps.split(",") if x.strip()]
        report = run_gpu02_power_transitions(
            client,
            idle_gaps=gaps,
            warmup_runs=args.warmup_runs,
            warm_runs=args.warm_runs,
            max_tokens=args.max_tokens,
            seed=args.seed,
        )

    atomic_write_json(args.out, report)
    if args.sanitized_out is not None:
        atomic_write_json(args.sanitized_out, sanitize_report(report))
    print(json.dumps({"ok": True, "mode": args.mode, "runs": len(report["runs"]), "out": str(args.out)}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
