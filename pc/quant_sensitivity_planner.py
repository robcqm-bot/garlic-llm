#!/usr/bin/env python3
"""Sensitivity-guided mixed-precision q4s/q3s & KV memory matrix planner (Phase 3, PR-26).

All figures are CALCULATED estimates anchored to the observed PS4 1.49 Base/Slim 9B direct-memory
boot layout (4512 MiB limit). Actual q3s vs q4s throughput on PS4 GCN remains Calculado/Pending
until benchmarked on console hardware.
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
from typing import Any

MIB = 1024 * 1024


def compute_matrix(
    model: str = "9b",
    *,
    full_mask: int = 0x88888888,
    kv_tokens: int = 16384,
    with_t3: bool = True,
    with_mtp: bool = True,
    lora_mib: int = 16,
    console: str = "base_slim",
) -> dict[str, Any]:
    if model == "9b":
        hidden, inter, base_mib, kv16k_mib, mtp_mib = 4096, 12288, 3880, 239, 234
    elif model == "4b":
        hidden, inter, base_mib, kv16k_mib, mtp_mib = 2560, 9216, 2259, 160, 0
        with_mtp = False
    else:
        raise ValueError(f"unsupported model: {model}")

    limit_mib = 5120 if console == "pro" else 4512
    kv_mib = (kv16k_mib * kv_tokens) / 16384.0
    t3_mib = 320.0 if with_t3 else 0.0
    mtp_net = max(0.0, mtp_mib - (179.0 if (with_t3 and kv_tokens >= 16384) else 0.0)) if with_mtp else 0.0
    per_layer_saved_mib = ((3 * inter * hidden) / 8) / MIB
    delta_layers = [i for i in range(32) if not ((full_mask >> i) & 1)]

    scenarios = []
    for k_q3 in (0, 4, 8, 12, 16, 24):
        if k_q3 > len(delta_layers):
            continue
        saved_mib = k_q3 * per_layer_saved_mib
        used_mib = base_mib + kv_mib + t3_mib + mtp_net + lora_mib - saved_mib
        headroom_mib = limit_mib - used_mib
        scenarios.append(
            {
                "q3s_deltanet_layers": k_q3,
                "q4s_layers": 32 - k_q3,
                "saved_mib": round(saved_mib, 2),
                "direct_used_mib": round(used_mib, 2),
                "headroom_mib": round(headroom_mib, 2),
                "fits_2mib_reserve": headroom_mib >= 2.0,
                "max_lora_arena_with_2mib_reserve_mib": max(0, int(lora_mib + headroom_mib - 2.0)),
                "status": "Calculated_Hardware_Perf_Pending" if k_q3 > 0 else "Measured_Baseline_149_Config",
            }
        )
    return {
        "schema_version": 1,
        "kind": "adaptive_quant_budget_matrix",
        "evidence_status": "Calculado",
        "console": console,
        "direct_limit_mib": limit_mib,
        "model": model,
        "per_layer_wgu_wdown_q3s_savings_mib": round(per_layer_saved_mib, 2),
        "scenarios": scenarios,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--model", choices=("9b", "4b"), default="9b")
    ap.add_argument("--lora-mib", type=int, default=64)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args(argv)
    mat = compute_matrix(args.model, lora_mib=args.lora_mib)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.out.parent / f".{args.out.name}.{os.getpid()}.tmp"
    tmp.write_text(json.dumps(mat, indent=2) + "\n", encoding="utf-8", newline="\n")
    os.replace(tmp, args.out)
    print(json.dumps({"ok": True, "scenarios": len(mat["scenarios"]), "out": str(args.out)}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
