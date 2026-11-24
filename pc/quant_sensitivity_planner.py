#!/usr/bin/env python3
"""Index-aware mixed-precision MLP & KV memory scenario planner (Phase 3).

All figures are CALCULATED estimates anchored to the observed PS4 1.49 Base/Slim 9B direct-memory
boot layout (4512 MiB limit). Actual q3s vs q4s throughput on PS4 GCN remains Calculado/Pending
until benchmarked on console hardware.
"""

from __future__ import annotations

import argparse
import json
import os
import hashlib
import struct
from pathlib import Path
from typing import Any

MIB = 1024 * 1024
ROOT = Path(__file__).resolve().parent.parent


def mlp_geometry(index_path: Path, model: str) -> dict[str, Any]:
    """Read actual packed MLP sizes; the model's filename does not identify its formats."""
    with index_path.open("rb") as stream:
        raw = stream.read((1 << 20) + 1)
    if len(raw) < 224 or len(raw) > 1 << 20 or raw[:4] != b"PMQ5":
        raise ValueError("expected a bounded complete PMQ5 index")
    layers, hidden, inter = struct.unpack_from("<3I", raw, 4)
    gpu_size, count = struct.unpack_from("<QI", raw, 180)
    mask, _, flags = struct.unpack_from("<3I", raw, 212)
    expected = {"9b": (4096, 12288), "4b": (2560, 9216)}
    if model not in expected or (hidden, inter) != expected[model] or layers != 32:
        raise ValueError("model index disagrees with calibrated geometry")
    if flags & ~7 or (flags & 4 and flags != 7) or mask >> layers or not gpu_size or len(raw) != 224 + 36 * count:
        raise ValueError("invalid index flags, bounds or record count")
    needed = 2 + sum(8 if mask >> i & 1 else 10 for i in range(layers)) + bool(flags & 1) + bool(flags & 4)
    if count != needed:
        raise ValueError("model index layer layout mismatch")
    records = [struct.unpack_from("<QQIIQI", raw, 224 + 36 * i) for i in range(count)]
    gpu_ranges = []
    for i, (offset, size, *_) in enumerate(records):
        if (i == 0 and flags & 2) or (i == count-1 and flags & 4):
            continue
        if not size or offset + size > gpu_size:
            raise ValueError("tensor range exceeds the GPU weight region")
        gpu_ranges.append((offset, offset + size))
    gpu_ranges.sort()
    if any(left[1] > right[0] for left, right in zip(gpu_ranges, gpu_ranges[1:])):
        raise ValueError("overlapping GPU tensor ranges")
    base = 2
    mlp = []
    for layer in range(layers):
        full = bool(mask >> layer & 1)
        entry = {"layer": layer, "full_attention": full, "matrices": {}, "q3_saved_bytes": 0}
        for name, rel, shape in (("wgu", 6 if full else 8, (2 * inter, hidden)),
                                 ("wdown", 7 if full else 9, (hidden, inter))):
            offset, size, rows, cols, scales, fmt = records[base + rel]
            if (rows, cols) != shape or fmt not in (3, 5, 6, 8):
                raise ValueError("unsupported MLP shape or format")
            bits = 4 if fmt in (3, 6) else 3
            tile = 128 if fmt in (6, 8) else 64
            data_bytes = rows * cols * bits // 8
            expected_size = data_bytes + rows * cols // 16
            if rows % tile or cols % 32 or scales != data_bytes or size != expected_size or offset + size > gpu_size:
                raise ValueError("invalid packed MLP lengths or GPU range")
            q3_bytes = rows * cols * 7 // 16  # 3 bits + one fp16 scale / 32 weights
            saved = size - q3_bytes
            entry["matrices"][name] = {"format": fmt, "offset": offset, "scales_offset": scales,
                                       "packed_bytes": size, "q3_target_bytes": q3_bytes,
                                       "saved_bytes": saved, "rows": rows, "cols": cols}
            entry["q3_saved_bytes"] += saved
        mlp.append(entry)
        base += 8 if full else 10
    return {"index_sha256": hashlib.sha256(raw).hexdigest(), "full_mask": mask,
            "gpu_weights_bytes": gpu_size, "layers": mlp}


