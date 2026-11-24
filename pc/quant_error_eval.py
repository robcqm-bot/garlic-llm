#!/usr/bin/env python3
"""Offline Phase 3 mixed-precision q4 / q4_mse / q3i distortion & memory evaluator (PR-34).

Evaluates Garlic's exact host quantizers (pc/q4.py and pc/q3.py) across deterministic
synthetic transformer weight matrices (DeltaNet MLP gaussian, heavy-tail outlier layer,
and full-attention projection) alongside PS4 9B VRAM savings from pc/quant_sensitivity_planner.py.
GCN kernel throughput impact for q3s remains PENDING_HARDWARE until measured on PS4.
"""

from __future__ import annotations

import argparse
import datetime
import json
import sys
from pathlib import Path
from typing import Any

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import pc.ps4_gpu_profiler as prof  # noqa: E402
import pc.q3 as q3  # noqa: E402
import pc.q4 as q4  # noqa: E402
import pc.quant_sensitivity_planner as planner  # noqa: E402


def _make_distributions(rows: int, cols: int, seed: int) -> dict[str, np.ndarray]:
    if rows % 64 != 0 or cols % 32 != 0:
        raise ValueError("rows must be divisible by 64 and cols by 32")
    rng = np.random.default_rng(seed)
    gaussian_deltanet = (rng.standard_normal((rows, cols)) * 0.025).astype(np.float32)

    base_heavy = (rng.standard_normal((rows, cols)) * 0.02).astype(np.float32)
    # Inject sparse channel/block outliers simulating high-sensitivity early/late layers.
    outlier_cols = rng.choice(cols, size=max(1, cols // 32), replace=False)
    base_heavy[:, outlier_cols] *= 8.5
    heavy_tail_outliers = base_heavy

    # Moderate student-t tail (df=5) typical of full-attention QKV/O projections.
    full_attn_proj = (rng.standard_t(5.0, size=(rows, cols)) * 0.018).astype(np.float32)
    return {
        "gaussian_deltanet_mlp": gaussian_deltanet,
        "heavy_tail_outliers": heavy_tail_outliers,
        "full_attn_proj": full_attn_proj,
    }


def _score_reconstruction(
    w: np.ndarray,
    w_hat: np.ndarray,
    x_probe: np.ndarray,
    total_bytes: int,
    bits_per_weight: float,
) -> dict[str, Any]:
    diff = w.astype(np.float64) - w_hat.astype(np.float64)
    w64 = w.astype(np.float64)
    rmse = float(np.sqrt(np.mean(diff * diff)))
    rel_l2 = float(np.linalg.norm(diff) / (np.linalg.norm(w64) + 1e-12))
    sig_pow = float(np.mean(w64 * w64))
    err_pow = float(np.mean(diff * diff))
    snr_db = float(10.0 * np.log10(sig_pow / max(err_pow, 1e-24)))
    max_abs = float(np.max(np.abs(diff)))

    y_ref = w64 @ x_probe
    y_hat = w_hat.astype(np.float64) @ x_probe
    y_diff = y_ref - y_hat
    out_rel_l2 = float(np.linalg.norm(y_diff) / (np.linalg.norm(y_ref) + 1e-12))
    denom = np.linalg.norm(y_ref, axis=0) * np.linalg.norm(y_hat, axis=0) + 1e-12
    cos_sims = np.sum(y_ref * y_hat, axis=0) / denom
    return {
        "bits_per_weight_effective": bits_per_weight,
        "interleaved_bytes": int(total_bytes),
        "weight_rmse": round(rmse, 8),
        "weight_rel_l2": round(rel_l2, 6),
        "snr_db": round(snr_db, 3),
        "max_abs_err": round(max_abs, 6),
        "matvec_out_rel_l2": round(out_rel_l2, 6),
        "matvec_cosine_min": round(float(np.min(cos_sims)), 6),
        "matvec_cosine_mean": round(float(np.mean(cos_sims)), 6),
    }


def evaluate_quantizers(*, rows: int = 256, cols: int = 512, seed: int = 17, n_vecs: int = 16) -> dict[str, Any]:
    mats = _make_distributions(rows, cols, seed)
    rng = np.random.default_rng(seed + 101)
    x_raw = rng.standard_normal((cols, n_vecs))
    x_probe = (x_raw / (np.linalg.norm(x_raw, axis=0, keepdims=True) + 1e-12)).astype(np.float64)

    distributions_out: dict[str, Any] = {}
    for name, w in mats.items():
        p4, s4 = q4.quantize_q4(w)
        n4_bytes, sc4_bytes = q4.interleave_q4(p4, s4)
        w4 = q4.dequantize_q4(p4, s4)

        pm, sm = q4.quantize_q4_mse(w)
        nm_bytes, scm_bytes = q4.interleave_q4(pm, sm)
        wm = q4.dequantize_q4(pm, sm)

        pq3, sq3 = q3.quantize_q3(w)
        n3_bytes, sc3_bytes = q3.interleave_q3(pq3, sq3)
        w3 = q3.dequantize_q3(pq3, sq3)

        q4_bytes = len(n4_bytes) + len(sc4_bytes)
        qm_bytes = len(nm_bytes) + len(scm_bytes)
        q3_bytes = len(n3_bytes) + len(sc3_bytes)

        m_q4 = _score_reconstruction(w, w4, x_probe, q4_bytes, 4.5)
        m_q4_mse = _score_reconstruction(w, wm, x_probe, qm_bytes, 4.5)
        m_q3i = _score_reconstruction(w, w3, x_probe, q3_bytes, 3.5)
        savings_pct = round((1.0 - (q3_bytes / q4_bytes)) * 100.0, 2)
        distributions_out[name] = {
            "q4": m_q4,
            "q4_mse": m_q4_mse,
            "q3i": m_q3i,
            "comparison": {
                "q3i_byte_reduction_pct": savings_pct,
                "q3i_vs_q4_mse_rel_l2_ratio": round(m_q3i["weight_rel_l2"] / max(m_q4_mse["weight_rel_l2"], 1e-12), 3),
                "q3i_vs_q4_snr_delta_db": round(m_q3i["snr_db"] - m_q4["snr_db"], 3),
                "q4_mse_vs_q4_snr_gain_db": round(m_q4_mse["snr_db"] - m_q4["snr_db"], 3),
            },
        }

    vram_matrix = planner.compute_matrix("9b", lora_mib=16, kv_tokens=16384, with_t3=True, with_mtp=True)
    return {
        "schema_version": 1,
        "kind": "phase3_q4_vs_q3i_quantization_eval",
        "evidence_status": "Medido_Host_Sintetico_Con_Calculado_VRAM_PS4",
        "gpu_gcn_throughput_status": "PENDING_HARDWARE",
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "matrix_shape": {"rows": rows, "cols": cols, "weights": rows * cols, "probe_vectors": n_vecs, "seed": seed},
        "distributions": distributions_out,
        "ps4_9b_vram_matrix_summary": {
            "planner_schema_version": vram_matrix["schema_version"],
            "index_sha256": vram_matrix["geometry"]["index_sha256"],
            "per_layer_mlp_q3_savings_mib": vram_matrix["per_layer_mlp_q3_savings_mib"],
            "scenarios": vram_matrix["scenarios"],
        },
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rows", type=int, default=256)
    ap.add_argument("--cols", type=int, default=512)
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args(argv)

    res = evaluate_quantizers(rows=args.rows, cols=args.cols, seed=args.seed)
    prof.atomic_write_json(args.out, res)
    gauss = res["distributions"]["gaussian_deltanet_mlp"]
    print(
        json.dumps(
            {
                "ok": True,
                "q4_snr_db": gauss["q4"]["snr_db"],
                "q4_mse_snr_db": gauss["q4_mse"]["snr_db"],
                "q3i_snr_db": gauss["q3i"]["snr_db"],
                "byte_reduction_pct": gauss["comparison"]["q3i_byte_reduction_pct"],
                "out": str(args.out),
            }
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
