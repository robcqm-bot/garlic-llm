#!/usr/bin/env python3
"""GPU-04 Context-Scaling & LoRA Compute Overhead Benchmark (Phase 2 / Adaptive Runtime).

Measures live PS4 1.50 performance across context sizes (default: 64, 512, 1024, 2048 tokens)
comparing:
  1) base_mtp_k2     (default Garlic 1.50 speculative MTP mode, no LoRA)
  2) base_normal_k0  (garlic_bench_mode=normal, fair K=0 baseline without LoRA)
  3) validated LoRA adapters (qwen35-9b-terse r=1, chaincheck-judge r=16, chart-qa-real r=32)

Guarantees clean PS4 cleanup on exit/error: deactivates active LoRA, deletes uploaded
/data/<name>.lora.{bin,json}, and restores /data/garlic_bench_mode.txt via bench_modes.
"""

from __future__ import annotations

import argparse
import copy
import datetime
import ftplib
import re
import statistics
import sys
import time
from pathlib import Path
from typing import Any, Callable

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT / "pc") not in sys.path:
    sys.path.insert(0, str(ROOT / "pc"))

import bench_modes  # noqa: E402
import ps4_gpu_profiler as prof  # noqa: E402
import validate_150_hardware as val  # noqa: E402

DEFAULT_HOST = "192.168.137.2"
DEFAULT_PORT = 8080
DEFAULT_FTP_PORT = 2121
DEFAULT_ADAPTERS = ("qwen35-9b-terse", "chaincheck-judge", "chart-qa-real")
DEFAULT_CONTEXT_SIZES = (64, 512, 1024, 2048)
LORA_COUNTERS = (
    "api_lora_prefill_dispatches",
    "api_lora_decode_dispatches",
    "lora_normal_requests",
    "lora_spec_requests",
)


def parse_context_sizes(raw: str) -> list[int]:
    vals: list[int] = []
    for part in raw.split(","):
        text = part.strip()
        if not text:
            continue
        n = int(text)
        if n <= 0:
            raise ValueError(f"context size must be > 0, got {n}")
        vals.append(n)
    if not vals:
        raise ValueError("context_sizes must not be empty")
    return vals


def parse_csv(raw: str) -> list[str]:
    vals = [part.strip() for part in raw.split(",") if part.strip()]
    if not vals:
        raise ValueError("list argument must not be empty")
    return vals


def _pct_delta(value: float | None, baseline: float | None) -> float | None:
    if value is None or baseline is None or baseline == 0:
        return None
    return round(((value - baseline) / baseline) * 100.0, 2)


def _median_non_null(values: list[float | int | None]) -> float | None:
    clean = [float(v) for v in values if isinstance(v, (int, float))]
    return round(statistics.median(clean), 3) if clean else None


def run_single_context(
    client: prof.ProfilerClient,
    *,
    config_name: str,
    adapter_name: str | None,
    target_tokens: int,
    workload: str,
    max_tokens: int,
    seed: int,
) -> dict[str, Any]:
    prompt = prof.build_prompt(workload, target_tokens)
    polls_before = client.wait_idle()
    before_stats = client.get_json("/v1/stats")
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
    after_stats = client.get_json("/v1/stats")

    metrics = prof.compute_run_metrics(before_stats, after_stats, wall_s, reply)
    lora_counters = {k: prof.counter_delta(before_stats, after_stats, k) for k in LORA_COUNTERS}
    metrics["counters"].update(lora_counters)

    d = metrics["derived"]
    ptok = d.get("prompt_tokens") or 0
    prefill_s = d.get("prefill_seconds")
    d["prefill_tok_per_s"] = round(ptok / prefill_s, 3) if prefill_s and prefill_s > 0 and ptok > 0 else None
    d["lora_prefill_dispatches"] = lora_counters["api_lora_prefill_dispatches"]
    d["lora_decode_dispatches"] = lora_counters["api_lora_decode_dispatches"]
    d["lora_normal_requests"] = lora_counters["lora_normal_requests"]
    d["lora_spec_requests"] = lora_counters["lora_spec_requests"]

    return {
        "config": config_name,
        "adapter": adapter_name,
        "workload": workload,
        "target_prompt_tokens": target_tokens,
        "prompt_chars": len(prompt),
        "idle_polls_before": polls_before,
        "idle_polls_after": polls_after,
        **metrics,
    }


