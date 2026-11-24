#!/usr/bin/env python3
"""Live hardware validation harness for Garlic LLM 1.53 on PS4 (PR-42).

Verifies on physical console (never touching port 9090 or quarantined commands):
1. OpenAPI 1.53 surface (15 routes including POST /v1/sidecar/reload).
2. LoRA x MTP default under #ifdef GARLIC_SPEC (active without garlic_bench_mode.txt)
   plus /data/garlic_lora_spec.txt ('0' = off) kill-switch and recovery.
3. CPU-only POST /v1/sidecar/reload lifecycle + live POST /v1/sidecar 200 OK
   (ping, capabilities, memory-query), 401/403 negative guards, concurrent
   execution during active GPU decode (zero 503 busy), fail-closed 400
   invalid_firewall_policy preserving prior valid policy, and guaranteed cleanup.
"""

from __future__ import annotations

import argparse
import datetime
import json
import secrets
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
import pc.validate_151_hardware as v151  # noqa: E402

EXPECTED_ROUTES_153 = v151.EXPECTED_ROUTES_151 | frozenset({"/v1/sidecar/reload"})
LORA_SPEC_REMOTE_PATH = "/data/garlic_lora_spec.txt"
FIREWALL_REMOTE_PATH = "/data/garlic_firewall.txt"
SIDECAR_CLIENTS_REMOTE_PATH = "/data/garlic_sidecar_clients.txt"
GREEDY_PROMPT = v151.GREEDY_PROMPTS[0]["prompt"]


def _ftp_restore_optional(host: str, port: int, remote_path: str, data: bytes | None) -> None:
    if data is None:
        v151.ftp_delete_if_present(host, port, remote_path)
    else:
        v151.ftp_upload_bytes(host, port, remote_path, data)


