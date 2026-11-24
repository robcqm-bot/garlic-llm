"""Bounded, read-only q4s->q3 re-quantization measurements on local MLP tiles.

The reference is the already quantized q4s binary, never the original BF16 model.
This measures incremental distortion, not end-to-end quality or GCN speed.
"""
from __future__ import annotations
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import sys

import numpy as np
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from pc import q3, quant_error_eval as metrics, quant_sensitivity_planner as planner


def decode_q4s(words: bytes, scales: bytes, rows: int, cols: int) -> np.ndarray:
    if type(rows) is not int or type(cols) is not int or rows <= 0 or rows % 128 or cols <= 0 or cols % 32:
        raise ValueError("q4s requires complete 128-row / 32-column tiles")
    if len(words) != rows * cols // 2 or len(scales) != rows * cols // 16:
        raise ValueError("q4s byte length mismatch")
    tiles, blocks = rows // 128, cols // 32
    ws = np.frombuffer(words, "<u4").reshape(tiles, blocks, 2, 64, 4)
    ws = ws.transpose(0, 3, 1, 2, 4).reshape(tiles, 64, blocks, 8)
    q = np.empty((tiles, 2, 64, blocks, 8, 4), np.float32)
    for half in range(2):
        for nibble in range(4):
            q[:, half, :, :, :, nibble] = ((ws >> (16 * half + 4 * nibble)) & 15).astype(np.float32) - 8
    ds = np.frombuffer(scales, "<u4").reshape(tiles, blocks, 64).transpose(0, 2, 1)
    d = np.stack([(ds & 65535).astype("<u2"), (ds >> 16).astype("<u2")], axis=1).view("<f2")
    if not np.isfinite(d).all():
        raise ValueError("non-finite source scales")
    return (q.reshape(rows, cols) * d.reshape(rows, blocks).astype(np.float32).repeat(32, axis=1))


def read_tile(stream, matrix: dict, tile: int) -> tuple[np.ndarray, str]:
    rows, cols = matrix["rows"], matrix["cols"]
    if matrix["format"] != 6 or type(tile) is not int or not 0 <= tile < rows // 128:
        raise ValueError("expected an in-range q4s tile")
    if cols > 16384:
        raise ValueError("sample column budget exceeded")
    stream.seek(matrix["offset"] + tile * 64 * cols)
    words = stream.read(64 * cols)
    stream.seek(matrix["offset"] + matrix["scales_offset"] + tile * 8 * cols)
    scales = stream.read(8 * cols)
    return decode_q4s(words, scales, 128, cols), hashlib.sha256(words + scales).hexdigest()


def evaluate(index: Path, weights: Path, *, layers: list[int], tiles_per_matrix=3, seed=17, n_vecs=4) -> dict:
    if not layers or len(set(layers)) != len(layers) or len(layers) > 8 or any(type(i) is not int or not 0 <= i < 32 for i in layers):
        raise ValueError("choose 1..8 distinct layers in 0..31")
    if type(tiles_per_matrix) is not int or not 1 <= tiles_per_matrix <= 8 or type(n_vecs) is not int or not 1 <= n_vecs <= 16:
        raise ValueError("tile/vector budget exceeded")
    geometry = planner.mlp_geometry(index, "9b")
    selected = [entry for entry in geometry["layers"] if entry["layer"] in layers]
    samples = []
    with weights.open("rb") as stream:
        import os
        start = os.fstat(stream.fileno())
        if start.st_size < geometry["gpu_weights_bytes"]:
            raise ValueError("weights truncated before GPU region")
        for entry in selected:
            for name, matrix in entry["matrices"].items():
                if matrix["format"] in (5, 8):
                    continue  # already q3: never count it again as potential savings
                if matrix["format"] != 6:
                    raise ValueError("this sampler supports q4s source only")
                count = matrix["rows"] // 128
                tile_ids = sorted(set(np.linspace(0, count-1, min(count, tiles_per_matrix), dtype=int).tolist()))
                rng = np.random.default_rng(seed + 100 * entry["layer"] + (1 if name == "wdown" else 0))
                x = rng.standard_normal((matrix["cols"], n_vecs))
                x /= np.linalg.norm(x, axis=0, keepdims=True)
                for tile in tile_ids:
                    w, digest = read_tile(stream, matrix, tile)
                    q, d = q3.quantize_q3(w)
                    w3 = q3.dequantize_q3(q, d)
                    packed, scale_bytes = q3.interleave_q3(q, d)
                    score = metrics._score_reconstruction(w, w3, x, len(packed)+len(scale_bytes), 3.5)
                    samples.append({"layer": entry["layer"], "full_attention": entry["full_attention"],
                                    "matrix": name, "row_start": tile*128, "rows": 128,
                                    "cols": matrix["cols"], "source_tile_sha256": digest,
                                    "incremental_q3_error": score})
        end = os.fstat(stream.fileno())
        if (start.st_size, start.st_mtime_ns) != (end.st_size, end.st_mtime_ns):
            raise ValueError("weights changed during sampling")
    if not samples:
        raise ValueError("no remaining q4s MLP matrices in selected layers")
    return {"schema_version": 1, "kind": "q4s_to_q3_incremental_local_samples",
            "evidence_status": "Medido_Host_Pesos_Cuantizados_Locales",
            "reference": "existing q4s dequantization; original BF16 not available",
            "model_index_sha256": geometry["index_sha256"], "model_bytes": start.st_size,
            "model_integrity_scope": "sample byte hashes + file size/mtime, not a full-file hash",
            "end_to_end_quality_status": "PENDING_HARDWARE", "gcn_performance_status": "PENDING_HARDWARE",
            "seed": seed, "probe_vectors": n_vecs, "tiles_per_matrix": tiles_per_matrix,
            "sampling_note": "deterministic row tiles, not a representative corpus guarantee",
            "working_memory_note": "one 128-row tile at a time; columns <=16384, vectors <=16",
            "samples": samples, "utc": datetime.datetime.now(datetime.timezone.utc).isoformat()}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--index", type=Path, default=ROOT / "chat/assets_9b/model.idx")
    ap.add_argument("--weights", type=Path, default=ROOT / "models/qwen3.5-9b-q4s.bin")
    ap.add_argument("--layers", default="0,12,30,3,31")
    ap.add_argument("--tiles", type=int, default=3)
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args(argv)
    receipt = evaluate(args.index, args.weights, layers=[int(s) for s in args.layers.split(",")],
                       tiles_per_matrix=args.tiles, seed=args.seed)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(receipt, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    print(json.dumps({"samples": len(receipt["samples"]), "out": str(args.out)}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