def summarize_gpu04_scaling(
    config_runs: dict[str, list[dict[str, Any]]],
    adapter_meta: dict[str, dict[str, Any]],
) -> dict[str, Any]:
    base_normal_by_tok = {
        r["target_prompt_tokens"]: r["derived"] for r in config_runs.get("base_normal_k0", [])
    }
    base_mtp_by_tok = {
        r["target_prompt_tokens"]: r["derived"] for r in config_runs.get("base_mtp_k2", [])
    }

    configs_summary: dict[str, Any] = {}
    for cfg_name, runs in config_runs.items():
        ordered = sorted(runs, key=lambda r: int(r["target_prompt_tokens"]))
        by_ctx: dict[str, Any] = {}
        decode_rates: list[float] = []
        prefill_rates: list[float] = []
        flex_vals: list[int] = []
        oh_normal_dec: list[float] = []
        gap_mtp_dec: list[float] = []

        for r in ordered:
            tok = int(r["target_prompt_tokens"])
            d = r["derived"]
            bn = base_normal_by_tok.get(tok, {})
            bm = base_mtp_by_tok.get(tok, {})
            dec_delta_bn = _pct_delta(d.get("decode_tok_per_s"), bn.get("decode_tok_per_s"))
            dec_delta_bm = _pct_delta(d.get("decode_tok_per_s"), bm.get("decode_tok_per_s"))

            row = {
                "prompt_tokens": d.get("prompt_tokens"),
                "completion_tokens": d.get("completion_tokens"),
                "prefill_seconds": d.get("prefill_seconds"),
                "prefill_tok_per_s": d.get("prefill_tok_per_s"),
                "prefill_ms_per_prompt_token": d.get("prefill_ms_per_prompt_token"),
                "decode_seconds": d.get("decode_seconds"),
                "decode_tok_per_s": d.get("decode_tok_per_s"),
                "wall_seconds": d.get("wall_seconds"),
                "spec_cycles": d.get("spec_cycles"),
                "spec_accept_ratio": d.get("spec_accept_ratio"),
                "lora_prefill_dispatches": d.get("lora_prefill_dispatches"),
                "lora_decode_dispatches": d.get("lora_decode_dispatches"),
                "flexible_pool_available_bytes": d.get("flexible_pool_available_bytes"),
                "prefill_ms_delta_vs_base_normal_pct": _pct_delta(
                    d.get("prefill_ms_per_prompt_token"), bn.get("prefill_ms_per_prompt_token")
                ),
                "decode_tok_s_delta_vs_base_normal_pct": dec_delta_bn,
                "wall_s_delta_vs_base_normal_pct": _pct_delta(d.get("wall_seconds"), bn.get("wall_seconds")),
                "prefill_ms_delta_vs_base_mtp_pct": _pct_delta(
                    d.get("prefill_ms_per_prompt_token"), bm.get("prefill_ms_per_prompt_token")
                ),
                "decode_tok_s_delta_vs_base_mtp_pct": dec_delta_bm,
                "wall_s_delta_vs_base_mtp_pct": _pct_delta(d.get("wall_seconds"), bm.get("wall_seconds")),
            }
            by_ctx[str(tok)] = row

            if isinstance(d.get("decode_tok_per_s"), (int, float)):
                decode_rates.append(float(d["decode_tok_per_s"]))
            if isinstance(d.get("prefill_tok_per_s"), (int, float)):
                prefill_rates.append(float(d["prefill_tok_per_s"]))
            if isinstance(d.get("flexible_pool_available_bytes"), int):
                flex_vals.append(d["flexible_pool_available_bytes"])
            if isinstance(dec_delta_bn, (int, float)):
                oh_normal_dec.append(float(dec_delta_bn))
            if isinstance(dec_delta_bm, (int, float)):
                gap_mtp_dec.append(float(dec_delta_bm))

        meta = adapter_meta.get(cfg_name, {})
        first_dec = ordered[0]["derived"].get("decode_tok_per_s") if ordered else None
        last_dec = ordered[-1]["derived"].get("decode_tok_per_s") if ordered else None
        first_pf = ordered[0]["derived"].get("prefill_tok_per_s") if ordered else None
        last_pf = ordered[-1]["derived"].get("prefill_tok_per_s") if ordered else None

        configs_summary[cfg_name] = {
            "runs": len(ordered),
            "rank": meta.get("rank"),
            "used_bytes": meta.get("used_bytes"),
            "tensors": meta.get("tensors"),
            "median_decode_tok_s": _median_non_null(decode_rates),
            "median_prefill_tok_s": _median_non_null(prefill_rates),
            "context_scaling_decode_pct": _pct_delta(last_dec, first_dec) if len(ordered) >= 2 else None,
            "context_scaling_prefill_tps_pct": _pct_delta(last_pf, first_pf) if len(ordered) >= 2 else None,
            "worst_decode_delta_vs_base_normal_pct": min(oh_normal_dec) if oh_normal_dec else None,
            "median_decode_delta_vs_base_normal_pct": _median_non_null(oh_normal_dec),
            "worst_decode_delta_vs_base_mtp_pct": min(gap_mtp_dec) if gap_mtp_dec else None,
            "median_decode_delta_vs_base_mtp_pct": _median_non_null(gap_mtp_dec),
            "flex_avail_min_bytes": min(flex_vals) if flex_vals else None,
            "flex_avail_max_bytes": max(flex_vals) if flex_vals else None,
            "flex_avail_spread_bytes": (max(flex_vals) - min(flex_vals)) if flex_vals else None,
            "by_target_tokens": by_ctx,
        }

    return {
        "configs": configs_summary,
        "notes": [
            "base_normal_k0 isolates pure LoRA delta kernel cost under matched K=0 decoding.",
            "base_mtp_k2 shows full throughput gap while Garlic 1.50 gates LoRA requests to normal decoding.",
        ],
    }


