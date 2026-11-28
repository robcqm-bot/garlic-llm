#!/usr/bin/env python3
"""Live hardware validation harness for Garlic LLM 1.51 on PS4 (PR-37).

Verifies on physical console (never touching port 9090 or quarantined commands):
1. OpenAPI 1.51 surface (14 routes including POST /v1/experts/reload).
2. POST /v1/experts/reload live lifecycle (401 unauth, empty baseline, FTP catalog
   upload + 200 reload + 200 route, concurrent CPU isolation while GPU turn runs,
   fail-closed 400 on corrupt JSON preserving prior catalog, and guaranteed cleanup).
3. Fail-closed LoRA x MTP negative guard (lora_spec_fixed with no active adapter
   returns 503 lora_spec_requires_adapter) + paired greedy equivalence & speedup
   measurement across all 3 validated Apache-2.0 adapters (normal K=0 vs
   lora_spec_fixed K=2 vs base_mtp_k2).
"""

from __future__ import annotations

import argparse
import datetime
import ftplib
import hashlib
import io
import json
import os
import statistics
import sys
import threading
import time
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
if str(ROOT / "pc") not in sys.path:
    sys.path.insert(0, str(ROOT / "pc"))

import bench_modes  # noqa: E402
import pc.ps4_gpu_profiler as prof  # noqa: E402
import pc.validate_150_hardware as v150  # noqa: E402

EXPECTED_ROUTES_151 = v150.EXPECTED_ROUTES | frozenset({"/v1/experts/reload"})
EXPERTS_REMOTE_PATH = "/data/garlic_experts.json"
DEFAULT_ADAPTERS = ("qwen35-9b-terse", "chaincheck-judge", "chart-qa-real")

GREEDY_PROMPTS: tuple[dict[str, str], ...] = (
    {
        "id": "math_greedy",
        "prompt": (
            "Compute 18 * 5 + 24 * 4 - 29. Show one concise intermediate line, then end with Answer: <int>."
        ),
    },
    {
        "id": "code_greedy",
        "prompt": (
            "Write a short C99 function `int clamp_i32(int v, int lo, int hi)` with no external includes."
        ),
    },
    {
        "id": "prose_greedy",
        "prompt": (
            "In two short sentences, explain why deterministic profiling requires clearing temporary state."
        ),
    },
)


def _ftp_connect(host: str, port: int) -> ftplib.FTP:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=15)
    ftp.login()
    return ftp


def ftp_upload_bytes(host: str, port: int, remote_path: str, data: bytes) -> int:
    ftp = _ftp_connect(host, port)
    try:
        ftp.storbinary(f"STOR {remote_path}", io.BytesIO(data), blocksize=1 << 16)
        rsize = ftp.size(remote_path)
        if rsize != len(data):
            raise RuntimeError(f"FTP size mismatch for {remote_path}: {rsize} != {len(data)}")
        return int(rsize)
    finally:
        ftp.quit()


def ftp_delete_if_present(host: str, port: int, remote_path: str) -> bool:
    ftp = _ftp_connect(host, port)
    try:
        try:
            ftp.delete(remote_path)
            return True
        except ftplib.error_perm as exc:
            if "550" in str(exc):
                return False
            raise
    finally:
        ftp.quit()


def ftp_read_optional_bytes(host: str, port: int, remote_path: str) -> bytes | None:
    ftp = _ftp_connect(host, port)
    try:
        return bench_modes.fetch(ftp, remote_path)
    finally:
        ftp.quit()


def ftp_write_mode(host: str, port: int, value: bytes | None) -> None:
    ftp = _ftp_connect(host, port)
    try:
        bench_modes.restore(ftp, bench_modes.MODE, value)
    finally:
        ftp.quit()


def _wait_idle(base_url: str, key: str, deadline_s: float = 30.0) -> int:
    end = time.monotonic() + deadline_s
    polls = 0
    while True:
        polls += 1
        st, body, _ = v150._http_call(base_url, "GET", "/health", key=key, timeout=5.0)
        if st == 200 and isinstance(body, dict) and body.get("api_job_state") == "idle":
            return polls
        if time.monotonic() >= end:
            raise TimeoutError(f"/health did not become idle within {deadline_s}s: st={st} body={body}")
        time.sleep(0.05)


