"""Deterministic RRF batch-deduplication, kerning-aware lexical IDF, & replay diagnostic tool (P2-01, stdlib-only)."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import sqlite3
from typing import Any
import unicodedata

try:
    from pc import rag_library
except ModuleNotFoundError:
    import rag_library  # type: ignore

_FUSION_STOP = frozenset(
    {
        "de", "la", "el", "en", "y", "a", "los", "del", "se", "las", "por", "un", "para", "con", "no",
        "una", "su", "al", "lo", "como", "mas", "pero", "sus", "le", "ya", "o", "este", "si", "porque",
        "esta", "entre", "cuando", "muy", "sin", "sobre", "tambien", "me", "hasta", "hay", "donde",
        "quien", "desde", "todo", "nos", "durante", "todos", "uno", "les", "ni", "contra", "otros",
        "ese", "eso", "ante", "ellos", "e", "esto", "mi", "antes", "algunos", "que", "unos", "yo",
        "otro", "otras", "otra", "tanto", "esa", "estos", "mucho", "quienes", "nada", "muchos", "cual",
        "poco", "ella", "estar", "estas", "algunas", "algo", "nosotros", "cuales", "cuantos", "cuanto",
        "segun", "son", "es", "the", "and", "of", "to", "in", "is", "for", "on", "that", "with", "as",
        "are", "by", "at", "be", "this", "from", "or", "an", "which", "what", "how", "does", "do", "not",
        "it", "its",
    }
)


def repair_kerning(text: str) -> str:
    """Fold diacritics/ligatures via NFKD and mend single-letter PDF kerning splits."""
    if not text:
        return ""
    folded = "".join(
        ch for ch in unicodedata.normalize("NFKD", text) if unicodedata.category(ch) != "Mn"
    )
    for _ in range(2):
        folded = re.sub(r"\b([A-Za-z])\s+([a-z]{2,})\b", r"\1\2", folded)
        folded = re.sub(r"\b([A-Za-z]{2,}m)\s+(ent|er|ing|ed|es|s)\b", r"\1\2", folded, flags=re.IGNORECASE)
        folded = re.sub(r"\b([A-Za-z]{2,}w)\s+(ith|ay|ater|hen|ork|ere)\b", r"\1\2", folded, flags=re.IGNORECASE)
    return folded


def exact_words(text: str) -> set[str]:
    """Extract normalized exact words (with singularization only, no 5-char prefix stems)."""
    repaired = repair_kerning(text).lower()
    raw = [tok for tok in re.findall(r"[a-z0-9]{2,}", repaired) if tok not in _FUSION_STOP]
    out = set(raw)
    for tok in raw:
        if len(tok) >= 4 and tok.endswith("s"):
            out.add(tok[:-1])
    return out


def norm_tokens(text: str) -> set[str]:
    """Extract normalized lexical + stem tokens from repaired text."""
    repaired = repair_kerning(text).lower()
    raw = [tok for tok in re.findall(r"[a-z0-9]{2,}", repaired) if tok not in _FUSION_STOP]
    out = set(raw)
    for tok in raw:
        if len(tok) >= 5:
            out.add(tok[:5])
        if len(tok) >= 4 and tok.endswith("s"):
            out.add(tok[:-1])
    return out


def extract_rerank_snippet(text: str, queries: list[str], max_chars: int = 520) -> str:
    """Select the query-focused window of text up to max_chars for compact GPU reranking."""
    if max_chars < 40:
        raise ValueError("max_chars must be at least 40")
    txt = " ".join(text.split())
    if len(txt) <= max_chars:
        return txt
    q_terms: set[str] = set()
    for q in queries:
        q_terms.update(norm_tokens(q))
    if not q_terms:
        end = txt.rfind(" ", 0, max_chars)
        cut = end if end > max_chars // 2 else max_chars
        return txt[:cut] + "..."
    best_score = -1
    best_start = 0
    step = max(20, max_chars // 6)
    for start in range(0, max(1, len(txt) - max_chars + 1), step):
        win = txt[start : start + max_chars]
        score = len(q_terms & norm_tokens(win))
        if score > best_score:
            best_score = score
            best_start = start
    tail_start = max(0, len(txt) - max_chars)
    tail_score = len(q_terms & norm_tokens(txt[tail_start:]))
    if tail_score > best_score:
        best_start = tail_start
    s = best_start
    if s > 0:
        sp = txt.find(" ", s)
        if 0 < sp - s < 25:
            s = sp + 1
    e = min(len(txt), s + max_chars)
    if e < len(txt):
        sp = txt.rfind(" ", s, e)
        if sp > s + max_chars // 2:
            e = sp
    prefix = "..." if s > 0 else ""
    suffix = "..." if e < len(txt) else ""
    return prefix + txt[s:e] + suffix


def benchmark_compact_rerank(
    heldout_dir: Path | str, dataset_path: Path | str, max_chars: int = 520
) -> dict[str, Any]:
    """Measure rerank payload byte reduction and gold query-term retention on frozen s090 traces."""
    try:
        from pc.rag_assistant import RERANK_SYSTEM
    except ModuleNotFoundError:
        from rag_assistant import RERANK_SYSTEM  # type: ignore

    dataset = json.loads(Path(dataset_path).read_text(encoding="utf-8"))
    gold_map = {c["id"]: set(c["gold"].keys()) for c in dataset["cases"] if c.get("answerable")}
    orig_bytes: list[int] = []
    comp_bytes: list[int] = []
    gold_terms_full = 0
    gold_terms_retained = 0

    for item_path in sorted(Path(heldout_dir).glob("*-rag.json")):
        rec = json.loads(item_path.read_text(encoding="utf-8"))
        qid = rec["case_id"]
        trace = rec.get("retrieval_trace", {})
        batches = trace.get("batches", [])
        queries = trace.get("queries", [rec["question"]])
        hits = fuse_recorded_batches(batches, k=8, dedup_batches=True, lexical_rerank=True, queries=queries)

        full_cands = [
            {"number": i, "title": h["metadata"]["title"], "section": h.get("structure", {}), "text": h["text"]}
            for i, h in enumerate(hits, 1)
        ]
        while (
            full_cands
            and len((RERANK_SYSTEM + json.dumps({"question": rec["question"], "passages": full_cands}, ensure_ascii=False)).encode("utf-8"))
            > 14500
        ):
            full_cands.pop()
        ob = len((RERANK_SYSTEM + json.dumps({"question": rec["question"], "passages": full_cands}, ensure_ascii=False)).encode("utf-8"))

        comp_cands: list[dict[str, Any]] = []
        for i, h in enumerate(hits, 1):
            cand: dict[str, Any] = {
                "number": i,
                "title": h["metadata"]["title"],
                "text": extract_rerank_snippet(h["text"], queries, max_chars=max_chars),
            }
            hd = h.get("structure", {}).get("heading", "")
            if hd:
                cand["heading"] = hd[:120]
            comp_cands.append(cand)
        while (
            comp_cands
            and len((RERANK_SYSTEM + json.dumps({"question": rec["question"], "passages": comp_cands}, ensure_ascii=False)).encode("utf-8"))
            > 14500
        ):
            comp_cands.pop()
        cb = len((RERANK_SYSTEM + json.dumps({"question": rec["question"], "passages": comp_cands}, ensure_ascii=False)).encode("utf-8"))

        orig_bytes.append(ob)
        comp_bytes.append(cb)
        if qid in gold_map:
            q_terms: set[str] = set()
            for q in queries:
                q_terms.update(norm_tokens(q))
            for h in hits:
                if h["key"] in gold_map[qid]:
                    gold_terms_full += len(q_terms & norm_tokens(h["text"]))
                    gold_terms_retained += len(
                        q_terms & norm_tokens(extract_rerank_snippet(h["text"], queries, max_chars=max_chars))
                    )

    def _median(vals: list[int]) -> float:
        if not vals:
            return 0.0
        s = sorted(vals)
        n = len(s)
        return float(s[n // 2]) if n % 2 else 0.5 * (s[n // 2 - 1] + s[n // 2])

    orig_med = _median(orig_bytes)
    comp_med = _median(comp_bytes)
    orig_sum = sum(orig_bytes)
    comp_sum = sum(comp_bytes)
    return {
        "schema_version": 1,
        "kind": "compact_rerank_benchmark",
        "max_chars": max_chars,
        "cases": len(orig_bytes),
        "original_bytes_median": orig_med,
        "original_bytes_sum": orig_sum,
        "compact_bytes_median": comp_med,
        "compact_bytes_sum": comp_sum,
        "byte_reduction_pct": round((1.0 - comp_sum / orig_sum) * 100.0, 2) if orig_sum else 0.0,
        "median_ratio": round(comp_med / orig_med, 4) if orig_med else 0.0,
        "gold_terms_retained": gold_terms_retained,
        "gold_terms_full": gold_terms_full,
        "gold_term_retention_pct": round((gold_terms_retained / gold_terms_full) * 100.0, 2) if gold_terms_full else 0.0,
    }


def structural_penalty(hit: dict[str, Any]) -> float:
    """Penalize table-of-contents, learning objectives, index pages, and URL dumps."""
    txt = repair_kerning(hit.get("text", ""))
    loc = str(hit.get("locator", ""))
    kind = str(hit.get("structure", {}).get("kind", ""))
    pen = 0.0
    if kind == "contents" or ("CHAPTER " in txt and "\nIntroduction\n" in txt):
        pen += 0.45
    if "By the end of this section, you" in txt or "Learning Objectives" in txt:
        pen += 0.30
    if loc.endswith(":fragment:0") and (
        "[BE, DE, EN, ES" in txt or "fulfillment of a final project" in txt.lower()
    ):
        pen += 0.45
    if len(re.findall(r"\b\d{3},\s*\d{3}\b", txt)) >= 2 or len(
        re.findall(r"\n[A-Za-z ]+\n\d{2,3}\b", txt)
    ) >= 3:
        pen += 0.45
    if txt.count("http://") + txt.count("https://") + txt.count("consultado el") >= 2:
        pen += 0.40
    return pen


def fuse_recorded_batches(
    batches: list[dict[str, Any]],
    k: int = 8,
    dedup_batches: bool = False,
    lexical_rerank: bool = False,
    queries: list[str] | None = None,
) -> list[dict[str, Any]]:
    """Replay rag_assistant.fused() selection logic on saved retrieval batches."""
    if not lexical_rerank:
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

    all_hits: dict[str, dict[str, Any]] = {}
    for batch_obj in batches:
        for hit in batch_obj.get("hits", []):
            all_hits[hit["key"]] = hit
    if not all_hits:
        return []

    q_terms: set[str] = set()
    for q in queries or []:
        q_terms.update(norm_tokens(q))
    for batch_obj in batches:
        q_terms.update(norm_tokens(str(batch_obj.get("query", ""))))

    hit_tokens: dict[str, set[str]] = {
        key: norm_tokens(
            str(hit.get("text", ""))
            + " "
            + str(hit.get("metadata", {}).get("title", ""))
            + " "
            + str(hit.get("structure", {}).get("heading", ""))
        )
        for key, hit in all_hits.items()
    }
    hit_words: dict[str, set[str]] = {
        key: exact_words(
            str(hit.get("text", ""))
            + " "
            + str(hit.get("structure", {}).get("heading", ""))
        )
        for key, hit in all_hits.items()
    }
    pool_n = max(1, len(all_hits))
    idf: dict[str, float] = {}
    for tok in q_terms:
        df = sum(1 for toks in hit_tokens.values() if tok in toks)
        idf[tok] = math.log(1.0 + (pool_n - df + 0.5) / (df + 0.5)) if df > 0 else 0.0
    total_q_idf = max(1e-6, sum(idf.values()))

    batch_infos: list[tuple[dict[str, Any], set[str], int]] = []
    seen_keysets: set[tuple[str, frozenset[str]]] = set()
    max_matches_by_backend: dict[str, int] = {}

    for batch_obj in batches:
        batch = batch_obj.get("hits", [])
        if not batch:
            continue
        backend = str(batch_obj.get("backend", ""))
        sig = (backend, frozenset(h["key"] for h in batch))
        if sig in seen_keysets:
            continue
        seen_keysets.add(sig)
        b_terms = norm_tokens(str(batch_obj.get("query", "")))
        b_words = exact_words(str(batch_obj.get("query", "")))
        common_words = set.intersection(*(hit_words[h["key"]] for h in batch))
        disc_b_words = b_words - common_words
        top_matches = max((len(disc_b_words & hit_words[h["key"]]) for h in batch[:5]), default=0)
        max_matches_by_backend[backend] = max(max_matches_by_backend.get(backend, 0), top_matches)
        batch_infos.append((batch_obj, b_terms, top_matches))

    lex_scores: dict[str, float] = {}
    eff_best_rank: dict[str, int] = {}
    for batch_obj, b_terms, top_matches in batch_infos:
        backend = str(batch_obj.get("backend", ""))
        max_m = max_matches_by_backend.get(backend, 0)
        if max_m >= 3 and top_matches <= 1:
            batch_weight = 0.15
        elif max_m >= 4 and top_matches * 2 <= max_m:
            batch_weight = 0.35
        else:
            batch_weight = 1.0
        max_b_idf = max(1e-6, sum(idf.get(tok, 0.0) for tok in b_terms))
        for rank, hit in enumerate(batch_obj.get("hits", []), 1):
            key = hit["key"]
            rrf = batch_weight / (60.0 + rank)
            cov = sum(idf.get(tok, 0.0) for tok in (b_terms & hit_tokens[key])) / max_b_idf
            all_cov = sum(idf.get(tok, 0.0) for tok in (q_terms & hit_tokens[key])) / total_q_idf
            pen = structural_penalty(hit)
            lex_scores[key] = lex_scores.get(key, 0.0) + rrf + 0.015 * cov + 0.012 * all_cov - 0.012 * pen
            eff_rank = rank if batch_weight == 1.0 else rank + 12
            if key not in eff_best_rank or eff_rank < eff_best_rank[key]:
                eff_best_rank[key] = eff_rank

    selected = []
    seen_unit = {}
    for key in sorted(lex_scores, key=lambda key: (-lex_scores[key], eff_best_rank[key], key)):
        hit = all_hits[key]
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
    """Replay baseline, dedup-only, and kerning-aware lexical RRF on frozen s090 traces."""
    reviews = json.loads(Path(source_reviews_path).read_text(encoding="utf-8"))
    items = sorted(Path(heldout_dir).glob("*-rag.json"))
    per_case: list[dict[str, Any]] = []
    counts = {"baseline": 0, "dedup_only": 0, "lexical_rrf": 0}
    recovered_dedup: list[str] = []
    recovered_lexical: list[str] = []
    regressed_lexical: list[str] = []
    remaining_lexical_losses: list[str] = []

    for item_path in items:
        data = json.loads(item_path.read_text(encoding="utf-8"))
        qid = data["case_id"]
        if qid not in reviews or qid.startswith("absent-"):
            continue
        raw_witness = set(reviews[qid]["coverage"]["raw"]["witness_keys"])
        fused_witness = set(reviews[qid]["coverage"]["fused"]["witness_keys"])
        batches = data["retrieval_trace"]["batches"]
        queries = data["retrieval_trace"].get("queries", [])

        orig_keys = {h["key"] for h in fuse_recorded_batches(batches, k=8, dedup_batches=False, lexical_rerank=False)}
        dedup_keys = {h["key"] for h in fuse_recorded_batches(batches, k=8, dedup_batches=True, lexical_rerank=False)}
        lex_keys = {h["key"] for h in fuse_recorded_batches(batches, k=8, dedup_batches=True, lexical_rerank=True, queries=queries)}

        def _covers(keys: set[str]) -> bool:
            if qid == "stack-ventilation":
                return False
            return (bool(raw_witness) and raw_witness.issubset(keys)) or (
                bool(fused_witness) and fused_witness.issubset(keys)
            )

        o_ok, d_ok, l_ok = _covers(orig_keys), _covers(dedup_keys), _covers(lex_keys)
        counts["baseline"] += int(o_ok)
        counts["dedup_only"] += int(d_ok)
        counts["lexical_rrf"] += int(l_ok)
        if not o_ok and d_ok:
            recovered_dedup.append(qid)
        if not o_ok and l_ok:
            recovered_lexical.append(qid)
        if o_ok and not l_ok:
            regressed_lexical.append(qid)
        if not l_ok and raw_witness:
            remaining_lexical_losses.append(qid)

        per_case.append(
            {
                "case_id": qid,
                "baseline_full_witness": o_ok,
                "dedup_full_witness": d_ok,
                "lexical_full_witness": l_ok,
            }
        )

    return {
        "schema_version": 1,
        "kind": "s090_rrf_posthoc_replay",
        "diagnostic_only": True,
        "answerable_cases": len(per_case),
        "baseline_full_witness_count": counts["baseline"],
        "dedup_full_witness_count": counts["dedup_only"],
        "lexical_full_witness_count": counts["lexical_rrf"],
        "recovered_dedup": recovered_dedup,
        "recovered_lexical": recovered_lexical,
        "regressed_cases": regressed_lexical,
        "remaining_losses": remaining_lexical_losses,
        "cases": per_case,
    }


def evaluate_heldout_fusion(index_path: Path | str, dataset_path: Path | str) -> dict[str, Any]:
    """Evaluate baseline, dedup-only, and lexical RRF on a frozen SQLite multi-query dataset."""
    index = Path(index_path)
    wal = Path(str(index) + "-wal")
    if wal.exists() and wal.stat().st_size:
        raise ValueError("pending SQLite WAL changes on corpus index")
    dataset = json.loads(Path(dataset_path).read_text(encoding="utf-8"))
    expected_sha = dataset.get("index_sha256")
    actual_sha = hashlib.sha256(index.read_bytes()).hexdigest()
    if expected_sha and actual_sha != expected_sha:
        raise ValueError(f"corpus index sha256 mismatch: {actual_sha} != {expected_sha}")

    k = int(dataset.get("top_k", 8))
    results: list[dict[str, Any]] = []
    counts = {"raw": 0, "baseline": 0, "dedup_only": 0, "lexical_rrf": 0}

    conn = sqlite3.connect("file:" + index.resolve().as_posix() + "?mode=ro", uri=True)
    try:
        for case in dataset["cases"]:
            gold = set(case["gold_keys"])
            queries = [case["question"], " ".join(case["es_keywords"]), " ".join(case["en_keywords"])]
            batches = [
                {
                    "query": q,
                    "backend": "sqlite-bm25",
                    "hits": rag_library.search(index, q, case.get("domain"), min(12, k * 2), False),
                }
                for q in queries
            ]
            raw_keys = {h["key"] for b in batches for h in b["hits"]}
            base_keys = {h["key"] for h in fuse_recorded_batches(batches, k=k, dedup_batches=False, lexical_rerank=False)}
            dedup_keys = {h["key"] for h in fuse_recorded_batches(batches, k=k, dedup_batches=True, lexical_rerank=False)}
            lex_keys = {h["key"] for h in fuse_recorded_batches(batches, k=k, dedup_batches=True, lexical_rerank=True, queries=queries)}

            r_ok = gold.issubset(raw_keys)
            b_ok = gold.issubset(base_keys)
            d_ok = gold.issubset(dedup_keys)
            l_ok = gold.issubset(lex_keys)
            counts["raw"] += int(r_ok)
            counts["baseline"] += int(b_ok)
            counts["dedup_only"] += int(d_ok)
            counts["lexical_rrf"] += int(l_ok)

            results.append(
                {
                    "id": case["id"],
                    "domain": case["domain"],
                    "raw_hit": r_ok,
                    "baseline_hit": b_ok,
                    "dedup_hit": d_ok,
                    "lexical_hit": l_ok,
                }
            )
    finally:
        conn.close()

    return {
        "schema_version": 1,
        "kind": "heldout_fusion_benchmark",
        "index_sha256": actual_sha,
        "dataset_sha256": hashlib.sha256(Path(dataset_path).read_bytes()).hexdigest(),
        "top_k": k,
        "total_cases": len(results),
        "raw_covered": counts["raw"],
        "baseline_top_k": counts["baseline"],
        "dedup_top_k": counts["dedup_only"],
        "lexical_top_k": counts["lexical_rrf"],
        "cases": results,
    }


def selftest() -> dict[str, Any]:
    """Verify duplicate-batch dedup, kerning repair, structural demotion, and lexical RRF."""
    assert repair_kerning("H ow to Cook D ried Beans in w ater and m inutes") == "How to Cook Dried Beans in water and minutes"

    def _hit(key: str, text: str, src: str = "noise", loc: str = "p1", kind: str = "prose") -> dict[str, Any]:
        return {
            "key": key,
            "source": src,
            "locator": loc,
            "text": text,
            "structure": {"kind": kind, "heading": ""},
            "metadata": {"retrieval": "sqlite-bm25", "title": src},
        }

    noisy = [_hit(f"N{i}", f"Intro chapter noise line {i}", src="py315", loc=f"l{i}") for i in range(1, 10)]
    other = [_hit(f"M{i}", f"Generic unrelated footnote {i}", src="other", loc=f"m{i}") for i in range(3, 9)]
    gold = [
        _hit("GOLD1", "Counter defaults to 0 for missing items and supports equality checks", src="py312", loc="doc1"),
        _hit("GOLD2", "Setting count to zero does not remove key whereas del removes it", src="py312", loc="doc2"),
    ] + other
    batches = [
        {"backend": "sqlite-bm25", "query": "python counter zero", "hits": noisy},
        {"backend": "sqlite-bm25", "query": "python counter missing key", "hits": list(noisy)},
        {"backend": "sqlite-bm25", "query": "Counter missing items zero equality", "hits": gold},
    ]
    orig_ids = [h["key"] for h in fuse_recorded_batches(batches, k=4, dedup_batches=False)]
    dedup_ids = [h["key"] for h in fuse_recorded_batches(batches, k=4, dedup_batches=True)]
    lex_ids = [
        h["key"]
        for h in fuse_recorded_batches(
            batches,
            k=4,
            dedup_batches=True,
            lexical_rerank=True,
            queries=["Counter missing items zero equality"],
        )
    ]
    assert "GOLD1" not in orig_ids, f"expected GOLD1 displaced without dedup, got {orig_ids}"
    assert "GOLD1" in dedup_ids and "GOLD2" in dedup_ids, f"expected GOLD1+GOLD2 with dedup, got {dedup_ids}"
    assert lex_ids[0] == "GOLD1" and "GOLD2" in lex_ids, f"expected lexical RRF to rank GOLD1 first, got {lex_ids}"

    toc_hit = _hit("TOC", "By the end of this section, you will be able to list topics", kind="contents")
    assert structural_penalty(toc_hit) > 0.5

    short_txt = "Short text about Counter."
    assert extract_rerank_snippet(short_txt, ["counter"], max_chars=520) == short_txt
    filler = "Introductory background sentence without keywords. " * 25
    target = "The quick method boils dried beans for 10 minutes then drains water."
    long_txt = filler + target + " " + filler
    snip = extract_rerank_snippet(long_txt, ["H ow to Cook D ried Beans in w ater and m inutes"], max_chars=240)
    assert len(snip) <= 246
    assert "dried beans" in snip and "10 minutes" in snip, f"unexpected snippet: {snip}"
    kern_txt = filler + "H ow to Cook D ried Beans in w ater for 10 m inutes cleanly."
    ksnip = extract_rerank_snippet(kern_txt, ["dried beans water minutes"], max_chars=200)
    assert "D ried Beans" in ksnip, f"expected kerning match in snippet: {ksnip}"
    return {"selftest": "pass", "orig_top4": orig_ids, "dedup_top4": dedup_ids, "lex_top4": lex_ids}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--heldout-dir", type=Path)
    parser.add_argument("--reviews", type=Path)
    parser.add_argument("--index", type=Path)
    parser.add_argument("--eval-dataset", type=Path)
    parser.add_argument("--compact-rerank-bench", action="store_true")
    parser.add_argument("--dataset", type=Path)
    parser.add_argument("--max-chars", type=int, default=520)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()

    out: dict[str, Any] = {}
    if args.selftest:
        out["selftest"] = selftest()
    if args.heldout_dir and args.reviews:
        out["replay"] = replay_s090_fusion(args.heldout_dir, args.reviews)
    if args.compact_rerank_bench and args.heldout_dir and args.dataset:
        out["compact_rerank_bench"] = benchmark_compact_rerank(args.heldout_dir, args.dataset, max_chars=args.max_chars)
    if args.index and args.eval_dataset:
        out["heldout_eval"] = evaluate_heldout_fusion(args.index, args.eval_dataset)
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
