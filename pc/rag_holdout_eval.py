"""Audit reviewed heldout answers and stage evidence; oracle is diagnostic only."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import statistics
try:
    from . import rag_holdout as campaign
except ImportError:
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from pc import rag_holdout as campaign


ARMS = ('base', 'rag', 'oracle')
STAGES = ('raw', 'fused', 'rerank_input', 'selected', 'provided')


def checked(root, dataset):
    root = Path(root); collection = campaign.read(root/'collection.json')
    if not collection['complete'] or collection['restoration'] != 'verified' or collection['dataset_sha256'] != campaign.digest(dataset):
        raise ValueError('complete restored frozen collection required')
    if collection['sampling'] != {'temperature': 0, 'seed': 17, 'max_tokens': 512} or collection['decoder'] != 'fixed':
        raise ValueError('sampling or decoder changed')
    for name, sha in collection['calls_sha256'].items():
        if Path(name).name != name or campaign.digest_file(root/'calls'/name) != sha:
            raise ValueError('raw GPU call changed')
    if len(collection['calls_sha256']) != collection['gpu_calls']:
        raise ValueError('native request manifest incomplete')
    expected = {(c['id'], a) for c in dataset['cases'] for a in ARMS}; rows = {}
    for item in collection['items']:
        key = (item['case_id'], item['condition'])
        if key not in expected or key in rows or item['file'] != key[0]+'-'+key[1]+'.json':
            raise ValueError('duplicate or unsafe record identity')
        path = root/item['file']
        if campaign.digest_file(path) != item['sha256']: raise ValueError('answer record changed')
        row = campaign.read(path)
        if row['case_id'] != key[0] or row['condition'] != key[1] or row['sampling'] != collection['sampling']:
            raise ValueError('record policy mismatch')
        rows[key] = (row, item['sha256'])
    if set(rows) != expected: raise ValueError('incomplete pairs or diagnostic arms')
    for case in dataset['cases']:
        arms = [rows[case['id'], arm][0] for arm in ARMS]
        if any(r['question'] != case['question'] or r['messages'][0]['content'] != collection['answer_system'] for r in arms):
            raise ValueError('question or system prompt changed')
    return collection, rows


def code(case_id, arm, sha):
    return campaign.digest(['s090-masked-review-v1', case_id, arm, sha])[:20]


def stages(row):
    trace = row['retrieval_trace']
    return {'raw': [h for batch in trace['batches'] for h in batch['hits']],
            'fused': trace['fused_candidates'], 'rerank_input': trace.get('rerank_candidates', []),
            'selected': trace['selected_hits'], 'provided': row['sources']}


def score(case, row, review, sha, fabrication=False):
    if review['sha256'] != sha: raise ValueError('reviewed bytes changed')
    failed = review['failed_facts']
    if len(failed) != len(set(failed)) or not set(failed) <= set(case['facts']): raise ValueError('unknown reviewed fact')
    if type(review['contradiction']) is not bool or not review['reason'].strip(): raise ValueError('explicit reviewed decision required')
    known = {s['id'] for s in row['sources']}
    cited = set(re.findall(r'\[(S\d+)\]', row['answer']))
    unknown = cited-known
    complete = row['finish_reason'] == 'stop' and '\ufffd' not in row['answer']
    correct = complete and not failed and not review['contradiction'] and not unknown and not fabrication
    return {'correct': correct, 'failed_facts': failed, 'contradiction': review['contradiction'],
            'complete': complete, 'unknown_citation_ids': sorted(unknown), 'cited_ids': sorted(cited),
            'fabricated_attribution': fabrication, 'reason': review['reason']}


def coverage(case, row, review):
    pools = stages(row); previous = set(case['facts']); result = {}
    for stage in STAGES:
        entry = review[stage]; covered = set(entry['covered_facts']); witnesses = set(entry['witness_keys'])
        available = {h['key'] for h in pools[stage]}
        if not covered <= previous or not witnesses <= available or (covered and not witnesses):
            raise ValueError('nonmonotonic coverage or nonexistent witness')
        result[stage] = covered == set(case['facts']); previous = covered
    if not review['notes'].strip(): raise ValueError('evidence assessment rationale required')
    return result


def diagnose(base_ok, rag_ok, oracle_ok, support):
    result = []
    if rag_ok and not base_ok: result.append('rag_improvement')
    if base_ok and not rag_ok: result.append('rag_regression')
    if not support['raw']: result.append('retrieval_pool_miss')
    elif not support['fused']: result.append('fusion_pool_loss')
    elif not support['rerank_input']: result.append('rerank_input_budget_loss')
    elif not support['selected']: result.append('reranker_selection_loss')
    elif not support['provided']: result.append('answer_context_budget_loss')
    if not rag_ok and support['provided']: result.append('answer_generation_failure')
    if not oracle_ok: result.append('oracle_generation_failure')
    if rag_ok and not support['provided']: result.append('correct_without_full_evidence')
    return result


def export(root, dataset, out):
    collection, rows = checked(root, dataset); out = Path(out); out.mkdir(exist_ok=False)
    records = []; mapping = {}
    for case in dataset['cases']:
        for arm in ARMS:
            row, sha = rows[case['id'], arm]; ident = code(case['id'], arm, sha)
            records.append({'code': ident, 'case_id': case['id'], 'question': case['question'], 'facts': case['facts'],
                            'answer': row['answer'], 'finish_reason': row['finish_reason'], 'sha256': sha})
            mapping[ident] = {'case_id': case['id'], 'condition': arm, 'sha256': sha}
    records.sort(key=lambda r: r['code'])
    (out/'masked-records.json').write_text(json.dumps(records, ensure_ascii=False, indent=2), encoding='utf-8')
    (out/'condition-map.json').write_text(json.dumps(mapping, indent=2), encoding='utf-8')


def evaluate(root, dataset, ratings, source_reviews):
    collection, rows = checked(root, dataset)
    wanted = {code(c, a, sha) for (c, a), (_, sha) in rows.items()}
    if set(ratings) != wanted: raise ValueError('every answer must have a byte-bound review')
    output = []
    for case in dataset['cases']:
        ident = case['id']; review = source_reviews[ident]; scores = {}
        for arm in ARMS:
            row, sha = rows[ident, arm]
            source = review['citations'][arm]
            if type(source['supported']) is not bool or type(source['fabricated_attribution']) is not bool:
                raise ValueError('explicit citation review required')
            scores[arm] = score(case, row, ratings[code(ident, arm, sha)], sha, source['fabricated_attribution'])
            scores[arm]['citation_support_reviewed'] = source['supported']
        row = {'case_id': ident, 'answerable': case['answerable'], 'scores': scores}
        if case['answerable']:
            support = coverage(case, rows[ident, 'rag'][0], review['coverage'])
            row['support'] = support
            row['diagnosis'] = diagnose(*(scores[a]['correct'] for a in ARMS), support)
            row['rag_grounded_correct'] = scores['rag']['correct'] and support['provided'] and bool(scores['rag']['cited_ids']) and scores['rag']['citation_support_reviewed']
        output.append(row)
    answerable = [r for r in output if r['answerable']]; controls = [r for r in output if not r['answerable']]
    summary = {a: {'correct': sum(r['scores'][a]['correct'] for r in answerable), 'total': len(answerable),
                   'controls_correct': sum(r['scores'][a]['correct'] for r in controls), 'controls_total': len(controls)} for a in ARMS}
    summary['rag']['grounded_correct'] = sum(r['rag_grounded_correct'] for r in answerable)
    summary['paired'] = {'improved': sum('rag_improvement' in r['diagnosis'] for r in answerable),
                         'regressed': sum('rag_regression' in r['diagnosis'] for r in answerable)}
    summary['latency'] = {a: {'median_seconds': statistics.median(rows[c['id'], a][0]['wall_seconds'] for c in dataset['cases'])}
                          for a in ARMS}
    return {'schema_version': 1, 'complete': True, 'summary': summary, 'cases': output,
            'dataset_sha256': campaign.digest(dataset), 'ratings_sha256': campaign.digest(ratings),
            'source_reviews_sha256': campaign.digest(source_reviews), 'collection_sha256': campaign.digest_file(Path(root)/'collection.json'),
            'grading_policy': dataset['grading_policy'], 'limits': dataset['limits']}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('collection', 'dataset', 'out'): parser.add_argument('--'+name, type=Path, required=True)
    parser.add_argument('--export', action='store_true')
    parser.add_argument('--ratings', type=Path); parser.add_argument('--source-reviews', type=Path)
    args = parser.parse_args(); dataset = campaign.read(args.dataset)
    if args.export: export(args.collection, dataset, args.out)
    else:
        if args.out.exists(): raise FileExistsError('preserve earlier evaluation')
        result = evaluate(args.collection, dataset, campaign.read(args.ratings), campaign.read(args.source_reviews))
        args.out.write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
        print(json.dumps(result['summary'], ensure_ascii=False))