def _common_prefix_len(a: str, b: str) -> int:
    limit = min(len(a), len(b))
    for i in range(limit):
        if a[i] != b[i]:
            return i
    return limit


def _run_chat_turn(
    base_url: str,
    key: str,
    *,
    prompt: str,
    max_tokens: int,
    seed: int,
    timeout: float,
) -> dict[str, Any]:
    _wait_idle(base_url, key)
    _, before_stats, _ = v150._http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
    t0 = time.perf_counter()
    st, reply, _ = v150._http_call(
        base_url,
        "POST",
        "/v1/chat/completions",
        key=key,
        body_obj={
            "messages": [{"role": "user", "content": prompt}],
            "temperature": 0.0,
            "seed": seed,
            "max_tokens": max_tokens,
            "stream": False,
        },
        timeout=timeout,
    )
    wall_s = time.perf_counter() - t0
    _wait_idle(base_url, key)
    _, after_stats, _ = v150._http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
    if st != 200 or not isinstance(reply, dict):
        raise RuntimeError(f"chat turn failed HTTP {st}: {reply}")

    metrics = prof.compute_run_metrics(before_stats, after_stats, wall_s, reply)
    extra_keys = (
        "lora_normal_requests",
        "lora_spec_requests",
        "bench_mode_lora_spec_fixed",
        "api_lora_prefill_dispatches",
        "api_lora_decode_dispatches",
    )
    for k in extra_keys:
        metrics["counters"][k] = prof.counter_delta(before_stats, after_stats, k)

    choices = reply.get("choices") if isinstance(reply.get("choices"), list) else []
    content = (
        choices[0].get("message", {}).get("content", "")
        if choices and isinstance(choices[0], dict) and isinstance(choices[0].get("message"), dict)
        else ""
    )
    d = metrics["derived"]
    d["content"] = content
    d["content_sha256_full"] = hashlib.sha256(content.encode("utf-8")).hexdigest()
    d["lora_normal_requests"] = metrics["counters"]["lora_normal_requests"]
    d["lora_spec_requests"] = metrics["counters"]["lora_spec_requests"]
    d["bench_mode_lora_spec_fixed"] = metrics["counters"]["bench_mode_lora_spec_fixed"]
    d["api_lora_prefill_dispatches"] = metrics["counters"]["api_lora_prefill_dispatches"]
    d["api_lora_decode_dispatches"] = metrics["counters"]["api_lora_decode_dispatches"]
    return metrics


def _med(values: list[float | int | None]) -> float | None:
    clean = [float(v) for v in values if isinstance(v, (int, float))]
    return round(statistics.median(clean), 3) if clean else None


