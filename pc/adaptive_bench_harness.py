"""Garlic Adaptive Runtime Acceptance & Backbone Evaluator (PR-23, stdlib-only).

Implements Section 5 (backbone selection metric with hard feasibility gates)
and Section 6 (8 global acceptance criteria with honest PENDING_HARDWARE status
whenever physical PS4 measurements are missing).
"""

from __future__ import annotations

from typing import Any


def evaluate_backbone(
    name: str,
    useful_specialists: int,
    effective_mem_gb: float,
    exec_cost_s: float,
    *,
    fits_vram: bool,
    lora_verifiable: bool,
    acceptable_ps4_perf: bool,
) -> dict[str, Any]:
    """Computes indicative §5 backbone score and mandatory migration gates."""
    if effective_mem_gb <= 0 or exec_cost_s <= 0 or useful_specialists < 0:
        raise ValueError("effective_mem_gb and exec_cost_s must be positive")
    score = float(useful_specialists) / (float(effective_mem_gb) * float(exec_cost_s))
    gates_ok = bool(fits_vram and lora_verifiable and acceptable_ps4_perf and useful_specialists >= 3)
    return {
        "name": name,
        "indicative_score": round(score, 6),
        "gates_passed": gates_ok,
        "recommended_for_migration": gates_ok,
    }


def evaluate_acceptance(evidence: dict[str, Any]) -> dict[str, Any]:
    """Evaluates the 8 §6 criteria without ever fabricating missing PS4 measurements."""
    results: dict[str, str] = {}

    def _hardware_gate(key: str, cond_fn) -> str:
        item = evidence.get(key)
        if not isinstance(item, dict) or not item.get("hardware_measured"):
            return "PENDING_HARDWARE"
        return "PASS" if cond_fn(item) else "FAIL"

    results["specialization"] = _hardware_gate(
        "specialization",
        lambda x: int(x.get("validated_loras", 0)) >= 3,
    )
    results["memory_non_growing"] = _hardware_gate(
        "memory_non_growing",
        lambda x: int(x.get("cycles", 0)) >= 100 and not bool(x.get("cumulative_growth")),
    )
    results["correctness_isolation"] = (
        "PASS"
        if evidence.get("correctness_isolation", {}).get("host_verified")
        and evidence.get("correctness_isolation", {}).get("hardware_verified")
        else ("PENDING_HARDWARE" if evidence.get("correctness_isolation", {}).get("host_verified") else "FAIL")
    )
    results["quality_improvement"] = _hardware_gate(
        "quality_improvement",
        lambda x: bool(x.get("improves_over_base")),
    )
    results["measured_performance"] = _hardware_gate(
        "measured_performance",
        lambda x: all(k in x for k in ("prefill_s", "decode_tps", "task_s")),
    )
    results["hardware_profile"] = _hardware_gate(
        "hardware_profile",
        lambda x: all(k in x for k in ("gpu_sclk", "memory_peak_mb", "thermal")),
    )
    results["security_recoverable"] = (
        "PASS"
        if evidence.get("security_recoverable", {}).get("host_verified")
        and evidence.get("security_recoverable", {}).get("hardware_verified")
        else ("PENDING_HARDWARE" if evidence.get("security_recoverable", {}).get("host_verified") else "FAIL")
    )
    repro = evidence.get("reproducibility", {})
    results["reproducibility"] = (
        "PASS"
        if repro.get("scripts_kept") and repro.get("configs_kept") and repro.get("host_suite_passed")
        else "FAIL"
    )

    overall = (
        "FAIL"
        if "FAIL" in results.values()
        else ("PASS" if all(v == "PASS" for v in results.values()) else "PENDING_HARDWARE")
    )
    return {"overall": overall, "criteria": results}
