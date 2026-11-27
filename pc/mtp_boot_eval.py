"""Require independent PS4 process launches, stable arithmetic and retained MTP speed."""
import argparse
import hashlib
import json
from pathlib import Path

try:
    from .mtp_parity_eval import evaluate
except ImportError:
    from mtp_parity_eval import evaluate


def read(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def policy_signature(policy):
    rows = policy['shapes']
    keys = [(r['fmt'], r['rows'], r['cols']) for r in rows]
    if len(keys) != len(set(keys)) or not rows or not all(r['profiled'] for r in rows):
        raise ValueError('duplicate or uncovered arithmetic shape')
    result = []
    for key, row in zip(keys, rows):
        values = row['effective']
        if len(values) != 4 or any(type(v) is not int or not 0 <= v <= 4 for v in values):
            raise ValueError('invalid arithmetic variant')
        result.append((*key, *values))
    return sorted(result)


def launch_receipt(folder, plan):
    folder = Path(folder)
    collection = read(folder / 'collection.json')
    expected = policy_signature({'shapes': [dict(r, profiled=True) for r in plan['stable_profile']]})
    boot = None
    timed = None
    for item in collection['items']:
        row = read(folder / item['file'])
        policy = row['swar_policy']
        current = policy['boot_tsc']
        if type(current) is not int or current <= 0 or policy['profile_revision'] != 1 or policy['policy'] != 0:
            raise ValueError('production policy and native launch identifier required')
        if boot is not None and boot != current:
            raise ValueError('mixed process launches in one collection')
        boot = current
        if policy_signature(policy) != expected:
            raise ValueError('effective profile changed')
        measured = [(r['fmt'], r['rows'], r['cols'], *r['timed']) for r in policy['shapes']]
        if timed is not None and timed != measured:
            raise ValueError('timing table changed within a process')
        timed = measured
    if boot is None:
        raise ValueError('empty launch')
    return boot, timed


def compare_reference(folder, reference):
    folder, reference = Path(folder), Path(reference)
    current = read(folder / 'collection.json')
    previous = read(reference / 'collection.json')
    if not previous['complete'] or previous['restoration'] != 'verified' or previous['expected_version'] != '1.59':
        raise ValueError('complete restored 1.59 reference required')
    wanted = {(i['case'], i['mode']): i['file'] for i in previous['items']}
    rows = []
    for item in current['items']:
        key = (item['case'], item['mode'])
        if key not in wanted:
            raise ValueError('reference cases or modes changed')
        a, b = read(folder / item['file']), read(reference / wanted.pop(key))
        if a['messages'] != b['messages'] or a['sampling'] != b['sampling']:
            raise ValueError('cross-launch inputs changed')
        equal = all(a[k] == b[k] for k in ('answer', 'finish_reason', 'usage', 'spec_proposed_delta', 'spec_kept_delta'))
        rows.append({'case': key[0], 'mode': key[1], 'equal': equal})
    if wanted:
        raise ValueError('cross-launch records missing')
    return rows


def evaluate_launches(launches, reference, plan):
    if plan['expected_version'] != '1.60' or plan['minimum_launches'] < 2:
        raise ValueError('frozen multi-launch plan required')
    raw = (Path(reference) / 'collection.json').read_bytes()
    if hashlib.sha256(raw).hexdigest() != plan['reference_collection_sha256']:
        raise ValueError('reference receipt changed')
    old = read(Path(reference) / 'collection.json')
    baseline_wall = sum(read(Path(reference) / i['file'])['wall_seconds'] for i in old['items']
                        if i['mode'] == 'fixed' and i['case'] != 'reference_first')
    if baseline_wall <= 0:
        raise ValueError('positive measured reference time required')
    results, ids = [], []
    for launch in launches:
        launch = Path(launch)
        evaluated = evaluate(launch / 'paired', (launch / 'math.jsonl').read_text(encoding='utf-8'), plan,
                             (launch / 'ops.jsonl').read_text(encoding='utf-8'))
        boot, timed = launch_receipt(launch / 'paired', plan)
        if boot in ids:
            raise ValueError('reusing a process is not a restart test')
        ids.append(boot)
        equality = compare_reference(launch / 'paired', reference)
        ratio = evaluated['performance']['wall_seconds']['fixed'] / baseline_wall
        passed = evaluated['status'] == 'PASS' and all(r['equal'] for r in equality) and ratio <= plan['maximum_over_159_wall_ratio']
        results.append({'launch': str(launch), 'boot_tsc': boot, 'timed_profile': timed,
                        'gate': evaluated, 'reference_equality': equality, 'wall_over_159': ratio, 'passes': passed})
    passed = bool(results) and all(r['passes'] for r in results)
    complete = len(results) >= plan['minimum_launches']
    return {'status': 'PASS' if passed and complete else ('PENDING_SECOND_LAUNCH' if passed else 'NOT_VALIDATED'),
            'independent_launches': len(ids), 'required_launches': plan['minimum_launches'], 'launches': results,
            'limits': ['Measured process relaunches, not console power-cycle coverage',
                       'Different launch times include thermal and clock variation; paired controls retained',
                       'Exact tested inputs only; no factual-accuracy or stochastic-sampling claim']}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--launch', type=Path, nargs='+', required=True)
    for name in ('reference', 'plan', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    if args.out.exists():
        raise FileExistsError('preserve earlier evaluation')
    result = evaluate_launches(args.launch, args.reference, read(args.plan))
    args.out.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(result['status'])
    raise SystemExit(result['status'] != 'PASS')
