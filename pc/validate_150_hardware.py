#!/usr/bin/env python3
"""Live validation harness for Garlic LLM 1.50 on PS4 (PR-33).

Verifies on-console (without probing port 9090 or invoking quarantined commands):
1. OpenAPI 1.50 surface (all 13 routes including /v1/sidecar, /v1/experts, /v1/experts/route).
2. Fail-closed /v1/sidecar enforcement (401 unauth, 400 malformed, 403 policy denied).
3. /v1/experts and /v1/experts/route schema, Phase 3 budget fields, 400/404 handling.
4. CPU-only route execution (/v1/experts, /v1/experts/route, /v1/sidecar) DURING active GPU
   decode (observing /health api_job_state == "running" with zero 503 contention).
5. Bug 8865018 fix under zero-wait back-to-back cycles (chat -> lora/activate -> chat ->
   lora/deactivate with 0 ms pause and no /health polling): 0 HTTP 503 busy expected.
6. /v1/stats memory invariance and read-only sanitized /data/ps4ai_log.txt startup telemetry.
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
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.ps4_gpu_profiler as prof  # noqa: E402

EXPECTED_ROUTES = frozenset(
    {
        "/",
        "/health",
        "/models",
        "/openapi.json",
        "/v1/chat/completions",
        "/v1/experts",
        "/v1/experts/route",
        "/v1/lora",
        "/v1/lora/activate",
        "/v1/lora/deactivate",
        "/v1/models",
        "/v1/sidecar",
        "/v1/stats",
    }
)

LOG_PREFIXES = (
    "starting",
    "GPU memory used",
    "system RAM free",
    "language model ready",
    "lora:",
    "experts:",
    "sidecar:",
    "native input:",
    "native keyboard:",
    "native mouse:",
    "api:",
)


def _http_call(
    base_url: str,
    method: str,
    path: str,
    *,
    key: str | None = None,
    body_obj: Any = None,
    raw_body: bytes | None = None,
    timeout: float = 120.0,
) -> tuple[int, Any, float]:
    url = base_url.rstrip("/") + path
    data: bytes | None = raw_body
    if body_obj is not None:
        data = json.dumps(body_obj).encode("utf-8")
    elif method == "POST" and data is None:
        data = b""
    req = urllib.request.Request(url, data=data, method=method)
    if key is not None:
        req.add_header("Authorization", f"Bearer {key}")
    if data is not None:
        req.add_header("Content-Type", "application/json")
    t0 = time.monotonic()
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", errors="replace")
            elapsed_ms = (time.monotonic() - t0) * 1000.0
            return resp.status, json.loads(raw) if raw else None, round(elapsed_ms, 2)
    except urllib.error.HTTPError as err:
        raw = err.read().decode("utf-8", errors="replace")
        elapsed_ms = (time.monotonic() - t0) * 1000.0
        try:
            parsed: Any = json.loads(raw) if raw else None
        except json.JSONDecodeError:
            parsed = raw
        return err.code, parsed, round(elapsed_ms, 2)


def ftp_upload_adapter_pair(host: str, port: int, stage_dir: Path, adapter: str) -> dict[str, int]:
    uploaded: dict[str, int] = {}
    with ftplib.FTP() as ftp:
        ftp.connect(host, port, timeout=15)
        ftp.login()
        for ext in ("bin", "json"):
            local = stage_dir / f"{adapter}.lora.{ext}"
            if not local.is_file():
                raise FileNotFoundError(f"missing local adapter artifact: {local}")
            remote = f"/data/{adapter}.lora.{ext}"
            with local.open("rb") as fh:
                ftp.storbinary(f"STOR {remote}", fh, blocksize=1 << 18)
            rsize = ftp.size(remote)
            if rsize != local.stat().st_size:
                raise RuntimeError(f"FTP size mismatch for {remote}: {rsize} != {local.stat().st_size}")
            uploaded[remote] = int(rsize)
    return uploaded


def ftp_delete_adapter_pair(host: str, port: int, adapter: str) -> dict[str, Any]:
    deleted: list[str] = []
    errors: list[str] = []
    try:
        with ftplib.FTP() as ftp:
            ftp.connect(host, port, timeout=15)
            ftp.login()
            for ext in ("bin", "json"):
                remote = f"/data/{adapter}.lora.{ext}"
                try:
                    ftp.delete(remote)
                    deleted.append(remote)
                except ftplib.error_perm as exc:
                    if "550" not in str(exc):
                        errors.append(f"{remote}: {exc}")
    except Exception as exc:
        errors.append(f"ftp cleanup error: {exc}")
    return {"deleted": deleted, "errors": errors}


def ftp_list_lora_leftovers(host: str, port: int) -> list[str]:
    with ftplib.FTP() as ftp:
        ftp.connect(host, port, timeout=15)
        ftp.login()
        names = ftp.nlst("/data")
    return sorted(Path(n).name for n in names if ".lora." in Path(n).name)


def ftp_read_log_excerpt(host: str, port: int, remote_path: str = "/data/ps4ai_log.txt") -> dict[str, Any]:
    buf = bytearray()
    with ftplib.FTP() as ftp:
        ftp.connect(host, port, timeout=15)
        ftp.login()
        ftp.retrbinary(f"RETR {remote_path}", buf.extend)
    lines = buf.decode("utf-8", errors="replace").splitlines()
    selected = []
    for raw in lines:
        cleaned = re.sub(r"\b192\.168\.\d{1,3}\.\d{1,3}\b", "192.0.2.1", raw.strip())
        if any(p in cleaned for p in LOG_PREFIXES):
            selected.append(cleaned)
    return {"line_count": len(lines), "selected_lines": selected[:64]}


def sanitize_text(text: str, key: str | None = None) -> str:
    out = re.sub(r"\b192\.168\.\d{1,3}\.\d{1,3}\b", "192.0.2.1", text)
    out = re.sub(r"(?i)[a-z]:[\\/][^\s\"']+", "<host-path>", out)
    out = re.sub(r"RobertoQ", "<user>", out, flags=re.IGNORECASE)
    if key:
        out = out.replace(key, "<api-key>")
    return out


def sanitize_report(report: dict[str, Any], *, key: str | None = None) -> dict[str, Any]:
    raw = json.dumps(report)
    redacted = sanitize_text(raw, key=key)
    out = json.loads(redacted)
    out["base_url"] = "http://<ps4-lan>:8080"
    if isinstance(out.get("ftp_target"), dict):
        out["ftp_target"]["host"] = "192.0.2.1"
    return out


def run_validation(
    base_url: str,
    key: str,
    *,
    ftp_host: str,
    ftp_port: int,
    stage_dir: Path,
    race_adapter: str = "qwen35-9b-terse",
    race_cycles: int = 20,
    timeout: float = 120.0,
) -> dict[str, Any]:
    if race_cycles < 1 or race_cycles > 100:
        raise ValueError("race_cycles must be in 1..100")

    preflight_health_st, preflight_health, _ = _http_call(base_url, "GET", "/health", key=key, timeout=timeout)
    if preflight_health_st != 200 or not isinstance(preflight_health, dict) or preflight_health.get("api_job_state") != "idle":
        raise RuntimeError(f"preflight /health failed: {preflight_health_st} {preflight_health}")

    _, stats_before, _ = _http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
    _, lora_before, _ = _http_call(base_url, "GET", "/v1/lora", key=key, timeout=timeout)
    if isinstance(lora_before, dict) and lora_before.get("active") is not None:
        raise RuntimeError(f"preflight /v1/lora not clean: {lora_before}")

    # Check 1: OpenAPI 1.50 surface
    oa_st, oa_body, oa_ms = _http_call(base_url, "GET", "/openapi.json", key=key, timeout=timeout)
    paths_found = set(oa_body.get("paths", {}).keys()) if isinstance(oa_body, dict) else set()
    openapi_check = {
        "status": oa_st,
        "latency_ms": oa_ms,
        "version": oa_body.get("info", {}).get("version") if isinstance(oa_body, dict) else None,
        "paths_count": len(paths_found),
        "expected_routes_present": EXPECTED_ROUTES.issubset(paths_found),
        "passed": oa_st == 200 and isinstance(oa_body, dict) and oa_body.get("info", {}).get("version") == "1.50" and EXPECTED_ROUTES.issubset(paths_found),
    }

    # Check 2: PR-27 POST /v1/sidecar fail-closed
    sc_unauth_st, _, _ = _http_call(
        base_url,
        "POST",
        "/v1/sidecar",
        key=None,
        body_obj={"api_version": 1, "app_id": "probe", "op": "ping", "max_tokens": 0, "payload": ""},
        timeout=timeout,
    )
    sc_bad_st, sc_bad_body, _ = _http_call(
        base_url,
        "POST",
        "/v1/sidecar",
        key=key,
        body_obj={"bad": 1},
        timeout=timeout,
    )
    sc_denied_st, sc_denied_body, sc_denied_ms = _http_call(
        base_url,
        "POST",
        "/v1/sidecar",
        key=key,
        body_obj={"api_version": 1, "app_id": "probe", "op": "ping", "max_tokens": 0, "payload": ""},
        timeout=timeout,
    )
    sidecar_check = {
        "unauth_status": sc_unauth_st,
        "bad_json_status": sc_bad_st,
        "bad_json_code": sc_bad_body.get("error", {}).get("code") if isinstance(sc_bad_body, dict) else None,
        "fail_closed_status": sc_denied_st,
        "fail_closed_code": sc_denied_body.get("error", {}).get("code") if isinstance(sc_denied_body, dict) else None,
        "latency_ms": sc_denied_ms,
        "passed": (
            sc_unauth_st == 401
            and sc_bad_st == 400
            and isinstance(sc_bad_body, dict)
            and sc_bad_body.get("error", {}).get("code") == "invalid_body"
            and sc_denied_st == 403
            and isinstance(sc_denied_body, dict)
            and sc_denied_body.get("error", {}).get("code") == "sidecar_denied"
        ),
    }

    # Check 3: PR-32 GET /v1/experts & POST /v1/experts/route
    exp_unauth_st, _, _ = _http_call(base_url, "GET", "/v1/experts", key=None, timeout=timeout)
    exp_get_st, exp_get_body, exp_get_ms = _http_call(base_url, "GET", "/v1/experts", key=key, timeout=timeout)
    rt_bad_st, rt_bad_body, _ = _http_call(base_url, "POST", "/v1/experts/route", key=key, raw_body=b"{not-json", timeout=timeout)
    rt_miss_st, rt_miss_body, rt_miss_ms = _http_call(
        base_url, "POST", "/v1/experts/route", key=key, body_obj={"domain": "general"}, timeout=timeout
    )
    qb = exp_get_body.get("quant_budget", {}) if isinstance(exp_get_body, dict) else {}
    cat = exp_get_body.get("catalog", {}) if isinstance(exp_get_body, dict) else {}
    experts_check = {
        "unauth_status": exp_unauth_st,
        "get_status": exp_get_st,
        "get_latency_ms": exp_get_ms,
        "arena_budget": cat.get("arena_budget"),
        "quant_budget": qb,
        "bad_route_status": rt_bad_st,
        "empty_route_status": rt_miss_st,
        "empty_route_code": rt_miss_body.get("error", {}).get("code") if isinstance(rt_miss_body, dict) else None,
        "route_latency_ms": rt_miss_ms,
        "passed": (
            exp_unauth_st == 401
            and exp_get_st == 200
            and cat.get("arena_budget") == 16777216
            and qb.get("fits_budget") is True
            and qb.get("direct_limit_mib") == 4512
            and qb.get("direct_used_mib") == 4510
            and qb.get("headroom_mib") == 2
            and qb.get("lora_arena_mib") == 16
            and rt_bad_st == 400
            and rt_miss_st == 404
            and isinstance(rt_miss_body, dict)
            and rt_miss_body.get("error", {}).get("code") == "expert_not_found"
        ),
    }

    # Check 4: Concurrent CPU-only routes while GPU decode is running
    gpu_result: dict[str, Any] = {}

    def _run_gpu_turn() -> None:
        st, body, ms = _http_call(
            base_url,
            "POST",
            "/v1/chat/completions",
            key=key,
            body_obj={
                "messages": [{"role": "user", "content": "Write a numbered list from 1 to 24 with one short word per line."}],
                "max_tokens": 64,
                "temperature": 0.0,
                "seed": 17,
            },
            timeout=timeout,
        )
        text = ""
        if isinstance(body, dict) and body.get("choices"):
            text = body["choices"][0].get("message", {}).get("content", "")
        gpu_result.update({"status": st, "latency_ms": ms, "reply_chars": len(text), "ok": st == 200 and len(text) > 0})

    worker = threading.Thread(target=_run_gpu_turn, daemon=True)
    worker.start()
    saw_running = False
    observed_states: list[str] = []
    poll_deadline = time.monotonic() + 10.0
    while time.monotonic() < poll_deadline:
        hst, hbody, _ = _http_call(base_url, "GET", "/health", key=key, timeout=5.0)
        state = hbody.get("api_job_state") if isinstance(hbody, dict) and hst == 200 else "unknown"
        if not observed_states or observed_states[-1] != state:
            observed_states.append(str(state))
        if state == "running":
            saw_running = True
            break
        if not worker.is_alive():
            break
        time.sleep(0.02)

    conc_exp_st, _, conc_exp_ms = _http_call(base_url, "GET", "/v1/experts", key=key, timeout=10.0)
    conc_rt_st, _, conc_rt_ms = _http_call(
        base_url, "POST", "/v1/experts/route", key=key, body_obj={"domain": "general"}, timeout=10.0
    )
    conc_sc_st, _, conc_sc_ms = _http_call(
        base_url,
        "POST",
        "/v1/sidecar",
        key=key,
        body_obj={"api_version": 1, "app_id": "probe", "op": "ping", "max_tokens": 0, "payload": ""},
        timeout=10.0,
    )
    worker.join(timeout=timeout)
    cpu_isolation_check = {
        "saw_running_state": saw_running,
        "observed_health_states": observed_states,
        "gpu_turn": gpu_result,
        "concurrent_experts_get": {"status": conc_exp_st, "latency_ms": conc_exp_ms},
        "concurrent_experts_route": {"status": conc_rt_st, "latency_ms": conc_rt_ms},
        "concurrent_sidecar": {"status": conc_sc_st, "latency_ms": conc_sc_ms},
        "passed": (
            saw_running
            and gpu_result.get("ok") is True
            and conc_exp_st == 200
            and conc_rt_st == 404
            and conc_sc_st == 403
        ),
    }

    # Check 5: Zero-wait back-to-back post-200 race test (Bug 8865018 verification)
    uploaded_files = ftp_upload_adapter_pair(ftp_host, ftp_port, stage_dir, race_adapter)
    race_records: list[dict[str, Any]] = []
    http_503_count = 0
    other_errors: list[dict[str, Any]] = []
    cleanup_ftp: dict[str, Any] = {"deleted": [], "errors": []}
    stats_after_warmup: Any = None
    try:
        for cycle in range(1, race_cycles + 1):
            steps = [
                ("chat_base", "/v1/chat/completions", {"messages": [{"role": "user", "content": "2+2="}], "max_tokens": 4, "temperature": 0.0, "seed": 17}),
                ("lora_activate", "/v1/lora/activate", {"name": race_adapter}),
                ("chat_lora", "/v1/chat/completions", {"messages": [{"role": "user", "content": "3+3="}], "max_tokens": 4, "temperature": 0.0, "seed": 17}),
                ("lora_deactivate", "/v1/lora/deactivate", {}),
            ]
            cycle_ms: dict[str, float] = {}
            cycle_statuses: dict[str, int] = {}
            for step_name, path, payload in steps:
                st, resp_body, ms = _http_call(base_url, "POST", path, key=key, body_obj=payload, timeout=timeout)
                cycle_ms[step_name] = ms
                cycle_statuses[step_name] = st
                if st == 503:
                    http_503_count += 1
                    other_errors.append({"cycle": cycle, "step": step_name, "status": st, "body": resp_body})
                elif st != 200 or (isinstance(resp_body, dict) and resp_body.get("ok") is False):
                    other_errors.append({"cycle": cycle, "step": step_name, "status": st, "body": resp_body})
            race_records.append({"cycle": cycle, "statuses": cycle_statuses, "latencies_ms": cycle_ms})
            if cycle == 1:
                _, stats_after_warmup, _ = _http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
    finally:
        try:
            st_l, lora_cur, _ = _http_call(base_url, "GET", "/v1/lora", key=key, timeout=10.0)
            if st_l == 200 and isinstance(lora_cur, dict) and lora_cur.get("active") is not None:
                _http_call(base_url, "POST", "/v1/lora/deactivate", key=key, body_obj={}, timeout=30.0)
        except Exception as exc:
            cleanup_ftp["errors"].append(f"deactivate cleanup: {exc}")
        del_res = ftp_delete_adapter_pair(ftp_host, ftp_port, race_adapter)
        cleanup_ftp["deleted"].extend(del_res["deleted"])
        cleanup_ftp["errors"].extend(del_res["errors"])

    act_lat = [r["latencies_ms"]["lora_activate"] for r in race_records]
    deact_lat = [r["latencies_ms"]["lora_deactivate"] for r in race_records]
    race_check = {
        "adapter": race_adapter,
        "cycles": race_cycles,
        "total_posts": race_cycles * 4,
        "http_503_busy_count": http_503_count,
        "other_error_count": len(other_errors),
        "errors": other_errors[:10],
        "activate_ms": {
            "min": min(act_lat),
            "median": round(statistics.median(act_lat), 2),
            "max": max(act_lat),
        },
        "deactivate_ms": {
            "min": min(deact_lat),
            "median": round(statistics.median(deact_lat), 2),
            "max": max(deact_lat),
        },
        "uploaded_bytes": uploaded_files,
        "passed": http_503_count == 0 and len(other_errors) == 0,
    }

    # Check 6: /v1/stats memory drift & boot log
    _, stats_after, _ = _http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
    _, postflight_health, _ = _http_call(base_url, "GET", "/health", key=key, timeout=timeout)
    _, postflight_lora, _ = _http_call(base_url, "GET", "/v1/lora", key=key, timeout=timeout)
    leftovers = ftp_list_lora_leftovers(ftp_host, ftp_port)
    boot_log = ftp_read_log_excerpt(ftp_host, ftp_port)

    flex_before = stats_before.get("memory", {}).get("flexible_pool_available", {}).get("bytes") if isinstance(stats_before, dict) else None
    flex_after_warmup = stats_after_warmup.get("memory", {}).get("flexible_pool_available", {}).get("bytes") if isinstance(stats_after_warmup, dict) else None
    flex_after = stats_after.get("memory", {}).get("flexible_pool_available", {}).get("bytes") if isinstance(stats_after, dict) else None
    direct_total = stats_after.get("memory", {}).get("direct_pool_total", {}).get("bytes") if isinstance(stats_after, dict) else None
    flex_boot_delta = (flex_after - flex_before) if isinstance(flex_before, int) and isinstance(flex_after, int) else None
    flex_steady_drift = (flex_after - flex_after_warmup) if isinstance(flex_after_warmup, int) and isinstance(flex_after, int) else None

    stats_check = {
        "direct_pool_total_bytes": direct_total,
        "flex_before_bytes": flex_before,
        "flex_after_warmup_bytes": flex_after_warmup,
        "flex_after_bytes": flex_after,
        "flex_boot_to_end_delta_bytes": flex_boot_delta,
        "flex_steady_drift_bytes": flex_steady_drift,
        "flex_free_drift_bytes": flex_steady_drift,
        "metrics_after": stats_after.get("metrics") if isinstance(stats_after, dict) else None,
        "boot_log_excerpt": boot_log,
        "passed": flex_steady_drift == 0 and isinstance(direct_total, int) and direct_total > 0,
    }

    postflight_clean = (
        isinstance(postflight_health, dict)
        and postflight_health.get("api_job_state") == "idle"
        and isinstance(postflight_lora, dict)
        and postflight_lora.get("active") is None
        and postflight_lora.get("used") == 0
        and len(leftovers) == 0
        and len(cleanup_ftp["errors"]) == 0
    )

    overall_ok = (
        openapi_check["passed"]
        and sidecar_check["passed"]
        and experts_check["passed"]
        and cpu_isolation_check["passed"]
        and race_check["passed"]
        and stats_check["passed"]
        and postflight_clean
    )

    return {
        "schema_version": 1,
        "kind": "garlic_150_hardware_validation",
        "evidence_status": "Medido",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": base_url,
        "ftp_target": {"host": ftp_host, "port": ftp_port},
        "ok": overall_ok,
        "checks": {
            "openapi_150": openapi_check,
            "sidecar_fail_closed": sidecar_check,
            "experts_cpu_routes": experts_check,
            "cpu_isolation_during_gpu_decode": cpu_isolation_check,
            "zero_wait_503_race_8865018": race_check,
            "stats_and_boot_log": stats_check,
        },
        "ftp_cleanup": cleanup_ftp,
        "ftp_lora_leftovers": leftovers,
        "postflight": {"health": postflight_health, "lora": postflight_lora},
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base-url", default="http://192.168.137.2:8080")
    ap.add_argument("--key-file", type=Path, required=True)
    ap.add_argument("--ftp-host", default="192.168.137.2")
    ap.add_argument("--ftp-port", type=int, default=2121)
    ap.add_argument("--stage-dir", type=Path, required=True)
    ap.add_argument("--race-adapter", default="qwen35-9b-terse")
    ap.add_argument("--race-cycles", type=int, default=20)
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)

    key = prof.load_key(args.key_file)
    report = run_validation(
        args.base_url,
        key,
        ftp_host=args.ftp_host,
        ftp_port=args.ftp_port,
        stage_dir=args.stage_dir,
        race_adapter=args.race_adapter,
        race_cycles=args.race_cycles,
        timeout=args.timeout,
    )
    prof.atomic_write_json(args.out, report)
    if args.sanitized_out is not None:
        prof.atomic_write_json(args.sanitized_out, sanitize_report(report, key=key))
    print(
        json.dumps(
            {
                "ok": report["ok"],
                "race_503_count": report["checks"]["zero_wait_503_race_8865018"]["http_503_busy_count"],
                "race_total_posts": report["checks"]["zero_wait_503_race_8865018"]["total_posts"],
                "saw_gpu_running": report["checks"]["cpu_isolation_during_gpu_decode"]["saw_running_state"],
                "flex_drift": report["checks"]["stats_and_boot_log"]["flex_free_drift_bytes"],
                "out": str(args.out),
            }
        )
    )
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
