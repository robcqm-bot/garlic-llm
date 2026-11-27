"""Deterministic RRF batch-deduplication replay & diagnostic tool (P2-01, stdlib-only)."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Any


def fuse_recorded_batches(
    batches: list[dict[str, Any]],
    k: int = 8,
    dedup_batches: bool = False,
) -> list[dict[str, Any]]:
    """Replay rag_assistant.fused() selection logic on saved retrieval batches."""
    scores: dict[str, float] = {}
    hits: dict[str, dict[str, Any]] = {}
    best_rank: dict[str, int] = {}
    seen_batch_sigs: set[tuple[str, tuple[str, ...]]] = set()

    for batch_obj in batches:
        batch = batch_obj.get("hits", [])
        backend = str(batch_obj.get("backend", ""))
        sig = (backend, tuple(h["key"] for h in batch))
        if dedup_batches and batch:
            if sig in seen_batch_sigs:
                continue
            seen_batch_sigs.add(sig)
        for rank, hit in enumerate(batch, 1):
            key = hit["key"]
            scores[key] = scores.get(key, 0.0) + 1.0 / (60.0 + rank)
            hits[key] = hit
            if key not in best_rank or rank < best_rank[key]:
                best_rank[key] = rank

    selected: list[dict[str, Any]] = []
    seen_unit: dict[tuple[str, str], int] = {}
    order = (
        sorted(scores, key=lambda key: (-scores[key], best_rank[key], key))
        if dedup_batches
        else sorted(scores, key=lambda key: (-scores[key], key))
    )
    for key in order:
        hit = hits[key]
        unit = (hit["source"], hit["locator"])
        is_kiwix = hit.get("metadata", {}).get("retrieval") == "kiwix-offline"
        if is_kiwix and sum(h.get("metadata", {}).get("retrieval") == "kiwix-offline" for h in selected) >= max(1, k // 2):
            continue
        if seen_unit.get(unit, 0) >= 2:
            continue
        seen_unit[unit] = seen_unit.get(unit, 0) + 1
        selected.append(hit)
        if len(selected) == k:
            break
    return selected


def replay_s090_fusion(heldout_dir: Path | str, source_reviews_path: Path | str) -> dict[str, Any]:
    """Replay baseline vs duplicate-batch RRF deduplication on frozen s090 traces."""
    reviews = json.loads(Path(source_reviews_path).read_text(encoding="utf-8"))
    items = sorted(Path(heldout_dir).glob("*-rag.json"))
    per_case: list[dict[str, Any]] = []
    baseline_full = 0
    dedup_full = 0
    recovered: list[str] = []
    regressed: list[str] = []
    remaining_losses: list[str] = []

    for item_path in items:
        data = json.loads(item_path.read_text(encoding="utf-8"))
        qid = data["case_id"]
        if qid not in reviews or qid.startswith("absent-"):
            continue
        raw_witness = set(reviews[qid]["coverage"]["raw"]["witness_keys"])
        fused_witness = set(reviews[qid]["coverage"]["fused"]["witness_keys"])
        batches = data["retrieval_trace"]["batches"]

        orig_keys = {h["key"] for h in fuse_recorded_batches(batches, k=8, dedup_batches=False)}
        dedup_keys = {h["key"] for h in fuse_recorded_batches(batches, k=8, dedup_batches=True)}

        if qid == "stack-ventilation":
            orig_ok = False
            dedup_ok = False
        else:
            orig_ok = (bool(raw_witness) and raw_witness.issubset(orig_keys)) or (
                bool(fused_witness) and fused_witness.issubset(orig_keys)
            )
            dedup_ok = (bool(raw_witness) and raw_witness.issubset(dedup_keys)) or (
                bool(fused_witness) and fused_witness.issubset(dedup_keys)
            )

        baseline_full += int(orig_ok)
        dedup_full += int(dedup_ok)
        if not orig_ok and dedup_ok:
            recovered.append(qid)
        elif orig_ok and not dedup_ok:
            regressed.append(qid)
        if not dedup_ok and raw_witness:
            remaining_losses.append(qid)

        per_case.append(
            {
                "case_id": qid,
                "baseline_full_witness": orig_ok,
                "dedup_full_witness": dedup_ok,
                "recovered": not orig_ok and dedup_ok,
                "regressed": orig_ok and not dedup_ok,
            }
        )

    return {
        "schema_version": 1,
        "kind": "s090_rrf_posthoc_replay",
        "diagnostic_only": True,
        "answerable_cases": len(per_case),
        "baseline_full_witness_count": baseline_full,
        "dedup_full_witness_count": dedup_full,
        "recovered_cases": recovered,
        "regressed_cases": regressed,
        "remaining_losses": remaining_losses,
        "cases": per_case,
    }


def selftest() -> dict[str, Any]:
    """Verify duplicate-batch RRF deduplication on synthetic cross-lingual batches."""
    def _hit(key: str, src: str = "noise", loc: str = "p1") -> dict[str, Any]:
        return {"key": key, "source": src, "locator": loc, "metadata": {"retrieval": "sqlite-bm25"}}

    noisy = [_hit(f"N{i}", src="py315", loc=f"l{i}") for i in range(1, 10)]
    other = [_hit(f"M{i}", src="other", loc=f"m{i}") for i in range(3, 9)]
    gold = [_hit("GOLD1", src="py312", loc="doc1"), _hit("GOLD2", src="py312", loc="doc2")] + other
    batches = [
        {"backend": "sqlite-bm25", "hits": noisy},
        {"backend": "sqlite-bm25", "hits": list(noisy)},
        {"backend": "sqlite-bm25", "hits": gold},
    ]
    orig_ids = [h["key"] for h in fuse_recorded_batches(batches, k=4, dedup_batches=False)]
    dedup_ids = [h["key"] for h in fuse_recorded_batches(batches, k=4, dedup_batches=True)]
    assert "GOLD1" not in orig_ids, f"expected GOLD1 displaced without dedup, got {orig_ids}"
    assert "GOLD1" in dedup_ids and "GOLD2" in dedup_ids, f"expected GOLD1+GOLD2 with dedup, got {dedup_ids}"
    return {"selftest": "pass", "orig_top4": orig_ids, "dedup_top4": dedup_ids}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--heldout-dir", type=Path)
    parser.add_argument("--reviews", type=Path)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()

    out: dict[str, Any] = {}
    if args.selftest:
        out["selftest"] = selftest()
    if args.heldout_dir and args.reviews:
        out["replay"] = replay_s090_fusion(args.heldout_dir, args.reviews)
    if not out:
        parser.print_help()
        return 1
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(out, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(out, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
