"""Freeze source-grounded reserved questions; collect PS4 base/RAG/oracle controls."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sqlite3
import sys
import time

if str(Path(__file__).resolve().parents[1]) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
if str(Path(__file__).resolve().parent) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
from pc import rag_assistant as assistant
from pc.bench import stats_counter
from pc.bench_modes import fetch, write, restore, MODE
from pc.knowledge_corpus import digest_file
from pc.mtp_boot_eval import policy_signature
from pc.ps4_gpu_profiler import ProfilerClient, load_key
from pc.rag_kiwix import load


def digest(value):
    return hashlib.sha256(json.dumps(value, ensure_ascii=False, sort_keys=True).encode()).hexdigest()


def read(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def gold_hits(index, case):
    connection = sqlite3.connect(Path(index).resolve().as_uri()+'?mode=ro', uri=True)
    connection.row_factory = sqlite3.Row
    try:
        result = []
        for key, expected in case['gold'].items():
            row = connection.execute('SELECT c.*,s.metadata FROM chunks c JOIN sources s ON s.id=c.source WHERE c.key=?', (key,)).fetchone()
            if row is None: raise ValueError('gold passage missing')
            hit = dict(row)
            if hashlib.sha256(hit['text'].encode()).hexdigest() != expected:
                raise ValueError('gold passage changed')
            hit['metadata'] = json.loads(hit['metadata']); hit['structure'] = json.loads(hit['structure'])
            result.append(hit)
        return result
    finally:
        connection.close()


def validate_dataset(dataset, index):
    if dataset.get('schema_version') != 1 or not 1 <= len(dataset.get('cases', [])) <= 32:
        raise ValueError('bounded frozen dataset required')
    ids = set()
    for case in dataset['cases']:
        ident = case.get('id', '')
        if not re.fullmatch('[a-z0-9][a-z0-9_-]{0,63}', ident) or ident in ids:
            raise ValueError('safe unique case identity required')
        ids.add(ident)
        facts = case['facts']
        if not facts or len(facts) != len(set(facts)) or not 1 <= len(case['question']) <= 3000:
            raise ValueError('complete frozen rubric required')
        if case['answerable'] != bool(case['gold']): raise ValueError('coverage/control mismatch')
        hits = gold_hits(index, case)
        _, provided = assistant.pack_context(case['question'], hits)
        if {h['key'] for _, h in provided} != set(case['gold']):
            raise ValueError('oracle evidence exceeds unchanged context budget')
    return dataset


def identity(client, expected_version='1.60'):
    client.wait_idle()
    state = {'openapi_version': client.get_json('/openapi.json')['info']['version'],
             'health': client.get_json('/health'), 'models': client.get_json('/v1/models'),
             'lora': client.get_json('/v1/lora')}
    if state['openapi_version'] != expected_version or state['health'].get('api_job_state') != 'idle' or state['lora'].get('active', 'missing') is not None or [r['id'] for r in state['models'].get('data', [])] != ['Qwen3.5-9B']:
        raise ValueError(f'idle unchanged native {expected_version}/9B without LoRA required')
    return state


class Recorder:
    def __init__(self, client, ftp, folder, expected_profile):
        self.client, self.ftp, self.folder = client, ftp, Path(folder)
        self.expected_profile = expected_profile
        self.boot = None; self.calls = []; self.case_id = None; self.condition = None

    def __getattr__(self, name): return getattr(self.client, name)

    def post_json(self, path, payload):
        before = self.client.get_json('/v1/stats'); started = time.monotonic()
        reply = self.client.post_json(path, payload); self.client.wait_idle()
        after = self.client.get_json('/v1/stats')
        policy = json.loads(fetch(self.ftp, '/data/garlic_swar_policy.json'))
        system = payload['messages'][0]['content']
        stage = 'expansion' if system == assistant.EXPAND_SYSTEM else ('rerank' if system == assistant.RERANK_SYSTEM else 'answer')
        record = {'case_id': self.case_id, 'condition': self.condition, 'stage': stage,
                  'payload': payload, 'reply': reply, 'wall_seconds': time.monotonic()-started,
                  'stats_before': before, 'stats_after': after, 'swar_policy': policy}
        name = f'{len(self.calls)+1:04d}.json'
        (self.folder/name).write_text(json.dumps(record, ensure_ascii=False, indent=2), encoding='utf-8')
        self.calls.append(name)
        if stats_counter(after, 'bench_mode_fixed', True)-stats_counter(before, 'bench_mode_fixed', True) != 1:
            raise ValueError('fixed mode not observed')
        signature = hashlib.sha256(json.dumps(policy_signature(policy)).encode()).hexdigest()
        if policy['policy'] != 0 or policy['profile_revision'] != 1 or signature != self.expected_profile:
            raise ValueError('native numeric profile changed')
        if self.boot is not None and self.boot != policy['boot_tsc']: raise ValueError('process changed')
        self.boot = policy['boot_tsc']
        return reply


def oracle(client, question, hits, expected_version='1.60'):
    identity(client, expected_version); messages, provided = assistant.pack_context(question, hits)
    started = time.monotonic()
    reply = client.post_json('/v1/chat/completions', {'messages': messages, 'temperature': 0, 'seed': 17, 'max_tokens': 512, 'stream': False})
    identity(client, expected_version); choice = reply['choices'][0]
    sources = [{**hit, 'id': alias, 'title': hit['metadata']['title']} for alias, hit in provided]
    return {'question': question, 'answer': choice['message']['content'], 'finish_reason': choice.get('finish_reason'),
            'answer_complete': choice.get('finish_reason') == 'stop', 'sources': sources, 'messages': messages,
            'sampling': {'temperature': 0, 'seed': 17, 'max_tokens': 512}, 'usage': reply.get('usage'),
            'wall_seconds': time.monotonic()-started, 'diagnostic_only': True}


def collect(client, ftp, index, zim, dataset, reader, expected_profile, out,
            expected_version='1.60', lexical_fusion=False, compact_rerank=False,
            auto_route=False, tool_runtime=None, principal='assistant'):
    validate_dataset(dataset, index)
    if digest_file(index) != dataset['index_sha256'] or digest_file(zim) != dataset['zim_sha256']:
        raise ValueError('frozen corpus changed')
    wal = Path(str(index)+'-wal')
    if wal.exists() and wal.stat().st_size: raise ValueError('pending SQLite WAL changes')
    preflight = identity(client, expected_version); reader.verify()
    original = fetch(ftp, MODE)
    out = Path(out); out.mkdir(parents=True, exist_ok=False); (out/'calls').mkdir()
    native = Recorder(client, ftp, out/'calls', expected_profile)
    report = {'schema_version': 1, 'complete': False, 'graded': False, 'dataset_sha256': digest(dataset),
              'preflight': preflight, 'sampling': {'temperature': 0, 'seed': 17, 'max_tokens': 512},
              'decoder': 'fixed', 'original_selector_hex': None if original is None else original.hex(),
              'restoration': 'pending', 'items': [], 'software_sha256': {n: digest_file(Path(__file__).with_name(n)) for n in
                  ('rag_holdout.py', 'rag_holdout_eval.py', 'rag_assistant.py', 'rag_library.py', 'rag_structure.py', 'rag_kiwix.py',
                   'rag_fusion_diag.py', 'rag_router.py', 'rag_tools.py')},
              'pipeline_config': {'expected_version': expected_version, 'lexical_fusion': bool(lexical_fusion),
                                  'compact_rerank': bool(compact_rerank), 'auto_route': bool(auto_route),
                                  'firewall_enabled': tool_runtime is not None, 'principal': principal},
              'answer_system': assistant.ANSWER_SYSTEM, 'expand_system': assistant.EXPAND_SYSTEM,
              'rerank_system': assistant.RERANK_SYSTEM, 'reader_config': reader.config,
              'limits': dataset['limits']}
    def save():
        report['gpu_calls'] = len(native.calls)
        report['calls_sha256'] = {n: digest_file(out/'calls'/n) for n in native.calls}
        (out/'collection.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    (out/'dataset.json').write_text(json.dumps(dataset, ensure_ascii=False, indent=2), encoding='utf-8'); save()
    try:
        write(ftp, MODE, b'fixed\n')
        cases = sorted(dataset['cases'], key=lambda c: digest(['s090-order-v1', c['id']]))
        arms = ['base', 'rag', 'oracle']
        for i, case in enumerate(cases):
            for condition in arms[i % 3:] + arms[:i % 3]:
                native.case_id, native.condition = case['id'], condition; start = len(native.calls)
                if condition == 'oracle':
                    result = oracle(native, case['question'], gold_hits(index, case), expected_version=expected_version)
                elif condition == 'rag':
                    rag_domain = None if auto_route else case['domain']
                    ask_kwargs = {}
                    if lexical_fusion: ask_kwargs['lexical_rerank'] = True
                    if compact_rerank: ask_kwargs['compact_rerank'] = True
                    if auto_route: ask_kwargs['auto_route'] = True
                    if tool_runtime is not None:
                        ask_kwargs['tool_runtime'] = tool_runtime
                        ask_kwargs['principal'] = principal
                    result = assistant.ask(native, index, case['question'], rag_domain, k=4,
                        rewrite=True, historical=False, max_tokens=512, kiwix=reader, rag=True,
                        rerank=True, verify_numbers=False, trace=True, **ask_kwargs)
                else:
                    result = assistant.ask(native, index, case['question'], case['domain'], k=4,
                        rewrite=True, historical=False, max_tokens=512, kiwix=reader, rag=False,
                        rerank=False, verify_numbers=False, trace=True)
                result.update(case_id=case['id'], condition=condition, call_files=native.calls[start:])
                name = case['id']+'-'+condition+'.json'; path = out/name
                path.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
                report['items'].append({'case_id': case['id'], 'condition': condition, 'file': name,
                                        'sha256': digest_file(path), 'finish_reason': result['finish_reason']})
                save(); print(case['id'], condition, result['finish_reason'], flush=True)
        report['postflight'] = identity(client, expected_version)
        report['index_sha256_after'] = digest_file(index); report['zim_sha256_after'] = digest_file(zim)
        if report['index_sha256_after'] != dataset['index_sha256'] or report['zim_sha256_after'] != dataset['zim_sha256']:
            raise ValueError('corpus changed during campaign')
        if any(digest_file(Path(__file__).with_name(n)) != sha for n, sha in report['software_sha256'].items()):
            raise ValueError('frozen evaluation software changed during campaign')
        report['boot_tsc'] = native.boot; report['complete'] = True
    finally:
        client.wait_idle()
        if fetch(ftp, MODE) not in (b'fixed\n', original): raise RuntimeError('selector modified externally')
        restore(ftp, MODE, original)
        report['restoration'] = 'verified' if fetch(ftp, MODE) == original else 'failed'
        save()


if __name__ == '__main__':
    import ftplib
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('index', 'zim', 'dataset', 'kiwix-config', 'native-receipt', 'key-file', 'out'):
        parser.add_argument('--'+name, type=Path, required=True)
    parser.add_argument('--expected-version', default='1.60')
    parser.add_argument('--lexical-fusion', action='store_true')
    parser.add_argument('--compact-rerank', action='store_true')
    parser.add_argument('--auto-route', action='store_true')
    parser.add_argument('--firewall-policy', type=Path)
    parser.add_argument('--principal', default='assistant')
    args = parser.parse_args()
    tool_runtime = None
    if args.firewall_policy:
        from pc.rag_tools import FirewallPolicy, FirewallToolRuntime
        tool_runtime = FirewallToolRuntime(FirewallPolicy.from_file(args.firewall_policy))
    client = ProfilerClient('http://192.168.137.2:8080', load_key(args.key_file), timeout=180)
    ftp = ftplib.FTP(); ftp.connect('192.168.137.2', 2121, timeout=20); ftp.login()
    try:
        collect(client, ftp, args.index, args.zim, read(args.dataset), load(args.kiwix_config),
                read(args.native_receipt)['effective_profile_sha256'], args.out,
                expected_version=args.expected_version, lexical_fusion=args.lexical_fusion,
                compact_rerank=args.compact_rerank, auto_route=args.auto_route,
                tool_runtime=tool_runtime, principal=args.principal)
    finally: ftp.quit()
