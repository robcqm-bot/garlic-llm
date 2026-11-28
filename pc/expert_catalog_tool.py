#!/usr/bin/env python3
"""Offline Expert Library catalog builder & validator (Phase 4, PR-25)."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
from pathlib import Path
from typing import Any

LORA_MAX_BIN = 64 << 20


def build_catalog(
    manifests: list[Path],
    *,
    expected_fingerprint: dict[str, Any] | None = None,
    arena_budget_bytes: int = 16 << 20,
    eval_receipts: dict[str, dict[str, Any]] | None = None,
) -> dict[str, Any]:
    eval_receipts = eval_receipts or {}
    experts = []
    rejected = []
    seen_names: set[str] = set()
    for path in manifests:
        m = json.loads(path.read_text(encoding="utf-8"))
        name = m.get("name", "")
        sha = m.get("sha256", "")
        sz = m.get("size_bytes", 0)
        fp = m.get("fingerprint", {})
        if not name or name in seen_names:
            rejected.append({"path": str(path), "reason": "missing_or_duplicate_name"})
            continue
        if not re.fullmatch(r"[0-9a-f]{64}", str(sha)):
            rejected.append({"path": str(path), "name": name, "reason": "invalid_sha256"})
            continue
        if not isinstance(sz, int) or sz <= 0 or sz > LORA_MAX_BIN:
            rejected.append({"path": str(path), "name": name, "reason": "size_out_of_range"})
            continue
        if expected_fingerprint is not None:
            keys = ("arch", "layers", "hidden", "inter", "heads", "kv_heads", "head_dim", "vocab", "rope_dim")
            if any(fp.get(k) != expected_fingerprint.get(k) for k in keys):
                rejected.append({"path": str(path), "name": name, "reason": "fingerprint_mismatch"})
                continue
        seen_names.add(name)
        aligned = ((sz + 255) // 256) * 256
        ev = eval_receipts.get(name, {})
        delta_acc = ev.get("accuracy_delta", 0.0)
        experts.append(
            {
                "name": name,
                "base": m.get("base"),
                "fingerprint": fp,
                "targets": m.get("targets", []),
                "size_bytes": sz,
                "arena_bytes": aligned,
                "fits_active_arena": aligned <= arena_budget_bytes,
                "sha256": sha,
                "quality_delta_bps": int(round(float(delta_acc) * 10000.0)),
                "hw_validated": bool(ev.get("hw_validated", False)),
            }
        )
    experts.sort(key=lambda e: (-int(e["hw_validated"]), -e["quality_delta_bps"], e["arena_bytes"], e["name"]))
    return {
        "schema_version": 1,
        "kind": "garlic_expert_catalog",
        "arena_budget_bytes": arena_budget_bytes,
        "catalog_sha256": hashlib.sha256(json.dumps(experts, sort_keys=True).encode("utf-8")).hexdigest(),
        "experts": experts,
        "rejected": rejected,
    }


def load_eval_receipt(spec: str) -> tuple[str, dict[str, Any]]:
    if "=" not in spec:
        raise ValueError(f"--eval-receipt must be NAME=PATH, got {spec!r}")
    name, raw_path = spec.split("=", 1)
    name = name.strip()
    if not name:
        raise ValueError("empty adapter name in --eval-receipt")
    doc = json.loads(Path(raw_path.strip()).read_text(encoding="utf-8"))
    summary = doc.get("summary", {}) if isinstance(doc.get("summary"), dict) else {}
    post = doc.get("postflight", {}) if isinstance(doc.get("postflight"), dict) else {}
    hw_ok = (
        summary.get("post_deactivate_used") == 0
        and isinstance(post.get("health"), dict)
        and post["health"].get("status") == "ok"
    )
    return name, {
        "hw_validated": bool(hw_ok),
        "accuracy_delta": float(summary.get("accuracy_delta", 0.0) or 0.0),
        "completion_tokens_delta_pct": summary.get("completion_tokens_delta_pct"),
        "median_tok_s": summary.get("adapter_median_tok_s"),
    }


def sanitize_catalog(cat: dict[str, Any]) -> dict[str, Any]:
    out = json.loads(json.dumps(cat))
    for item in out.get("rejected", []):
        if "path" in item:
            item["path"] = Path(str(item["path"])).name
    return out


def _atomic_write_json(path: Path, payload: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.parent / f".{path.name}.{os.getpid()}.tmp"
    tmp.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8", newline="\n")
    os.replace(tmp, path)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--manifest", action="append", type=Path, required=True)
    ap.add_argument("--eval-receipt", action="append", default=[], help="NAME=PATH evaluation JSON receipt")
    ap.add_argument("--fingerprint", type=Path, default=None, help="Optional expected fingerprint JSON")
    ap.add_argument("--arena-mib", type=int, default=16)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--sanitized-out", type=Path, default=None)
    args = ap.parse_args(argv)
    eval_receipts = dict(load_eval_receipt(spec) for spec in args.eval_receipt)
    expected_fp = json.loads(args.fingerprint.read_text(encoding="utf-8")) if args.fingerprint else None
    cat = build_catalog(
        args.manifest,
        expected_fingerprint=expected_fp,
        arena_budget_bytes=args.arena_mib << 20,
        eval_receipts=eval_receipts,
    )
    _atomic_write_json(args.out, cat)
    if args.sanitized_out is not None:
        _atomic_write_json(args.sanitized_out, sanitize_catalog(cat))
    print(json.dumps({"ok": True, "accepted": len(cat["experts"]), "rejected": len(cat["rejected"])}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