def run_validation(
    base_url: str,
    key: str,
    *,
    ftp_host: str,
    ftp_port: int,
    stage_dir: Path,
    adapter: str = "qwen35-9b-terse",
    expected_version: str = "1.53",
    max_tokens: int = 32,
    seed: int = 17,
    timeout: float = 120.0,
) -> dict[str, Any]:
    for ext in ("bin", "json"):
        p = stage_dir / f"{adapter}.lora.{ext}"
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

    orig_mode = v151.ftp_read_optional_bytes(ftp_host, ftp_port, bench_modes.MODE)
    orig_lora_spec = v151.ftp_read_optional_bytes(ftp_host, ftp_port, LORA_SPEC_REMOTE_PATH)
    orig_firewall = v151.ftp_read_optional_bytes(ftp_host, ftp_port, FIREWALL_REMOTE_PATH)
    orig_clients = v151.ftp_read_optional_bytes(ftp_host, ftp_port, SIDECAR_CLIENTS_REMOTE_PATH)

    flex_series: list[int] = []
    cleanup_errors: list[str] = []

    def _record_flex(derived: dict[str, Any]) -> None:
        v = derived.get("flexible_pool_available_bytes")
        if isinstance(v, int):
            flex_series.append(v)

    # 1) OpenAPI 1.53 surface
    oa_st, oa_body, oa_ms = v150._http_call(base_url, "GET", "/openapi.json", key=key, timeout=timeout)
    paths = set(oa_body.get("paths", {}).keys()) if isinstance(oa_body, dict) else set()
    openapi_check = {
        "status": oa_st,
        "latency_ms": oa_ms,
        "expected_version": expected_version,
        "version": oa_body.get("info", {}).get("version") if isinstance(oa_body, dict) else None,
        "paths_count": len(paths),
        "expected_routes_present": EXPECTED_ROUTES_153.issubset(paths),
        "passed": (
            oa_st == 200
            and isinstance(oa_body, dict)
            and oa_body.get("info", {}).get("version") == expected_version
            and EXPECTED_ROUTES_153.issubset(paths)
        ),
    }

    # 2) LoRA x MTP default + /data/garlic_lora_spec.txt ('0' = off) kill-switch
    lora_spec_check: dict[str, Any] = {}
    adapter_uploaded: dict[str, int] = {}
    try:
        v151.ftp_write_mode(ftp_host, ftp_port, None)
        v151.ftp_delete_if_present(ftp_host, ftp_port, LORA_SPEC_REMOTE_PATH)
        adapter_uploaded = v150.ftp_upload_adapter_pair(ftp_host, ftp_port, stage_dir, adapter)
        act_st, act_body, _ = v150._http_call(
            base_url, "POST", "/v1/lora/activate", key=key, body_obj={"name": adapter}, timeout=timeout
        )
        v151._wait_idle(base_url, key)
        if act_st != 200 or not isinstance(act_body, dict) or act_body.get("active") != adapter:
            raise RuntimeError(f"activate {adapter} failed: {act_st} {act_body}")

        def_m = v151._run_chat_turn(
            base_url, key, prompt=GREEDY_PROMPT, max_tokens=max_tokens, seed=seed, timeout=timeout
        )
        _record_flex(def_m["derived"])

        v151.ftp_upload_bytes(ftp_host, ftp_port, LORA_SPEC_REMOTE_PATH, b"0\n")
        kill_m = v151._run_chat_turn(
            base_url, key, prompt=GREEDY_PROMPT, max_tokens=max_tokens, seed=seed, timeout=timeout
        )
        _record_flex(kill_m["derived"])

        v151.ftp_delete_if_present(ftp_host, ftp_port, LORA_SPEC_REMOTE_PATH)
        rec_m = v151._run_chat_turn(
            base_url, key, prompt=GREEDY_PROMPT, max_tokens=max_tokens, seed=seed, timeout=timeout
        )
        _record_flex(rec_m["derived"])

        deact_st, deact_body, _ = v150._http_call(
            base_url, "POST", "/v1/lora/deactivate", key=key, body_obj={}, timeout=timeout
        )
        v151._wait_idle(base_url, key)
        if deact_st != 200 or not isinstance(deact_body, dict) or not deact_body.get("ok"):
            raise RuntimeError(f"deactivate {adapter} failed: {deact_st} {deact_body}")

        base_m = v151._run_chat_turn(
            base_url, key, prompt=GREEDY_PROMPT, max_tokens=16, seed=seed, timeout=timeout
        )
        _record_flex(base_m["derived"])

        default_on_ok = (
            (def_m["derived"].get("lora_spec_requests") or 0) > 0
            and (def_m["derived"].get("spec_proposed") or 0) > 0
        )
        killswitch_ok = (
            (kill_m["derived"].get("lora_normal_requests") or 0) > 0
            and (kill_m["derived"].get("spec_proposed") or 0) == 0
        )
        recovery_ok = (
            (rec_m["derived"].get("lora_spec_requests") or 0) > 0
            and (rec_m["derived"].get("spec_proposed") or 0) > 0
        )
        base_mtp_ok = (
            (base_m["derived"].get("spec_cycles") or 0) > 0
            and (base_m["derived"].get("lora_normal_requests") or 0) == 0
            and (base_m["derived"].get("lora_spec_requests") or 0) == 0
        )
        lora_spec_check = {
            "adapter": adapter,
            "uploaded": adapter_uploaded,
            "default_on": def_m,
            "killswitch_off": kill_m,
            "recovery_default_on": rec_m,
            "base_mtp": base_m,
            "assertions": {
                "default_on_ok": default_on_ok,
                "killswitch_ok": killswitch_ok,
                "recovery_ok": recovery_ok,
                "base_mtp_ok": base_mtp_ok,
            },
            "passed": default_on_ok and killswitch_ok and recovery_ok and base_mtp_ok,
        }
    finally:
        try:
            _ftp_restore_optional(ftp_host, ftp_port, bench_modes.MODE, orig_mode)
        except Exception as exc:
            cleanup_errors.append(f"restore bench_mode: {exc}")
        try:
            _ftp_restore_optional(ftp_host, ftp_port, LORA_SPEC_REMOTE_PATH, orig_lora_spec)
        except Exception as exc:
            cleanup_errors.append(f"restore lora_spec: {exc}")
        try:
            _, lst, _ = v150._http_call(base_url, "GET", "/v1/lora", key=key, timeout=timeout)
            if isinstance(lst, dict) and lst.get("active") is not None:
                v150._http_call(base_url, "POST", "/v1/lora/deactivate", key=key, body_obj={}, timeout=timeout)
                v151._wait_idle(base_url, key)
        except Exception as exc:
            cleanup_errors.append(f"deactivate {adapter}: {exc}")
        try:
            dinfo = v150.ftp_delete_adapter_pair(ftp_host, ftp_port, adapter) if adapter_uploaded else {}
            if dinfo.get("errors"):
                cleanup_errors.extend(dinfo["errors"])
        except Exception as exc:
            cleanup_errors.append(f"delete {adapter}: {exc}")

    # 3) CPU-only POST /v1/sidecar/reload + live POST /v1/sidecar 200 OK
    sidecar_check: dict[str, Any] = {}
    ephemeral_tok = secrets.token_hex(16)
    try:
        unauth_st, _, _ = v150._http_call(base_url, "POST", "/v1/sidecar/reload", key=None, timeout=timeout)

        fw_policy = b"allow bench_user sidecar bench_app 100\nredact TOPSECRET_TOKEN_MARKER\n"
        clients_cfg = f"bench_app bench_user {ephemeral_tok} 0x0b 64 60\n".encode("ascii")
        v151.ftp_upload_bytes(ftp_host, ftp_port, FIREWALL_REMOTE_PATH, fw_policy)
        v151.ftp_upload_bytes(ftp_host, ftp_port, SIDECAR_CLIENTS_REMOTE_PATH, clients_cfg)

        rel_st, rel_body, rel_ms = v150._http_call(base_url, "POST", "/v1/sidecar/reload", key=key, timeout=timeout)

        def _call_sidecar(op: str, tok: str = ephemeral_tok) -> tuple[int, Any, float]:
            return v150._http_call(
                base_url,
                "POST",
                "/v1/sidecar",
                key=key,
                body_obj={"api_version": 1, "app_id": "bench_app", "token": tok, "op": op, "max_tokens": 0},
                timeout=timeout,
            )

        ping_st, ping_body, ping_ms = _call_sidecar("ping")
        cap_st, cap_body, cap_ms = _call_sidecar("capabilities")
        mem_st, mem_body, mem_ms = _call_sidecar("memory-query")
        bad_tok_st, bad_tok_body, _ = _call_sidecar("ping", tok="wrong-sidecar-token")
        disallowed_st, disallowed_body, _ = _call_sidecar("event-emit")

        gpu_turn: dict[str, Any] = {}

        def _gpu_chat_worker() -> None:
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

        v151._wait_idle(base_url, key)
        worker = threading.Thread(target=_gpu_chat_worker, daemon=True)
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

        c_ping_st, c_ping_body, c_ping_ms = _call_sidecar("ping")
        c_rel_st, c_rel_body, c_rel_ms = v150._http_call(base_url, "POST", "/v1/sidecar/reload", key=key, timeout=10.0)
        worker.join(timeout=timeout)
        v151._wait_idle(base_url, key)

        # Fail-closed corrupt firewall reload must return 400 invalid_firewall_policy & preserve prior valid policy.
        v151.ftp_upload_bytes(ftp_host, ftp_port, FIREWALL_REMOTE_PATH, b"invalid_directive foo bar\n")
        bad_fw_st, bad_fw_body, _ = v150._http_call(base_url, "POST", "/v1/sidecar/reload", key=key, timeout=timeout)
        pres_ping_st, pres_ping_body, _ = _call_sidecar("ping")

        sidecar_check = {
            "unauth_reload_status": unauth_st,
            "reload": {
                "status": rel_st,
                "latency_ms": rel_ms,
                "ok": rel_body.get("ok") if isinstance(rel_body, dict) else None,
                "fw_rules": rel_body.get("fw_rules") if isinstance(rel_body, dict) else None,
                "fw_redact": rel_body.get("fw_redact") if isinstance(rel_body, dict) else None,
                "clients": rel_body.get("clients") if isinstance(rel_body, dict) else None,
                "rejected": rel_body.get("rejected") if isinstance(rel_body, dict) else None,
            },
            "ops": {
                "ping": {"status": ping_st, "latency_ms": ping_ms, "op": ping_body.get("op") if isinstance(ping_body, dict) else None, "ok": ping_body.get("ok") if isinstance(ping_body, dict) else None},
                "capabilities": {"status": cap_st, "latency_ms": cap_ms, "op": cap_body.get("op") if isinstance(cap_body, dict) else None, "ok": cap_body.get("ok") if isinstance(cap_body, dict) else None},
                "memory_query": {"status": mem_st, "latency_ms": mem_ms, "op": mem_body.get("op") if isinstance(mem_body, dict) else None, "has_direct_total": isinstance(mem_body, dict) and "direct_total_bytes" in mem_body},
            },
            "negative_guards": {
                "wrong_token": {"status": bad_tok_st, "code": bad_tok_body.get("error", {}).get("code") if isinstance(bad_tok_body, dict) else None},
                "disallowed_op": {"status": disallowed_st, "code": disallowed_body.get("error", {}).get("code") if isinstance(disallowed_body, dict) else None},
            },
            "concurrent_cpu_during_gpu": {
                "saw_running_state": saw_running,
                "gpu_turn": gpu_turn,
                "sidecar_ping": {"status": c_ping_st, "latency_ms": c_ping_ms, "ok": c_ping_body.get("ok") if isinstance(c_ping_body, dict) else None},
                "sidecar_reload": {"status": c_rel_st, "latency_ms": c_rel_ms, "ok": c_rel_body.get("ok") if isinstance(c_rel_body, dict) else None},
            },
            "invalid_firewall_fail_closed": {
                "status": bad_fw_st,
                "code": bad_fw_body.get("error", {}).get("code") if isinstance(bad_fw_body, dict) else None,
                "preserved_ping_status": pres_ping_st,
                "preserved_ping_ok": pres_ping_body.get("ok") if isinstance(pres_ping_body, dict) else None,
            },
        }
    finally:
        try:
            _ftp_restore_optional(ftp_host, ftp_port, FIREWALL_REMOTE_PATH, orig_firewall)
        except Exception as exc:
            cleanup_errors.append(f"restore firewall: {exc}")
        try:
            _ftp_restore_optional(ftp_host, ftp_port, SIDECAR_CLIENTS_REMOTE_PATH, orig_clients)
        except Exception as exc:
            cleanup_errors.append(f"restore sidecar_clients: {exc}")
        try:
            fin_st, _, _ = v150._http_call(base_url, "POST", "/v1/sidecar/reload", key=key, timeout=timeout)
            sidecar_check["teardown_reload_status"] = fin_st
        except Exception as exc:
            cleanup_errors.append(f"teardown sidecar reload: {exc}")
        if orig_clients is None and orig_firewall is None:
            try:
                td_st, td_body, _ = v150._http_call(
                    base_url,
                    "POST",
                    "/v1/sidecar",
                    key=key,
                    body_obj={"api_version": 1, "app_id": "bench_app", "token": ephemeral_tok, "op": "ping", "max_tokens": 0},
                    timeout=timeout,
                )
                sidecar_check["teardown_default_denied"] = {
                    "status": td_st,
                    "code": td_body.get("error", {}).get("code") if isinstance(td_body, dict) else None,
                }
            except Exception as exc:
                cleanup_errors.append(f"teardown sidecar deny check: {exc}")

    # Guarantee ephemeral sidecar token never leaks into returned telemetry.
    if ephemeral_tok in json.dumps(sidecar_check):
        raise RuntimeError("ephemeral sidecar token leaked into validation report")
    ephemeral_tok = ""

    td_deny = sidecar_check.get("teardown_default_denied")
    sidecar_default_denied_ok = (orig_clients is not None or orig_firewall is not None) or (
        isinstance(td_deny, dict) and td_deny.get("status") == 403 and td_deny.get("code") == "sidecar_denied"
    )
    sidecar_check["passed"] = (
        sidecar_check.get("unauth_reload_status") == 401
        and sidecar_check.get("reload", {}).get("status") == 200
        and sidecar_check.get("reload", {}).get("ok") is True
        and sidecar_check.get("reload", {}).get("fw_rules") == 1
        and sidecar_check.get("reload", {}).get("fw_redact") == 1
        and sidecar_check.get("reload", {}).get("clients") == 1
        and sidecar_check.get("reload", {}).get("rejected") == 0
        and sidecar_check.get("ops", {}).get("ping", {}).get("status") == 200
        and sidecar_check.get("ops", {}).get("ping", {}).get("op") == "ping"
        and sidecar_check.get("ops", {}).get("capabilities", {}).get("status") == 200
        and sidecar_check.get("ops", {}).get("capabilities", {}).get("op") == "capabilities"
        and sidecar_check.get("ops", {}).get("memory_query", {}).get("status") == 200
        and sidecar_check.get("ops", {}).get("memory_query", {}).get("has_direct_total") is True
        and sidecar_check.get("negative_guards", {}).get("wrong_token", {}).get("status") == 401
        and sidecar_check.get("negative_guards", {}).get("wrong_token", {}).get("code") == "sidecar_auth"
        and sidecar_check.get("negative_guards", {}).get("disallowed_op", {}).get("status") == 403
        and sidecar_check.get("negative_guards", {}).get("disallowed_op", {}).get("code") == "sidecar_denied"
        and sidecar_check.get("concurrent_cpu_during_gpu", {}).get("gpu_turn", {}).get("ok") is True
        and sidecar_check.get("concurrent_cpu_during_gpu", {}).get("sidecar_ping", {}).get("status") == 200
        and sidecar_check.get("concurrent_cpu_during_gpu", {}).get("sidecar_reload", {}).get("status") == 200
        and sidecar_check.get("invalid_firewall_fail_closed", {}).get("status") == 400
        and sidecar_check.get("invalid_firewall_fail_closed", {}).get("code") == "invalid_firewall_policy"
        and sidecar_check.get("invalid_firewall_fail_closed", {}).get("preserved_ping_status") == 200
        and sidecar_check.get("teardown_reload_status") == 200
        and sidecar_default_denied_ok
    )

    # Postflight invariants
    post_h_st, post_h, _ = v150._http_call(base_url, "GET", "/health", key=key, timeout=timeout)
    post_l_st, post_l, _ = v150._http_call(base_url, "GET", "/v1/lora", key=key, timeout=timeout)
    post_s_st, post_s, _ = v150._http_call(base_url, "GET", "/v1/stats", key=key, timeout=timeout)
    end_flex = (
        post_s.get("memory", {}).get("flexible_pool_available", {}).get("bytes")
        if post_s_st == 200 and isinstance(post_s, dict)
        else None
    )
    if isinstance(end_flex, int):
        flex_series.append(end_flex)

    tail_start = max(0, len(flex_series) // 2)
    flex_tail = flex_series[tail_start:]
    steady_tail_drift = (max(flex_tail) - min(flex_tail)) if flex_tail else None
    leftover_lora = v150.ftp_list_lora_leftovers(ftp_host, ftp_port)
    restored_mode = v151.ftp_read_optional_bytes(ftp_host, ftp_port, bench_modes.MODE)
    restored_lora_spec = v151.ftp_read_optional_bytes(ftp_host, ftp_port, LORA_SPEC_REMOTE_PATH)
    restored_fw = v151.ftp_read_optional_bytes(ftp_host, ftp_port, FIREWALL_REMOTE_PATH)
    restored_clients = v151.ftp_read_optional_bytes(ftp_host, ftp_port, SIDECAR_CLIENTS_REMOTE_PATH)

    postflight_clean = (
        post_h_st == 200
        and isinstance(post_h, dict)
        and post_h.get("api_job_state") == "idle"
        and post_l_st == 200
        and isinstance(post_l, dict)
        and post_l.get("active") is None
        and post_l.get("used") == 0
        and len(leftover_lora) == 0
        and restored_mode == orig_mode
        and restored_lora_spec == orig_lora_spec
        and restored_fw == orig_firewall
        and restored_clients == orig_clients
        and len(cleanup_errors) == 0
    )

    overall_ok = (
        openapi_check["passed"]
        and lora_spec_check.get("passed") is True
        and sidecar_check["passed"]
        and postflight_clean
        and steady_tail_drift == 0
    )

    return {
        "schema_version": 1,
        "kind": "garlic_153_hardware_validation",
        "evidence_status": "Medido",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "base_url": base_url,
        "ftp_target": {"host": ftp_host, "port": ftp_port},
        "ok": overall_ok,
        "checks": {
            "openapi_153": openapi_check,
            "lora_spec_default_and_killswitch": lora_spec_check,
            "sidecar_reload_and_live_200": sidecar_check,
            "steady_flex_drift_bytes": steady_tail_drift,
            "flex_series": flex_series,
        },
        "postflight": {
            "clean": postflight_clean,
            "health": post_h,
            "lora": post_l,
            "flexible_pool_available_bytes": end_flex,
            "ftp_lora_leftovers": leftover_lora,
            "bench_mode_restored": restored_mode == orig_mode,
            "lora_spec_file_restored": restored_lora_spec == orig_lora_spec,
            "firewall_file_restored": restored_fw == orig_firewall,
            "sidecar_clients_file_restored": restored_clients == orig_clients,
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
    ap.add_argument("--adapter", default="qwen35-9b-terse")
    ap.add_argument("--expected-version", default="1.53")
    ap.add_argument("--max-tokens", type=int, default=32)
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("--out", type=Path, default=Path("build/hardware-s060/validate-153-hardware-2026-11-24.json"))
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)

    key = prof.load_key(args.key_file)
    report = run_validation(
        args.base_url,
        key,
        ftp_host=args.ftp_host,
        ftp_port=args.ftp_port,
        stage_dir=args.pair_dir,
        adapter=args.adapter,
        expected_version=args.expected_version,
        max_tokens=args.max_tokens,
        seed=args.seed,
        timeout=args.timeout,
    )
    prof.atomic_write_json(args.out, report)
    if args.sanitized_out is not None:
        prof.atomic_write_json(args.sanitized_out, v150.sanitize_report(report, key=key))
    print(json.dumps({"ok": report.get("ok"), "out": str(args.out)}))
    return 0 if report.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