def _scrub_strings(obj: Any) -> Any:
    if isinstance(obj, dict):
        return {k: _scrub_strings(v) for k, v in obj.items()}
    if isinstance(obj, list):
        return [_scrub_strings(v) for v in obj]
    if isinstance(obj, str):
        return re.sub(r"\b192\.168\.\d{1,3}\.\d{1,3}\b", "192.0.2.1", obj)
    return obj


def sanitize_report(report: dict[str, Any]) -> dict[str, Any]:
    return _scrub_strings(copy.deepcopy(report))


def _ftp_connect(host: str, port: int) -> ftplib.FTP:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=15)
    ftp.login()
    return ftp


def _set_bench_mode(host: str, ftp_port: int, value: bytes | None) -> None:
    ftp = _ftp_connect(host, ftp_port)
    try:
        bench_modes.restore(ftp, bench_modes.MODE, value)
    finally:
        ftp.quit()


def _fetch_bench_mode(host: str, ftp_port: int) -> bytes | None:
    ftp = _ftp_connect(host, ftp_port)
    try:
        return bench_modes.fetch(ftp, bench_modes.MODE)
    finally:
        ftp.quit()


def _extract_lora_entry_meta(lora_state: dict[str, Any], act_resp: dict[str, Any], adapter: str) -> dict[str, Any]:
    entries = lora_state.get("entries") if isinstance(lora_state, dict) else None
    entry_match: dict[str, Any] = {}
    if isinstance(entries, list):
        for ent in entries:
            if isinstance(ent, dict) and ent.get("name") == adapter:
                entry_match = ent
                break
    return {
        "rank": entry_match.get("rank", lora_state.get("rank", act_resp.get("rank"))),
        "used_bytes": lora_state.get("used", act_resp.get("used")),
        "tensors": entry_match.get("tensors", lora_state.get("tensors", act_resp.get("tensors"))),
    }