def compute_matrix(
    model: str = "9b",
    *,
    full_mask: int | None = None,
    kv_tokens: int = 16384,
    with_t3: bool = True,
    with_mtp: bool = True,
    lora_mib: int = 16,
    console: str = "base_slim",
    model_index: Path | None = None,
) -> dict[str, Any]:
    if type(with_t3) is not bool or type(with_mtp) is not bool:
        raise ValueError("feature switches must be booleans")
    if model == "9b":
        hidden, inter, base_mib, kv16k_mib, mtp_mib = 4096, 12288, 3880, 239, 234
    elif model == "4b":
        hidden, inter, base_mib, kv16k_mib, mtp_mib = 2560, 9216, 2259, 160, 0
        with_mtp = False
    else:
        raise ValueError(f"unsupported model: {model}")

    if console not in ("base_slim", "pro"):
        raise ValueError("unsupported console profile")
    if type(kv_tokens) is not int or not 1 <= kv_tokens <= 65536:
        raise ValueError("kv_tokens must be an integer in 1..65536")
    if type(lora_mib) is not int or not 0 <= lora_mib <= 4096:
        raise ValueError("lora_mib must be an integer in 0..4096")
    geometry = mlp_geometry(model_index or ROOT / "chat" / f"assets_{model}" / "model.idx", model)
    calibrated_weight_bytes = 4068630528 if model == "9b" else 2369046528
    base_mib += (geometry["gpu_weights_bytes"] - calibrated_weight_bytes) / MIB
    if full_mask is not None and (type(full_mask) is not int or full_mask != geometry["full_mask"]):
        raise ValueError("full_mask differs from the actual model index")
    full_mask = geometry["full_mask"]
    limit_mib = 5120 if console == "pro" else 4512
    kv_mib = (kv16k_mib * kv_tokens) / 16384.0
    t3_mib = 320.0 if with_t3 else 0.0
    mtp_net = max(0.0, mtp_mib - (179.0 if (with_t3 and kv_tokens >= 16384) else 0.0)) if with_mtp else 0.0
    delta = [layer for layer in geometry["layers"] if not layer["full_attention"]]
    delta_layers = [layer["layer"] for layer in delta]
    per_layer_savings = {layer["q3_saved_bytes"] for layer in delta}
    per_layer_saved_mib = next(iter(per_layer_savings)) / MIB if len(per_layer_savings) == 1 else None

    scenarios = []
    for k_q3 in (0, 4, 8, 12, 16, 24):
        if k_q3 > len(delta_layers):
            continue
        selected = delta[:k_q3]
        saved_bytes = sum(layer["q3_saved_bytes"] for layer in selected)
        saved_mib = saved_bytes / MIB
        used_mib = base_mib + kv_mib + t3_mib + mtp_net + lora_mib - saved_mib
        headroom_mib = limit_mib - used_mib
        scenarios.append(
            {
                "q3_mlp_deltanet_layers": k_q3,
                "selected_layers": [layer["layer"] for layer in selected],
                "saved_bytes": saved_bytes,
                "saved_mib": round(saved_mib, 2),
                "direct_used_mib": round(used_mib, 2),
                "headroom_mib": round(headroom_mib, 2),
                "fits_2mib_reserve": headroom_mib >= 2.0,
                "max_lora_arena_with_2mib_reserve_mib": max(0, int(lora_mib + headroom_mib - 2.0)),
                "status": "Calculated_Hardware_Perf_Pending",
            }
        )
    return {
        "schema_version": 2,
        "kind": "adaptive_quant_budget_matrix",
        "evidence_status": "Calculado",
        "console": console,
        "direct_limit_mib": limit_mib,
        "model": model,
        "per_layer_mlp_q3_savings_mib": round(per_layer_saved_mib, 4) if per_layer_saved_mib is not None else None,
        "geometry": geometry,
        "baseline_note": "rounded memory model anchored to 9B PS4 measurements; other configurations remain calculated",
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
