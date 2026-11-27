import hashlib
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pc import rag_holdout as h
from pc import rag_assistant as a
from pc.mtp_boot_eval import policy_signature


class Client:
    def __init__(self, fail=False): self.calls = []; self.count = 0; self.fail = fail
    def wait_idle(self): pass
    def get_json(self, path):
        return {'/openapi.json': {'info': {'version': '1.60'}}, '/health': {'api_job_state': 'idle'},
                '/v1/models': {'data': [{'id': 'Qwen3.5-9B'}]}, '/v1/lora': {'active': None},
                '/v1/stats': {'metrics': {'bench_mode_fixed': {'count': self.count}}}}[path]
    def post_json(self, path, payload):
        self.calls.append(payload)
        if self.fail: raise RuntimeError('injected failure, no retries')
        self.count += 1
        system = payload['messages'][0]['content']
        text = json.dumps({'es': ['dato'], 'en': ['fact']}) if system == a.EXPAND_SYSTEM else ('{"selected":[1]}' if system == a.RERANK_SYSTEM else 'answer [S1]')
        return {'choices': [{'finish_reason': 'stop', 'message': {'content': text}}], 'usage': {'completion_tokens': 5}}


class Reader:
    config = {}
    def verify(self): pass


class Tests(unittest.TestCase):
    def exercise(self, fail=False, bad_corpus=False):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); index = root/'index.sqlite'; zim = root/'fixture.zim'; zim.write_bytes(b'frozen archive')
            c = sqlite3.connect(index)
            c.executescript('CREATE TABLE sources(id TEXT,metadata TEXT); CREATE TABLE chunks(key TEXT,source TEXT,locator TEXT,url TEXT,text TEXT,structure TEXT);')
            c.execute('INSERT INTO sources VALUES(?,?)', ('book', json.dumps({'title': 'Fixture book'})))
            c.execute('INSERT INTO chunks VALUES(?,?,?,?,?,?)', ('K1', 'book', 'p:1', 'https://example.org', 'Original gold passage, not a rubric.', '{}'))
            c.commit(); c.close()
            case = {'id': 'q', 'domain': 'science', 'question': 'What fact?', 'answerable': True,
                    'gold': {'K1': hashlib.sha256(b'Original gold passage, not a rubric.').hexdigest()},
                    'facts': {'f': 'RUBRIC_MUST_NOT_LEAK'}}
            dataset = {'schema_version': 1, 'cases': [case], 'index_sha256': h.digest_file(index),
                       'zim_sha256': 'bad' if bad_corpus else h.digest_file(zim), 'limits': []}
            hit = h.gold_hits(index, case)[0]
            policy = {'policy': 0, 'profile_revision': 1, 'boot_tsc': 100,
                      'shapes': [{'fmt': 6, 'rows': 128, 'cols': 4096, 'effective': [1]*4, 'profiled': True}]}
            expected = hashlib.sha256(json.dumps(policy_signature(policy)).encode()).hexdigest()
            state = {'selector': b'previous-mode\r\n'}; client = Client(fail)
            def fetch(ftp, path): return json.dumps(policy).encode() if path.endswith('garlic_swar_policy.json') else state['selector']
            def assign(ftp, path, data): state['selector'] = data
            def fused(index, queries, domain, k, historical, kiwix=None, trace=None):
                if trace is not None: trace.append({'query': queries[0], 'backend': 'fixture', 'hits': [hit]})
                return [hit]
            with patch.object(h, 'fetch', side_effect=fetch), patch.object(h, 'write', side_effect=assign), patch.object(h, 'restore', side_effect=assign), patch.object(a, 'fused', side_effect=fused):
                if fail or bad_corpus:
                    with self.assertRaises((RuntimeError, ValueError)):
                        h.collect(client, None, index, zim, dataset, Reader(), expected, root/'out')
                else: h.collect(client, None, index, zim, dataset, Reader(), expected, root/'out')
            self.assertEqual(state['selector'], b'previous-mode\r\n')
            self.assertNotIn('RUBRIC_MUST_NOT_LEAK', json.dumps(client.calls))
            if bad_corpus:
                self.assertFalse((root/'out').exists()); self.assertEqual(client.calls, []); return
            report = h.read(root/'out/collection.json')
            self.assertEqual(report['complete'], not fail); self.assertEqual(report['restoration'], 'verified')
            if fail:
                self.assertEqual(len(client.calls), 1); return
            self.assertEqual(report['gpu_calls'], 5)
            self.assertEqual({i['condition'] for i in report['items']}, {'base', 'rag', 'oracle'})
            base, rag, oracle = [h.read(root/'out'/('q-'+arm+'.json')) for arm in ('base', 'rag', 'oracle')]
            self.assertEqual(base['messages'][0], rag['messages'][0]); self.assertEqual(rag['messages'], oracle['messages'])
            self.assertNotIn('Original gold passage', base['messages'][-1]['content'])
            self.assertEqual(rag['retrieval_trace']['provided_keys'], ['K1'])

    def test_three_arms_same_policy_no_gold_rubric_leak(self): self.exercise()
    def test_failed_request_restores_exact_selector_without_retry(self): self.exercise(fail=True)
    def test_changed_archive_rejected_before_gpu_or_mutation(self): self.exercise(bad_corpus=True)
    def test_trace_does_not_change_answer_payload(self):
        from rag_assistant_test import Client as PlainClient, HIT
        x, y = PlainClient(), PlainClient()
        with patch.object(a, 'search', return_value=[HIT]):
            before = a.ask(x, 'unused', 'Question', rewrite=False)
            after = a.ask(y, 'unused', 'Question', rewrite=False, trace=True)
        self.assertEqual(x.calls, y.calls); self.assertEqual(before['answer'], after['answer'])
        self.assertEqual(after['retrieval_trace']['fused_candidates'][0]['key'], HIT['key'])
        self.assertEqual(len(after['retrieval_trace']['batches']), 1)

    def test_process_change_retains_raw_calls_and_stops(self):
        with tempfile.TemporaryDirectory() as temporary:
            policy = {'policy': 0, 'profile_revision': 1, 'boot_tsc': 100,
                      'shapes': [{'fmt': 6, 'rows': 128, 'cols': 4096, 'effective': [1]*4, 'profiled': True}]}
            expected = hashlib.sha256(json.dumps(policy_signature(policy)).encode()).hexdigest()
            other = dict(policy, boot_tsc=200)
            recorder = h.Recorder(Client(), None, temporary, expected)
            payload = {'messages': [{'role': 'system', 'content': a.ANSWER_SYSTEM}]}
            with patch.object(h, 'fetch', side_effect=[json.dumps(policy).encode(), json.dumps(other).encode()]):
                recorder.post_json('/v1/chat/completions', payload)
                with self.assertRaises(ValueError): recorder.post_json('/v1/chat/completions', payload)
            self.assertEqual(recorder.calls, ['0001.json', '0002.json'])
            self.assertTrue((Path(temporary)/'0002.json').exists())

    def test_nonproduction_numeric_policy_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            policy = {'policy': 1, 'profile_revision': 1, 'boot_tsc': 100,
                      'shapes': [{'fmt': 6, 'rows': 128, 'cols': 4096, 'effective': [1]*4, 'profiled': True}]}
            expected = hashlib.sha256(json.dumps(policy_signature(policy)).encode()).hexdigest()
            recorder = h.Recorder(Client(), None, temporary, expected)
            with patch.object(h, 'fetch', return_value=json.dumps(policy).encode()):
                with self.assertRaises(ValueError):
                    recorder.post_json('/v1/chat/completions', {'messages': [{'role': 'system', 'content': a.ANSWER_SYSTEM}]})
            self.assertTrue((Path(temporary)/'0001.json').exists())


if __name__ == '__main__': unittest.main()
