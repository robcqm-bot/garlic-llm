#!/usr/bin/env python3
"""Pre-download PEFT/LoRA geometry & arena compatibility scanner (Adaptive Runtime Phase 1).

Derives authoritative Qwen3.5-9B (16 MiB arena) and Qwen3.5-4B (64 MiB arena) fingerprints
from chat/assets_{9b,4b}/model.idx, computes exact Garlic v2 .lora.bin byte footprints using
the same rules as pc/import_lora.py before downloading weights, and optionally scans HF Hub
adapter_config.json metadata read-only.
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import re
import struct
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT / "pc") not in sys.path:
    sys.path.insert(0, str(ROOT / "pc"))

import import_lora as il  # noqa: E402

ARENA_9B_BYTES = 16 << 20
ARENA_4B_BYTES = 64 << 20


def fingerprint_from_index(
    idx_path: Path,
    *,
    base: str,
    arena_budget_bytes: int,
    variant: str,
) -> dict[str, Any]:
    raw = idx_path.read_bytes()
    if len(raw) < 224 or raw[:4] != b"PMQ5":
        raise ValueError(f"{idx_path}: not a PMQ5 model index")
    header = struct.unpack_from("<10I", raw, 4)
    layers, hidden, inter, heads, kv_heads, head_dim, vocab = header[:7]
    _nkh, _nvh, _dk, _dv, rope_dim, full_mask, _, _flags = struct.unpack_from("<8I", raw, 192)
    _gpu_size, count = struct.unpack_from("<QI", raw, 180)
    recs = [struct.unpack_from("<QQIIQI", raw, 224 + 36 * i) for i in range(count)]
    base_off = 2
    qkv = None
    delta_in = None
    for layer in range(layers):
        full = bool(full_mask >> layer & 1)
        if full and qkv is None:
            qkv = recs[base_off + 4][2]
        if not full and delta_in is None:
            delta_in = recs[base_off + 2][2]
        base_off += 8 if full else 10
    if qkv is None or delta_in is None:
        raise ValueError(f"{idx_path}: missing full or delta layer geometry")
    return {
        "variant": variant,
        "arch": "PMQ5",
        "base": base,
        "layers": layers,
        "hidden": hidden,
        "inter": inter,
        "heads": heads,
        "kv_heads": kv_heads,
        "head_dim": head_dim,
        "vocab": vocab,
        "source_vocab": recs[0][2],
        "rope_dim": rope_dim,
        "full_mask": full_mask,
        "qkv": qkv,
        "delta_in": delta_in,
        "linear_num_key_heads": _nkh,
        "linear_num_value_heads": _nvh,
        "linear_key_head_dim": _dk,
        "linear_value_head_dim": _dv,
        "arena_budget_bytes": int(arena_budget_bytes),
    }


def load_profiles(root: Path = ROOT) -> dict[str, dict[str, Any]]:
    return {
        "9b": fingerprint_from_index(
            root / "chat" / "assets_9b" / "model.idx",
            base="Qwen/Qwen3.5-9B",
            arena_budget_bytes=ARENA_9B_BYTES,
            variant="9b",
        ),
        "4b": fingerprint_from_index(
            root / "chat" / "assets_4b" / "model.idx",
            base="Qwen/Qwen3.5-4B",
            arena_budget_bytes=ARENA_4B_BYTES,
            variant="4b",
        ),
    }


def _map_targets_safe(
    target_modules: Any, fingerprint: dict[str, Any]
) -> tuple[list[Any] | None, dict[str, list[int]] | None, list[str]]:
    try:
        bare_mods, explicit_layer_map = il.normalize_target_modules(target_modules)
    except SystemExit as exc:
        return None, None, [str(exc)]
    try:
        targets, refused = il.map_targets(bare_mods, fingerprint)
    except SystemExit as exc:
        return [], explicit_layer_map, [str(exc)]
    return targets, explicit_layer_map, refused


def evaluate_config(
    config: dict[str, Any],
    fingerprint: dict[str, Any],
    *,
    strict_base: bool = True,
) -> dict[str, Any]:
    """Evaluate a PEFT adapter_config dict against a pinned Garlic fingerprint without weight download."""
    arena_budget = int(fingerprint["arena_budget_bytes"])
    if not isinstance(config, dict):
        return {"verdict": "UNCOMPUTABLE", "reasons": ["adapter_config must be a JSON object"], "estimated_bin_bytes": None}

    reasons: list[str] = []
    declared_base = config.get("base_model_name_or_path")
    if strict_base and declared_base != fingerprint["base"]:
        reasons.append(f"base mismatch: declared={declared_base!r}, expected={fingerprint['base']!r}")
        base_mismatch = True
    else:
        base_mismatch = False

    rank = config.get("r", 8)
    rank_bad = type(rank) is not int or not 1 <= rank <= il.LORA_MAX_RANK
    if rank_bad:
        reasons.append(f"rank {rank!r} outside 1..{il.LORA_MAX_RANK}")

    targets, explicit_layer_map, refused = _map_targets_safe(config.get("target_modules"), fingerprint)
    if refused:
        reasons.extend(refused)

    # Lower bound / exact plan byte estimate for mappable portion.
    estimated: int | None = None
    fused_overflow = False
    invalid_layer_decl = False
    selected_layers = None
    try:
        selected_layers = il.peft_selected_layers(config,fingerprint)
    except SystemExit as exc:
        invalid_layer_decl = True
        reasons.append(str(exc))
    target_breakdown: list[dict[str, Any]] = []
    if targets:
        kinds = il.layer_kinds(fingerprint)
        est = 16
        r_calc = rank if not rank_bad else 8
        for matrix, _row0, rows, members in targets:
            fused_rank = r_calc * len(members)
            d_in = il.matrix_cols(fingerprint, matrix)
            valid_layers = set(kinds[il.MATRIX_KIND.get(matrix, "all")])
            if explicit_layer_map is not None:
                declared = sorted(set().union(*(explicit_layer_map.get(m[0], ()) for m in members)))
                bad_layers = [l for l in declared if l not in valid_layers]
                if bad_layers:
                    invalid_layer_decl = True
                    reasons.append(f"{matrix}: invalid/wrong-kind layers {bad_layers[:4]}")
                active = set(declared)
            else:
                active = valid_layers
            if selected_layers is not None:
                active = active & selected_layers
            count = len(active)
            # PEFT does not create a matrix family absent from selected layers.
            if not count:
                continue
            if fused_rank > il.LORA_MAX_RANK:
                fused_overflow = True
                reasons.append(f"{matrix}: fused rank {fused_rank} exceeds {il.LORA_MAX_RANK}")
            m_bytes = 40 + count * (4 + 2 * fused_rank * (d_in + rows))
            est += m_bytes
            target_breakdown.append(
                {
                    "module": matrix,
                    "members": [m[0] for m in members],
                    "rank": fused_rank,
                    "blocks": count,
                    "d_out": rows,
                    "d_in": d_in,
                    "bytes": m_bytes,
                }
            )
        estimated = est if target_breakdown and not invalid_layer_decl else None

    aligned_arena = ((estimated + 255) // 256) * 256 if estimated is not None else None
    if estimated is not None and not refused and not invalid_layer_decl:
        if estimated > il.LORA_MAX_BIN:
            reasons.append(f"estimated {estimated} B exceeds LORA_MAX_BIN ({il.LORA_MAX_BIN} B)")
        elif aligned_arena is not None and aligned_arena > arena_budget:
            reasons.append(f"aligned {aligned_arena} B exceeds active arena ({arena_budget} B)")

    if base_mismatch:
        verdict = "REFUSED_BASE"
    elif targets is None:
        verdict = "UNCOMPUTABLE"
    elif refused or invalid_layer_decl:
        verdict = "REFUSED_TARGETS"
    elif rank_bad or fused_overflow:
        verdict = "REFUSED_RANK"
    elif estimated is None:
        verdict = "UNCOMPUTABLE"
    elif estimated > il.LORA_MAX_BIN:
        verdict = "OVER_IMPORT_CAP"
    elif aligned_arena is not None and aligned_arena > arena_budget:
        verdict = "OVER_ARENA_IMPORTABLE"
    else:
        verdict = "COMPATIBLE_ARENA"

    max_concurrent = (arena_budget // aligned_arena) if (aligned_arena and aligned_arena <= arena_budget) else 0
    return {
        "verdict": verdict,
        "variant": fingerprint.get("variant"),
        "expected_base": fingerprint["base"],
        "declared_base": declared_base,
        "r": rank,
        "arena_budget_bytes": arena_budget,
        "import_cap_bytes": il.LORA_MAX_BIN,
        "estimated_bin_bytes": estimated,
        "estimated_aligned_arena_bytes": aligned_arena,
        "max_concurrent_in_arena": int(max_concurrent),
        "partial_lower_bound_only": bool(refused),
        "targets": target_breakdown,
        "reasons": reasons,
    }


def generate_recipes(profiles: dict[str, dict[str, Any]]) -> dict[str, list[dict[str, Any]]]:
    """Generate exact sizing tables for feasible target_modules + rank combinations per model."""
    target_sets = [
        ("attn_full_only", ["q_proj", "k_proj", "v_proj", "o_proj"]),
        ("attn_full_plus_wout", ["q_proj", "k_proj", "v_proj", "o_proj", "out_proj"]),
        ("attn_plus_wdown", ["q_proj", "k_proj", "v_proj", "o_proj", "down_proj"]),
        ("attn_plus_mlp_all_layers", ["q_proj", "k_proj", "v_proj", "o_proj", "gate_proj", "up_proj", "down_proj"]),
        ("all_supported_linear", ["q_proj", "k_proj", "v_proj", "o_proj", "out_proj", "in_proj_qkvz", "in_proj_ba", "gate_proj", "up_proj", "down_proj"]),
    ]
    out: dict[str, list[dict[str, Any]]] = {}
    for vname, fp in profiles.items():
        rows = []
        for label, mods in target_sets:
            for r in (4, 8, 12, 16):
                ev = evaluate_config(
                    {"base_model_name_or_path": fp["base"], "r": r, "target_modules": mods},
                    fp,
                )
                rows.append(
                    {
                        "recipe": label,
                        "r": r,
                        "target_modules": mods,
                        "verdict": ev["verdict"],
                        "estimated_bin_bytes": ev["estimated_bin_bytes"],
                        "mib": round(ev["estimated_bin_bytes"] / (1024 * 1024), 3) if ev["estimated_bin_bytes"] else None,
                        "max_concurrent_in_arena": ev["max_concurrent_in_arena"],
                    }
                )
        out[vname] = rows
    return out


def _http_get_json(url: str, timeout: float = 15.0) -> Any:
    req = urllib.request.Request(url, headers={"User-Agent": "garlic-llm-lora-census/1.0"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def scan_huggingface(
    profile: dict[str, Any],
    *,
    limit: int = 30,
    timeout: float = 15.0,
) -> dict[str, Any]:
    """Read-only HF Hub PEFT metadata + adapter_config.json scan (zero weight downloads)."""
    base = profile["base"]
    filter_val = urllib.parse.quote(f"base_model:{base},peft", safe="")
    search_url = (
        f"https://huggingface.co/api/models?filter={filter_val}"
        f"&sort=downloads&direction=-1&limit={int(limit)}&full=true"
    )
    items = _http_get_json(search_url, timeout=timeout)
    results = []
    counts: dict[str, int] = {}
    for item in items:
        repo_id = item.get("id")
        if not isinstance(repo_id, str) or not repo_id:
            continue
        rev = item.get("sha") or "main"
        license_tags = [t for t in item.get("tags", []) if isinstance(t, str) and t.startswith("license:")]
        cfg_url = f"https://huggingface.co/{repo_id}/resolve/{rev}/adapter_config.json"
        row: dict[str, Any] = {
            "repo": repo_id,
            "sha": rev,
            "downloads": item.get("downloads"),
            "likes": item.get("likes"),
            "licenses": license_tags,
            "config_url": cfg_url,
        }
        try:
            cfg = _http_get_json(cfg_url, timeout=timeout)
            ev = evaluate_config(cfg, profile, strict_base=True)
            row["evaluation"] = ev
            verdict = ev["verdict"]
        except urllib.error.HTTPError as exc:
            verdict = f"HTTP_{exc.code}"
            row["evaluation"] = {"verdict": verdict, "reasons": [f"HTTP {exc.code} fetching adapter_config.json"]}
        except Exception as exc:
            verdict = "FETCH_ERROR"
            row["evaluation"] = {"verdict": verdict, "reasons": [type(exc).__name__]}
        counts[verdict] = counts.get(verdict, 0) + 1
        results.append(row)

    return {
        "variant": profile["variant"],
        "base": base,
        "arena_budget_bytes": profile["arena_budget_bytes"],
        "repos_listed": len(items),
        "repos_scanned": len(results),
        "verdict_counts": counts,
        "results": results,
    }


def main(argv: list[str] | None = None) -> int:
    raw_argv = list(sys.argv[1:] if argv is None else argv)
    if "--scan-hf" in raw_argv:
        raw_argv = ["hf-scan"] + [a for a in raw_argv if a != "--scan-hf"]
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_rec = sub.add_parser("recipes", help="print exact byte tables for valid recipes")
    p_rec.add_argument("--out", type=Path, default=None)

    p_chk = sub.add_parser("check-config", help="evaluate one local adapter_config.json")
    p_chk.add_argument("--config", type=Path, required=True)
    p_chk.add_argument("--variant", choices=("9b", "4b"), default="9b")
    p_chk.add_argument("--no-strict-base", action="store_true")

    p_hf = sub.add_parser("hf-scan", help="read-only HuggingFace metadata + config scan")
    p_hf.add_argument("--variants", default="9b,4b")
    p_hf.add_argument("--limit", type=int, default=30)
    p_hf.add_argument("--out", type=Path, required=True)
    p_hf.add_argument("--sanitized-out", type=Path, default=None)

    args = ap.parse_args(raw_argv)
    profiles = load_profiles()

    if args.cmd == "recipes":
        payload = {"profiles": profiles, "recipes": generate_recipes(profiles)}
        text = json.dumps(payload, indent=2) + "\n"
        if args.out is not None:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(text, encoding="utf-8", newline="\n")
        else:
            print(text)
        return 0

    if args.cmd == "check-config":
        cfg = json.loads(args.config.read_text(encoding="utf-8"))
        ev = evaluate_config(cfg, profiles[args.variant], strict_base=not args.no_strict_base)
        print(json.dumps(ev, indent=2))
        return 0 if ev["verdict"] == "COMPATIBLE_ARENA" else 1

    if args.cmd == "hf-scan":
        variants = [v.strip() for v in args.variants.split(",") if v.strip()]
        scans = {}
        for v in variants:
            if v not in profiles:
                raise SystemExit(f"unknown variant: {v}")
            scans[v] = scan_huggingface(profiles[v], limit=args.limit)
        report = {
            "schema_version": 1,
            "kind": "lora_peft_census_9b_4b",
            "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "profiles": profiles,
            "recipes": generate_recipes(profiles),
            "scans": scans,
        }
        args.out.parent.mkdir(parents=True, exist_ok=True)
        tmp = args.out.parent / f".{args.out.name}.{os.getpid()}.tmp"
        tmp.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
        os.replace(tmp, args.out)
        if args.sanitized_out is not None:
            args.sanitized_out.parent.mkdir(parents=True, exist_ok=True)
            tmp2 = args.sanitized_out.parent / f".{args.sanitized_out.name}.{os.getpid()}.tmp"
            tmp2.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
            os.replace(tmp2, args.sanitized_out)
        summary = {v: {"scanned": s["repos_scanned"], "verdict_counts": s["verdict_counts"]} for v, s in scans.items()}
        print(json.dumps({"ok": True, "summary": summary, "out": str(args.out)}))
        return 0

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