def run_gpu04_lora_matrix(
    *,
    host: str,
    port: int,
    ftp_port: int,
    key: str,
    pair_dir: Path,
    adapters: list[str],
    context_sizes: list[int],
    workload: str,
    max_tokens: int,
    seed: int,
    out_path: Path | None,
    include_base_normal: bool = True,
    include_lora_spec_fixed: bool = False,
    client_factory: Callable[[str, str], prof.ProfilerClient] = prof.ProfilerClient,
    ftp_fetch_mode: Callable[[str, int], bytes | None] = _fetch_bench_mode,
    ftp_set_mode: Callable[[str, int, bytes | None], None] = _set_bench_mode,
    ftp_upload_pair: Callable[[str, int, Path, str], dict[str, int]] = val.ftp_upload_adapter_pair,
    ftp_delete_pair: Callable[[str, int, str], dict[str, Any]] = val.ftp_delete_adapter_pair,
    ftp_leftovers: Callable[[str, int], list[str]] = val.ftp_list_lora_leftovers,
) -> dict[str, Any]:
    client = client_factory(f"http://{host}:{port}", key)
    preflight_health = client.get_json("/health")
    if preflight_health.get("api_job_state") != "idle":
        raise RuntimeError(f"PS4 API must be idle at preflight, got: {preflight_health}")
    preflight_lora = client.get_json("/v1/lora")
    if preflight_lora.get("used", 0) != 0 or preflight_lora.get("active") is not None:
        raise RuntimeError(f"PS4 LoRA registry must be empty at preflight, got: {preflight_lora}")
    initial_leftovers = ftp_leftovers(host, ftp_port)
    if initial_leftovers:
        raise RuntimeError(f"PS4 /data already has .lora. leftovers at preflight: {initial_leftovers}")

    for adapter in adapters:
        for ext in ("bin", "json"):
            local = pair_dir / f"{adapter}.lora.{ext}"
            if not local.is_file():
                raise FileNotFoundError(f"missing local adapter artifact: {local}")

    orig_bench_mode = ftp_fetch_mode(host, ftp_port)

    config_runs: dict[str, list[dict[str, Any]]] = {}
    adapter_meta: dict[str, dict[str, Any]] = {}
    adapter_events: dict[str, Any] = {}
    cleanup_errors: list[str] = []

    report: dict[str, Any] = {
        "schema_version": 1,
        "kind": "ps4_lora_gpu04_context_scaling",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "complete": False,
        "base_url": f"http://{host}:{port}",
        "config": {
            "context_sizes": context_sizes,
            "workload": workload,
            "max_tokens": max_tokens,
            "temperature": 0,
            "seed": seed,
            "include_base_normal": include_base_normal,
            "include_lora_spec_fixed": include_lora_spec_fixed,
            "adapters": adapters,
        },
        "preflight": {
            "health": preflight_health,
            "lora": preflight_lora,
            "original_bench_mode_hex": orig_bench_mode.hex() if orig_bench_mode is not None else None,
        },
        "adapter_events": adapter_events,
        "runs": config_runs,
        "summary": {},
        "postflight": {},
    }
    if out_path is not None:
        prof.atomic_write_json(out_path, report)

    def _checkpoint() -> None:
        report["summary"] = summarize_gpu04_scaling(config_runs, adapter_meta)
        if out_path is not None:
            prof.atomic_write_json(out_path, report)

    try:
        # 1) base_mtp_k2 (default configured mode without bench_mode override)
        if orig_bench_mode is not None:
            ftp_set_mode(host, ftp_port, None)
        config_runs["base_mtp_k2"] = []
        for ctx in context_sizes:
            entry = run_single_context(
                client,
                config_name="base_mtp_k2",
                adapter_name=None,
                target_tokens=ctx,
                workload=workload,
                max_tokens=max_tokens,
                seed=seed,
            )
            config_runs["base_mtp_k2"].append(entry)
            print(
                f"[base_mtp_k2 ctx={ctx}] ptok={entry['derived']['prompt_tokens']} "
                f"prefill={entry['derived']['prefill_tok_per_s']} tok/s "
                f"dec={entry['derived']['decode_tok_per_s']} tok/s",
                flush=True,
            )
        _checkpoint()

        # 2) base_normal_k0 (matched K=0 baseline)
        if include_base_normal:
            ftp_set_mode(host, ftp_port, b"normal\n")
            config_runs["base_normal_k0"] = []
            for ctx in context_sizes:
                entry = run_single_context(
                    client,
                    config_name="base_normal_k0",
                    adapter_name=None,
                    target_tokens=ctx,
                    workload=workload,
                    max_tokens=max_tokens,
                    seed=seed,
                )
                config_runs["base_normal_k0"].append(entry)
                print(
                    f"[base_normal_k0 ctx={ctx}] ptok={entry['derived']['prompt_tokens']} "
                    f"prefill={entry['derived']['prefill_tok_per_s']} tok/s "
                    f"dec={entry['derived']['decode_tok_per_s']} tok/s",
                    flush=True,
                )
            ftp_set_mode(host, ftp_port, None)
            _checkpoint()

        # 3) Each validated LoRA adapter in clean activation/deactivation brackets
        for adapter in adapters:
            uploaded: dict[str, int] = {}
            deact_resp: dict[str, Any] | None = None
            del_info: dict[str, Any] | None = None
            try:
                uploaded = ftp_upload_pair(host, ftp_port, pair_dir, adapter)
                act_resp = client.post_json("/v1/lora/activate", {"name": adapter})
                client.wait_idle()
                lora_state = client.get_json("/v1/lora")
                if lora_state.get("active") != adapter:
                    raise RuntimeError(f"expected active adapter {adapter!r}, got {lora_state}")
                meta = _extract_lora_entry_meta(lora_state, act_resp, adapter)
                adapter_meta[adapter] = meta

                def _sweep_adapter_mode(cfg_key: str) -> None:
                    config_runs[cfg_key] = []
                    for ctx in context_sizes:
                        entry = run_single_context(
                            client,
                            config_name=cfg_key,
                            adapter_name=adapter,
                            target_tokens=ctx,
                            workload=workload,
                            max_tokens=max_tokens,
                            seed=seed,
                        )
                        config_runs[cfg_key].append(entry)
                        print(
                            f"[{cfg_key} r={meta['rank']} ctx={ctx}] "
                            f"ptok={entry['derived']['prompt_tokens']} "
                            f"prefill={entry['derived']['prefill_tok_per_s']} tok/s "
                            f"dec={entry['derived']['decode_tok_per_s']} tok/s "
                            f"d_pf={entry['derived']['lora_prefill_dispatches']} "
                            f"d_dec={entry['derived']['lora_decode_dispatches']}",
                            flush=True,
                        )
                    _checkpoint()

                _sweep_adapter_mode(adapter)
                if include_lora_spec_fixed:
                    spec_key = f"{adapter}:lora_spec_fixed"
                    adapter_meta[spec_key] = meta
                    ftp_set_mode(host, ftp_port, b"lora_spec_fixed\n")
                    _sweep_adapter_mode(spec_key)
                    ftp_set_mode(host, ftp_port, None)
            finally:
                if include_lora_spec_fixed:
                    try:
                        ftp_set_mode(host, ftp_port, None)
                    except Exception as exc:
                        cleanup_errors.append(f"clear lora_spec_fixed for {adapter}: {exc}")
                try:
                    cur_lora = client.get_json("/v1/lora")
                    if cur_lora.get("active") is not None:
                        deact_resp = client.post_json("/v1/lora/deactivate", {})
                        client.wait_idle()
                except Exception as exc:
                    cleanup_errors.append(f"deactivate {adapter}: {exc}")
                try:
                    del_info = ftp_delete_pair(host, ftp_port, adapter) if uploaded else {"deleted": [], "errors": []}
                    if del_info.get("errors"):
                        cleanup_errors.extend(del_info["errors"])
                except Exception as exc:
                    cleanup_errors.append(f"ftp delete {adapter}: {exc}")
                adapter_events[adapter] = {
                    "uploaded": uploaded,
                    "meta": adapter_meta.get(adapter),
                    "deactivated": deact_resp,
                    "ftp_deleted": del_info,
                }
                if out_path is not None:
                    prof.atomic_write_json(out_path, report)

        report["complete"] = True
    finally:
        try:
            ftp_set_mode(host, ftp_port, orig_bench_mode)
        except Exception as exc:
            cleanup_errors.append(f"restore bench_mode: {exc}")

        try:
            post_health = client.get_json("/health")
            post_lora = client.get_json("/v1/lora")
            post_stats = client.get_json("/v1/stats")
            post_leftovers = ftp_leftovers(host, ftp_port)
            restored_mode = ftp_fetch_mode(host, ftp_port)
            mem = post_stats.get("memory", {})
            flex_end = mem.get("flexible_pool_available", {}).get("bytes")
            report["postflight"] = {
                "health": post_health,
                "lora": post_lora,
                "flexible_pool_available_bytes": flex_end,
                "ftp_lora_leftovers": post_leftovers,
                "bench_mode_restored": restored_mode == orig_bench_mode,
                "cleanup_errors": cleanup_errors,
            }
            if cleanup_errors or post_leftovers or post_lora.get("used", 0) != 0 or restored_mode != orig_bench_mode:
                report["complete"] = False
        except Exception as exc:
            cleanup_errors.append(f"postflight check: {exc}")
            report["postflight"] = {"cleanup_errors": cleanup_errors}
            report["complete"] = False

        _checkpoint()

    return report


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Live PS4 GPU-04 Context-Scaling x LoRA Rank Benchmark.")
    ap.add_argument("--host", default=DEFAULT_HOST)
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--ftp-port", type=int, default=DEFAULT_FTP_PORT)
    ap.add_argument("--key-file", type=Path, default=Path("build/hardware-s057/api-key.txt"))
    ap.add_argument("--pair-dir", type=Path, default=Path("build/hardware-s060/candidates/pair"))
    ap.add_argument("--adapters", default=",".join(DEFAULT_ADAPTERS))
    ap.add_argument("--context-sizes", default=",".join(str(x) for x in DEFAULT_CONTEXT_SIZES))
    ap.add_argument("--workload", choices=("code", "prose", "repetitive"), default="code")
    ap.add_argument("--max-tokens", type=int, default=48)
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--skip-base-normal", action="store_true")
    ap.add_argument("--include-lora-spec-fixed", action="store_true")
    ap.add_argument("--out", type=Path, default=Path("build/hardware-s060/lora-gpu04-scaling-150.json"))
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)

    key = prof.load_key(args.key_file)
    report = run_gpu04_lora_matrix(
        host=args.host,
        port=args.port,
        ftp_port=args.ftp_port,
        key=key,
        pair_dir=args.pair_dir,
        adapters=parse_csv(args.adapters),
        context_sizes=parse_context_sizes(args.context_sizes),
        workload=args.workload,
        max_tokens=args.max_tokens,
        seed=args.seed,
        out_path=args.out,
        include_base_normal=not args.skip_base_normal,
        include_lora_spec_fixed=args.include_lora_spec_fixed,
    )
    if args.sanitized_out is not None:
        prof.atomic_write_json(args.sanitized_out, sanitize_report(report))
    return 0 if report.get("complete") else 1


if __name__ == "__main__":
    raise SystemExit(main())