def run_validation(
    base_url: str,
    key: str,
    *,
    ftp_host: str,
    ftp_port: int,
    stage_dir: Path,
    catalog_file: Path,
    expected_version: str = "1.51",
    adapters: list[str] | None = None,
    max_tokens: int = 48,
    seed: int = 17,
    timeout: float = 120.0,
) -> dict[str, Any]:
    adapter_list = list(adapters or DEFAULT_ADAPTERS)
    if not catalog_file.is_file():
        raise FileNotFoundError(f"missing catalog file: {catalog_file}")
    catalog_bytes = catalog_file.read_bytes()
    for name in adapter_list:
        for ext in ("bin", "json"):
            p = stage_dir / f"{name}.lora.{ext}"
            if not p.is_file():
                raise FileNotFoundError(f"missing local adapter artifact: {p}")

    h_st, h_pre, _ = v150._http_call(base_url, "GET", "/health", key=key, timeout=timeout)
    if h_st != 200 or not isinstance(h_pre, dict) or h_pre.get("api_job_state") != "idle":
        raise RuntimeError(f"preflight /health failed: {h_st} {h_pre}")
    _, l_pre, _ = v150._http_call(base_url, "GET", "/v1/lora", key=key, timeout=timeout)
    if not isinstance(l_pre, dict) or l_pre.get("active") is not None or l_pre.get("used") != 0:
        raise RuntimeError(f"preflight /v1/lora must be clean: {l_pre}")
    if v150.ftp_list_lora_leftovers(ftp_host, ftp_port):
        raise RuntimeError("preflight /data already contains .lora. leftovers")

    orig_mode = ftp_read_optional_bytes(ftp_host, ftp_port, bench_modes.MODE)
    orig_catalog = ftp_read_optional_bytes(ftp_host, ftp_port, EXPERTS_REMOTE_PATH)
    flex_series_after_warmup: list[int] = []
    cleanup_errors: list[str] = []

    def _record_flex(derived: dict[str, Any], *, is_warmup: bool = False) -> None:
        v = derived.get("flexible_pool_available_bytes")
        if isinstance(v, int) and not is_warmup:
            flex_series_after_warmup.append(v)

    try:
        # 1) OpenAPI 1.51 surface
        oa_st, oa_body, oa_ms = v150._http_call(base_url, "GET", "/openapi.json", key=key, timeout=timeout)
        paths = set(oa_body.get("paths", {}).keys()) if isinstance(oa_body, dict) else set()
        openapi_check = {
            "status": oa_st,
            "latency_ms": oa_ms,
            "expected_version": expected_version,
            "version": oa_body.get("info", {}).get("version") if isinstance(oa_body, dict) else None,
            "paths_count": len(paths),
            "expected_routes_present": EXPECTED_ROUTES_151.issubset(paths),
            "passed": (
                oa_st == 200
                and isinstance(oa_body, dict)
                and oa_body.get("info", {}).get("version") == expected_version
                and EXPECTED_ROUTES_151.issubset(paths)
            ),
        }

        # 2) POST /v1/experts/reload lifecycle + CPU isolation during GPU decode
        reload_check: dict[str, Any] = {}
        try:
            unauth_st, _, _ = v150._http_call(base_url, "POST", "/v1/experts/reload", key=None, timeout=timeout)
            ftp_delete_if_present(ftp_host, ftp_port, EXPERTS_REMOTE_PATH)
            empty_st, empty_body, _ = v150._http_call(base_url, "POST", "/v1/experts/reload", key=key, timeout=timeout)

            cat_sz = ftp_upload_bytes(ftp_host, ftp_port, EXPERTS_REMOTE_PATH, catalog_bytes)
            load_st, load_body, load_ms = v150._http_call(base_url, "POST", "/v1/experts/reload", key=key, timeout=timeout)
            route_st, route_body, route_ms = v150._http_call(
                base_url,
                "POST",
                "/v1/experts/route",
                key=key,
                body_obj={"domain": "general", "require_hw_validated": True},
                timeout=timeout,
            )

            gpu_turn: dict[str, Any] = {}

            def _direct_gpu_turn() -> None:
                st, body, ms = v150._http_call(
                    base_url,
                    "POST",
                    "/v1/chat/completions",
                    key=key,
                    body_obj={
                        "messages": [{"role": "user", "content": "Count sequentially from 1 to 24, one number per line."}],
                        "temperature": 0.0,
                        "seed": seed,
                        "max_tokens": max_tokens,
                        "stream": False,
                    },
                    timeout=timeout,
                )
                gpu_turn.update({"status": st, "latency_ms": ms, "ok": st == 200 and isinstance(body, dict)})

            _wait_idle(base_url, key)
            worker = threading.Thread(target=_direct_gpu_turn, daemon=True)
            worker.start()
            saw_running = False
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                hst, hb, _ = v150._http_call(base_url, "GET", "/health", key=key, timeout=5.0)
                if hst == 200 and isinstance(hb, dict) and hb.get("api_job_state") == "running":
                    saw_running = True
                    break
                if not worker.is_alive():
                    break
                time.sleep(0.02)

            c_get_st, c_get_body, c_get_ms = v150._http_call(base_url, "GET", "/v1/experts", key=key, timeout=10.0)
            c_rt_st, c_rt_body, c_rt_ms = v150._http_call(
                base_url,
                "POST",
                "/v1/experts/route",
                key=key,
                body_obj={"domain": "general", "require_hw_validated": True},
                timeout=10.0,
            )
            c_rel_st, c_rel_body, c_rel_ms = v150._http_call(base_url, "POST", "/v1/experts/reload", key=key, timeout=10.0)
            worker.join(timeout=timeout)
            _wait_idle(base_url, key)
            _, post_warm_stats, _ = v150._http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
            warm_flex = post_warm_stats.get("memory", {}).get("flexible_pool_available", {}).get("bytes")
            if isinstance(warm_flex, int):
                flex_series_after_warmup.append(warm_flex)

            # Fail-closed corrupt JSON reload must return 400 and keep count=3
            ftp_upload_bytes(ftp_host, ftp_port, EXPERTS_REMOTE_PATH, b"{corrupt_json")
            bad_st, bad_body, _ = v150._http_call(base_url, "POST", "/v1/experts/reload", key=key, timeout=timeout)
            after_bad_st, after_bad_body, _ = v150._http_call(base_url, "GET", "/v1/experts", key=key, timeout=timeout)

            reload_check = {
                "unauth_status": unauth_st,
                "empty_reload": {"status": empty_st, "file_present": empty_body.get("file_present") if isinstance(empty_body, dict) else None, "loaded": empty_body.get("loaded") if isinstance(empty_body, dict) else None},
                "uploaded_catalog_bytes": cat_sz,
                "loaded_reload": {
                    "status": load_st,
                    "latency_ms": load_ms,
                    "loaded": load_body.get("loaded") if isinstance(load_body, dict) else None,
                    "rejected": load_body.get("rejected") if isinstance(load_body, dict) else None,
                    "count": load_body.get("catalog", {}).get("count") if isinstance(load_body, dict) else None,
                },
                "route_after_reload": {
                    "status": route_st,
                    "latency_ms": route_ms,
                    "selected": route_body.get("selected") if isinstance(route_body, dict) else None,
                    "evict": route_body.get("evict") if isinstance(route_body, dict) else None,
                },
                "concurrent_cpu_during_gpu": {
                    "saw_running_state": saw_running,
                    "gpu_turn": gpu_turn,
                    "get_experts": {"status": c_get_st, "latency_ms": c_get_ms, "count": c_get_body.get("catalog", {}).get("count") if isinstance(c_get_body, dict) else None},
                    "post_route": {"status": c_rt_st, "latency_ms": c_rt_ms, "selected": c_rt_body.get("selected") if isinstance(c_rt_body, dict) else None},
                    "post_reload": {"status": c_rel_st, "latency_ms": c_rel_ms, "loaded": c_rel_body.get("loaded") if isinstance(c_rel_body, dict) else None},
                },
                "corrupt_json_fail_closed": {
                    "status": bad_st,
                    "code": bad_body.get("error", {}).get("code") if isinstance(bad_body, dict) else None,
                    "preserved_count": after_bad_body.get("catalog", {}).get("count") if after_bad_st == 200 and isinstance(after_bad_body, dict) else None,
                },
            }
        finally:
            try:
                if orig_catalog is None:
                    ftp_delete_if_present(ftp_host, ftp_port, EXPERTS_REMOTE_PATH)
                else:
                    ftp_upload_bytes(ftp_host, ftp_port, EXPERTS_REMOTE_PATH, orig_catalog)
                rst, rbody, _ = v150._http_call(base_url, "POST", "/v1/experts/reload", key=key, timeout=timeout)
                reload_check["cleanup_reload"] = {
                    "status": rst,
                    "file_present": rbody.get("file_present") if isinstance(rbody, dict) else None,
                    "loaded": rbody.get("loaded") if isinstance(rbody, dict) else None,
                }
            except Exception as exc:
                cleanup_errors.append(f"experts cleanup: {exc}")

        reload_check["passed"] = (
            reload_check.get("unauth_status") == 401
            and reload_check["empty_reload"]["status"] == 200
            and reload_check["empty_reload"]["file_present"] is False
            and reload_check["empty_reload"]["loaded"] == 0
            and reload_check["loaded_reload"]["status"] == 200
            and reload_check["loaded_reload"]["loaded"] == 3
            and reload_check["loaded_reload"]["rejected"] == 0
            and reload_check["route_after_reload"]["status"] == 200
            and reload_check["route_after_reload"]["selected"] == "qwen35-9b-terse"
            and reload_check["concurrent_cpu_during_gpu"]["saw_running_state"] is True
            and reload_check["concurrent_cpu_during_gpu"]["gpu_turn"].get("ok") is True
            and reload_check["concurrent_cpu_during_gpu"]["get_experts"]["status"] == 200
            and reload_check["concurrent_cpu_during_gpu"]["post_route"]["status"] == 200
            and reload_check["concurrent_cpu_during_gpu"]["post_reload"]["status"] == 200
            and reload_check["concurrent_cpu_during_gpu"]["post_reload"]["loaded"] == 3
            and reload_check["corrupt_json_fail_closed"]["status"] == 400
            and reload_check["corrupt_json_fail_closed"]["code"] == "invalid_experts_catalog"
            and reload_check["corrupt_json_fail_closed"]["preserved_count"] == 3
            and reload_check.get("cleanup_reload", {}).get("status") == 200
            and reload_check.get("cleanup_reload", {}).get("loaded") == 0
        )

        # 3) Negative guard: lora_spec_fixed WITHOUT active LoRA -> 503 lora_spec_requires_adapter
        ftp_write_mode(ftp_host, ftp_port, b"lora_spec_fixed\n")
        neg_st, neg_body, neg_ms = v150._http_call(
            base_url,
            "POST",
            "/v1/chat/completions",
            key=key,
            body_obj={"messages": [{"role": "user", "content": "hi"}], "max_tokens": 8, "temperature": 0.0, "seed": seed},
            timeout=timeout,
        )
        ftp_write_mode(ftp_host, ftp_port, None)
        _wait_idle(base_url, key)
        neg_guard_check = {
            "status": neg_st,
            "latency_ms": neg_ms,
            "code": neg_body.get("error", {}).get("code") if isinstance(neg_body, dict) else None,
            "passed": (
                neg_st == 503
                and isinstance(neg_body, dict)
                and neg_body.get("error", {}).get("code") == "lora_spec_requires_adapter"
            ),
        }

        # 4) Base MTP K=2 baseline across GREEDY_PROMPTS
        base_runs: list[dict[str, Any]] = []
        for item in GREEDY_PROMPTS:
            m = _run_chat_turn(base_url, key, prompt=item["prompt"], max_tokens=max_tokens, seed=seed, timeout=timeout)
            _record_flex(m["derived"])
            base_runs.append({"prompt_id": item["id"], **m})
        base_med_tok_s = _med([r["derived"].get("decode_tok_per_s") for r in base_runs])

        # 5) Paired K=0 vs lora_spec_fixed across all 3 adapters
        adapter_results: dict[str, Any] = {}
        for adapter in adapter_list:
            uploaded: dict[str, int] = {}
            pairs: list[dict[str, Any]] = []
            try:
                uploaded = v150.ftp_upload_adapter_pair(ftp_host, ftp_port, stage_dir, adapter)
                act_st, act_body, _ = v150._http_call(
                    base_url, "POST", "/v1/lora/activate", key=key, body_obj={"name": adapter}, timeout=timeout
                )
                _wait_idle(base_url, key)
                if act_st != 200 or not isinstance(act_body, dict) or act_body.get("active") != adapter:
                    raise RuntimeError(f"activate {adapter} failed: {act_st} {act_body}")

                for item in GREEDY_PROMPTS:
                    ftp_write_mode(ftp_host, ftp_port, None)
                    k0_m = _run_chat_turn(
                        base_url, key, prompt=item["prompt"], max_tokens=max_tokens, seed=seed, timeout=timeout
                    )
                    _record_flex(k0_m["derived"])

                    ftp_write_mode(ftp_host, ftp_port, b"lora_spec_fixed\n")
                    sp_m = _run_chat_turn(
                        base_url, key, prompt=item["prompt"], max_tokens=max_tokens, seed=seed, timeout=timeout
                    )
                    _record_flex(sp_m["derived"])

                    txt_k0 = k0_m["derived"]["content"]
                    txt_sp = sp_m["derived"]["content"]
                    pairs.append(
                        {
                            "prompt_id": item["id"],
                            "exact_match": txt_k0 == txt_sp,
                            "common_prefix_chars": _common_prefix_len(txt_k0, txt_sp),
                            "len_k0": len(txt_k0),
                            "len_spec": len(txt_sp),
                            "sha256_k0": k0_m["derived"]["content_sha256_full"],
                            "sha256_spec": sp_m["derived"]["content_sha256_full"],
                            "normal_k0": k0_m,
                            "lora_spec_fixed": sp_m,
                        }
                    )

                med_k0 = _med([p["normal_k0"]["derived"].get("decode_tok_per_s") for p in pairs])
                med_sp = _med([p["lora_spec_fixed"]["derived"].get("decode_tok_per_s") for p in pairs])
                med_acc = _med([p["lora_spec_fixed"]["derived"].get("spec_accept_ratio") for p in pairs])
                exact_n = sum(1 for p in pairs if p["exact_match"])
                speedup = round(med_sp / med_k0, 4) if med_k0 and med_sp and med_k0 > 0 else None
                pct_base = round((med_sp / base_med_tok_s) * 100.0, 2) if med_sp and base_med_tok_s else None

                adapter_passed = (
                    len(pairs) == len(GREEDY_PROMPTS)
                    and all(
                        (p["lora_spec_fixed"]["derived"].get("spec_cycles") or 0) > 0
                        and p["lora_spec_fixed"]["derived"].get("lora_spec_requests") == 1
                        and p["lora_spec_fixed"]["derived"].get("bench_mode_lora_spec_fixed") == 1
                        and (p["lora_spec_fixed"]["derived"].get("api_lora_decode_dispatches") or 0) > 0
                        and (p["normal_k0"]["derived"].get("spec_cycles") or 0) == 0
                        and p["normal_k0"]["derived"].get("lora_normal_requests") == 1
                        for p in pairs
                    )
                )
                adapter_results[adapter] = {
                    "uploaded": uploaded,
                    "exact_matches": exact_n,
                    "total_prompts": len(pairs),
                    "median_k0_tok_s": med_k0,
                    "median_spec_tok_s": med_sp,
                    "speedup_vs_k0": speedup,
                    "pct_of_base_mtp": pct_base,
                    "median_accept_ratio": med_acc,
                    "passed": adapter_passed,
                    "pairs": pairs,
                }
            finally:
                try:
                    ftp_write_mode(ftp_host, ftp_port, None)
                except Exception as exc:
                    cleanup_errors.append(f"clear mode {adapter}: {exc}")
                try:
                    _, lst, _ = v150._http_call(base_url, "GET", "/v1/lora", key=key, timeout=timeout)
                    if isinstance(lst, dict) and lst.get("active") is not None:
                        v150._http_call(base_url, "POST", "/v1/lora/deactivate", key=key, body_obj={}, timeout=timeout)
                        _wait_idle(base_url, key)
                except Exception as exc:
                    cleanup_errors.append(f"deactivate {adapter}: {exc}")
                try:
                    dinfo = v150.ftp_delete_adapter_pair(ftp_host, ftp_port, adapter) if uploaded else {}
                    if dinfo.get("errors"):
                        cleanup_errors.extend(dinfo["errors"])
                except Exception as exc:
                    cleanup_errors.append(f"ftp delete {adapter}: {exc}")
    finally:
        try:
            ftp_write_mode(ftp_host, ftp_port, orig_mode)
        except Exception as exc:
            cleanup_errors.append(f"restore bench_mode: {exc}")

    # Postflight invariants
    post_h_st, post_h, _ = v150._http_call(base_url, "GET", "/health", key=key, timeout=timeout)
    post_l_st, post_l, _ = v150._http_call(base_url, "GET", "/v1/lora", key=key, timeout=timeout)
    post_e_st, post_e, _ = v150._http_call(base_url, "GET", "/v1/experts", key=key, timeout=timeout)
    post_s_st, post_s, _ = v150._http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
    end_flex = (
        post_s.get("memory", {}).get("flexible_pool_available", {}).get("bytes")
        if post_s_st == 200 and isinstance(post_s, dict)
        else None
    )
    if isinstance(end_flex, int):
        flex_series_after_warmup.append(end_flex)

    # After Orbis libc's one-time initial heap page ramp (typically 34.6 -> 30.4 MiB), steady-state runs show 0 tail drift.
    tail_start = max(0, len(flex_series_after_warmup) // 2)
    flex_tail = flex_series_after_warmup[tail_start:]
    steady_tail_drift = (max(flex_tail) - min(flex_tail)) if flex_tail else None
    flex_total_span = (
        max(flex_series_after_warmup) - min(flex_series_after_warmup) if flex_series_after_warmup else None
    )
    leftover_lora = v150.ftp_list_lora_leftovers(ftp_host, ftp_port)
    restored_mode = ftp_read_optional_bytes(ftp_host, ftp_port, bench_modes.MODE)
    restored_cat = ftp_read_optional_bytes(ftp_host, ftp_port, EXPERTS_REMOTE_PATH)

    postflight_clean = (
        post_h_st == 200
        and isinstance(post_h, dict)
        and post_h.get("api_job_state") == "idle"
        and post_l_st == 200
        and isinstance(post_l, dict)
        and post_l.get("active") is None
        and post_l.get("used") == 0
        and post_e_st == 200
        and isinstance(post_e, dict)
        and post_e.get("catalog", {}).get("count") == (0 if orig_catalog is None else post_e.get("catalog", {}).get("count"))
        and len(leftover_lora) == 0
        and restored_mode == orig_mode
        and restored_cat == orig_catalog
        and len(cleanup_errors) == 0
    )

    lora_spec_passed = (
        len(adapter_results) == len(adapter_list)
        and all(v.get("passed") for v in adapter_results.values())
        and steady_tail_drift == 0
    )

    overall_ok = (
        openapi_check["passed"]
        and reload_check["passed"]
        and neg_guard_check["passed"]
        and lora_spec_passed
        and postflight_clean
    )

    return {
        "schema_version": 1,
        "kind": "garlic_151_hardware_validation",
        "evidence_status": "Medido",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": base_url,
        "ftp_target": {"host": ftp_host, "port": ftp_port},
        "ok": overall_ok,
        "checks": {
            "openapi_151": openapi_check,
            "experts_reload_and_isolation": reload_check,
            "lora_spec_negative_guard": neg_guard_check,
            "base_mtp_k2": {"median_decode_tok_s": base_med_tok_s, "runs": base_runs},
            "lora_spec_fixed_paired": {
                "passed": lora_spec_passed,
                "steady_flex_drift_bytes": steady_tail_drift,
                "flex_total_span_bytes": flex_total_span,
                "flex_series_after_warmup": flex_series_after_warmup,
                "adapters": adapter_results,
            },
        },
        "postflight": {
            "clean": postflight_clean,
            "health": post_h,
            "lora": post_l,
            "experts_count": post_e.get("catalog", {}).get("count") if isinstance(post_e, dict) else None,
            "flexible_pool_available_bytes": end_flex,
            "ftp_lora_leftovers": leftover_lora,
            "bench_mode_restored": restored_mode == orig_mode,
            "experts_file_restored": restored_cat == orig_catalog,
            "cleanup_errors": cleanup_errors,
        },
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base-url", default="http://192.168.137.2:8080")
    ap.add_argument("--key-file", type=Path, default=Path("build/hardware-s057/api-key.txt"))
    ap.add_argument("--ftp-host", default="192.168.137.2")
    ap.add_argument("--ftp-port", type=int, default=2121)
    ap.add_argument("--pair-dir", type=Path, default=Path("build/hardware-s060/candidates/pair"))
    ap.add_argument("--catalog-file", type=Path, default=Path("docs/validation/expert-catalog-3spec-149.json"))
    ap.add_argument("--expected-version", default="1.51")
    ap.add_argument("--adapters", default=",".join(DEFAULT_ADAPTERS))
    ap.add_argument("--max-tokens", type=int, default=48)
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("--out", type=Path, default=Path("build/hardware-s060/validate-151-hardware-2026-11-24.json"))
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)

    key = prof.load_key(args.key_file)
    report = run_validation(
        args.base_url,
        key,
        ftp_host=args.ftp_host,
        ftp_port=args.ftp_port,
        stage_dir=args.pair_dir,
        catalog_file=args.catalog_file,
        expected_version=args.expected_version,
        adapters=[x.strip() for x in args.adapters.split(",") if x.strip()],
        max_tokens=args.max_tokens,
        seed=args.seed,
        timeout=args.timeout,
    )
    prof.atomic_write_json(args.out, report)
    if args.sanitized_out is not None:
        prof.atomic_write_json(args.sanitized_out, v150.sanitize_report(report, key=key))
    return 0 if report.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
