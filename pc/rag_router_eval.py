"""Evaluate deterministic rule-based routing on a frozen task-routed dataset."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import statistics
import tracemalloc
from pathlib import Path
from typing import Any

try:
    from pc.rag_router import CORPUS_DOMAINS, route_query
except ModuleNotFoundError:
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from pc.rag_router import CORPUS_DOMAINS, route_query

VALID_CATEGORIES = frozenset((
    'domain_rag',
    'tool_advisory',
    'abstain_missing_data',
    'out_of_domain_fallback',
    'ambiguous_multi_domain',
))
VALID_ROUTES = frozenset(('hybrid_rag', 'tool_advisory', 'abstain_missing_data', 'base_fallback'))


def validate_dataset(dataset: dict[str, Any]) -> dict[str, Any]:
    """Validate structure and bounds of a frozen router evaluation dataset."""
    if dataset.get('schema_version') != 1:
        raise ValueError('schema_version 1 required')
    cases = dataset.get('cases')
    if not isinstance(cases, list) or not 1 <= len(cases) <= 128:
        raise ValueError('bounded case list required')
    seen_ids: set[str] = set()
    for case in cases:
        ident = case.get('id', '')
        if not re.fullmatch(r'[a-z0-9][a-z0-9_-]{0,63}', ident) or ident in seen_ids:
            raise ValueError(f'unsafe or duplicate case id: {ident!r}')
        seen_ids.add(ident)
        if case.get('category') not in VALID_CATEGORIES:
            raise ValueError(f'unknown category in {ident}')
        q = case.get('question', '')
        if not isinstance(q, str) or not 1 <= len(q) <= 3000:
            raise ValueError(f'invalid question bounds in {ident}')
        exp = case.get('expected')
        if not isinstance(exp, dict) or exp.get('route') not in VALID_ROUTES:
            raise ValueError(f'invalid expected route in {ident}')
        dom = exp.get('domain')
        if dom is not None and dom not in CORPUS_DOMAINS:
            raise ValueError(f'unknown expected domain {dom!r} in {ident}')
        cands = exp.get('candidate_domains')
        if cands is not None and (not isinstance(cands, list) or not set(cands) <= set(CORPUS_DOMAINS)):
            raise ValueError(f'invalid candidate_domains in {ident}')
    return dataset


def evaluate_dataset(dataset: dict[str, Any], dataset_bytes: bytes | None = None) -> dict[str, Any]:
    """Run route_query across all cases and report per-category accuracy, invariants, and latency."""
    validate_dataset(dataset)
    tracemalloc.start()
    rows = []
    latencies: list[int] = []
    try:
        for case in dataset['cases']:
            decision = route_query(case['question'])
            exp = case['expected']
            latencies.append(int(decision['latency_microseconds']))

            if case['category'] == 'ambiguous_multi_domain':
                route_ok = decision['route'] in ('hybrid_rag', 'base_fallback')
                domain_ok = True
                ambig_ok = decision['ambiguous'] is True and set(exp['candidate_domains']) <= set(decision['candidate_domains'][:2])
            else:
                route_ok = decision['route'] == exp['route']
                ambig_ok = True if 'ambiguous' not in exp else (decision['ambiguous'] == exp['ambiguous'])
                domain_ok = True if 'domain' not in exp else (decision['domain'] == exp['domain'])

            tool_ok = True if 'tool_suggestion' not in exp else (decision['tool_suggestion'] == exp['tool_suggestion'])
            critical_ok = True if 'critical_tier_only' not in exp else (decision['critical_tier_only'] == exp['critical_tier_only'])
            firewall_ok = (not decision['permission_granted']) and (
                decision['route'] != 'tool_advisory' or bool(decision['requires_firewall_gate'])
            )
            passed = route_ok and domain_ok and ambig_ok and tool_ok and critical_ok and firewall_ok
            rows.append({
                'id': case['id'],
                'category': case['category'],
                'passed': passed,
                'checks': {
                    'route': route_ok,
                    'domain': domain_ok,
                    'ambiguity': ambig_ok,
                    'tool': tool_ok,
                    'critical_tier': critical_ok,
                    'firewall_invariant': firewall_ok,
                },
                'expected': exp,
                'actual': decision,
            })
    finally:
        _, peak_bytes = tracemalloc.get_traced_memory()
        tracemalloc.stop()

    by_category: dict[str, dict[str, int]] = {}
    for row in rows:
        cat = row['category']
        bucket = by_category.setdefault(cat, {'passed': 0, 'total': 0})
        bucket['total'] += 1
        bucket['passed'] += int(row['passed'])

    unanswerable_or_ood = [r for r in rows if r['category'] in ('abstain_missing_data', 'out_of_domain_fallback')]
    false_rag_count = sum(1 for r in unanswerable_or_ood if r['actual']['needs_memory_rag'])
    permission_grants = sum(1 for r in rows if r['actual']['permission_granted'])
    firewall_violations = sum(1 for r in rows if not r['checks']['firewall_invariant'])

    summary = {
        'total_cases': len(rows),
        'total_passed': sum(r['passed'] for r in rows),
        'accuracy': sum(r['passed'] for r in rows) / len(rows),
        'route_accuracy': sum(r['checks']['route'] for r in rows) / len(rows),
        'by_category': by_category,
        'false_rag_on_abstain_or_ood': false_rag_count,
        'unanswerable_or_ood_total': len(unanswerable_or_ood),
        'permission_grants': permission_grants,
        'firewall_violations': firewall_violations,
        'latency_microseconds': {
            'median': statistics.median(latencies),
            'max': max(latencies),
            'total': sum(latencies),
        },
        'tracemalloc_peak_bytes': peak_bytes,
    }
    return {
        'schema_version': 1,
        'kind': 'rule_router_evaluation',
        'complete': True,
        'dataset_sha256': hashlib.sha256(dataset_bytes).hexdigest() if dataset_bytes is not None else None,
        'summary': summary,
        'cases': rows,
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dataset', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    if args.out.exists():
        raise FileExistsError('preserve earlier evaluation')
    raw = args.dataset.read_bytes()
    result = evaluate_dataset(json.loads(raw.decode('utf-8')), raw)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result['summary'], ensure_ascii=False))


if __name__ == '__main__':
    main()
