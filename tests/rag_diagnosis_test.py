"""Diagnostic evidence must fail closed and restore the PS4 selector on failures."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pc import rag_decode_compare as modes
from pc.tokenizer_parity import input_ids


class Client:
    def __init__(self, state, fail=False, model='Qwen3.5-9B'):
        self.state, self.fail, self.model, self.count = state, fail, model, {}
    def wait_idle(self): pass
    def get_json(self, path):
        if path == '/v1/models': return {'data': [{'id': self.model}]}
        if path == '/v1/lora': return {'active': None}
        return {'metrics': {k: {'count': v} for k, v in self.count.items()}}
    def post_json(self, path, body):
        if self.fail: raise RuntimeError('injected request failure')
        mode = self.state['value'].decode().strip()
        key = 'bench_mode_' + mode
        self.count[key] = self.count.get(key, 0) + 1
        return {'choices': [{'message': {'content': 'Z'}, 'finish_reason': 'length'}]}


class Tests(unittest.TestCase):
    def policy_collection(self, wrong=False):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp)/'source'; source.mkdir()
            state = {'value': None}
            class VersionedClient(Client):
                def get_json(self, path):
                    if path == '/openapi.json': return {'info': {'version': '1.60'}}
                    return super().get_json(path)
            client = VersionedClient(state)
            policy = {'profile_revision': 1, 'boot_tsc': 100, 'policy': 1 if wrong else 0,
                      'shapes': [{'profiled': True, 'rows': 128*(i+1)} for i in range(9)]}
            def fetch(ftp, path):
                return json.dumps(policy).encode() if path.endswith('garlic_swar_policy.json') else state['value']
            def assign(ftp, path, value): state['value'] = value
            with patch.object(modes, 'fetch', side_effect=fetch), patch.object(modes, 'write', side_effect=assign), patch.object(modes, 'restore', side_effect=assign):
                args = (client, None, source, Path(tmp)/'out', [{'role': 'user', 'content': 'test'}])
                if wrong:
                    with self.assertRaises(ValueError): modes.run(*args, modes=('normal',), expected_version='1.60')
                else:
                    modes.run(*args, modes=('normal',), expected_version='1.60')
                    row = json.loads((Path(tmp)/'out/reference_first-normal.json').read_text())
                    self.assertEqual(row['swar_policy'], policy)
            self.assertIsNone(state['value'])
            report = json.loads((Path(tmp)/'out/collection.json').read_text())
            self.assertEqual(report['restoration'], 'verified')
            self.assertEqual(report['complete'], not wrong)
    def test_160_policy_receipt_saved(self): self.policy_collection()
    def test_160_wrong_policy_restores_selector(self): self.policy_collection(wrong=True)
    def exercise(self, original, fail=False, model='Qwen3.5-9B'):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'source'; source.mkdir()
            state = {'value': original}; client = Client(state, fail, model)
            def assign(ftp, name, value): state['value'] = value
            with patch.object(modes, 'fetch', side_effect=lambda *a: state['value']), patch.object(modes, 'write', side_effect=assign), patch.object(modes, 'restore', side_effect=assign):
                if fail or model != 'Qwen3.5-9B':
                    with self.assertRaises((RuntimeError, ValueError)):
                        modes.run(client, None, source, Path(tmp) / 'out', [{'role': 'user', 'content': 'test'}])
                else:
                    modes.run(client, None, source, Path(tmp) / 'out', [{'role': 'user', 'content': 'test'}])
                report = json.loads((Path(tmp) / 'out/collection.json').read_text())
            self.assertEqual(state['value'], original)
            self.assertEqual(report['restoration'], 'verified')
            self.assertEqual(report['complete'], not fail and model == 'Qwen3.5-9B')
    def test_absent_selector_restored(self): self.exercise(None)
    def test_exact_original_restored_after_error(self): self.exercise(b'custom-original\r\n', fail=True)
    def test_wrong_model_rejected(self): self.exercise(None, model='other')
    def test_unknown_mode_rejected_before_mutation(self):
        with patch.object(modes,'fetch') as fetch:
            with self.assertRaises(ValueError): modes.run(None,None,None,None,[],modes=('bad',))
            fetch.assert_not_called()
    def test_wrong_version_rejected_before_mutation(self):
        with patch.object(modes,'fetch') as fetch:
            with self.assertRaises(ValueError): modes.run(Client({}),None,None,None,[],expected_version='1.57')
            fetch.assert_not_called()
    def test_tokenizer_return_shapes(self):
        self.assertEqual(input_ids({'input_ids': [[1, 2]]}), [1, 2])
        self.assertEqual(input_ids([1, 2]), [1, 2])
    def test_reference_q4_row_block_order(self):
        import numpy as np
        from pc.qwen35_quant_reference import Weights
        # Two different blocks expose the incorrect all-low/all-high row ordering.
        w = Weights.__new__(Weights)
        w.blob = np.array([0x91]*16 + [0xA2]*16 + list(np.array([2., 3.], dtype='<f2').tobytes()), dtype=np.uint8)
        w.t = {'x': (0, 36, 1, 64, 0, 4)}
        expected = [-14.]*16 + [2.]*16 + [-18.]*16 + [6.]*16
        np.testing.assert_array_equal(w.rows('x', 0, 1)[0], expected)
    def test_reference_swar_unaligned_row_slice(self):
        import numpy as np
        from pc.qwen35_quant_reference import Weights
        from pc.swar_weights import to_q4s, to_q3s
        for fmt, bits, pack in [(6, 4, to_q4s), (8, 3, to_q3s)]:
            q = (np.arange(256*64).reshape(256,64) % (1 << bits)).astype(np.uint8)
            scales = np.full((256,2), 0.5, dtype=np.float16)
            words, ds = pack(q, scales)
            w = Weights.__new__(Weights); w.blob = np.frombuffer(bytes(words)+bytes(ds), dtype=np.uint8)
            w.t = {'x': (0, len(w.blob), 256, 64, len(words), fmt)}
            np.testing.assert_array_equal(w.rows('x', 127, 130), (q[127:130].astype(np.float32)-(1 << (bits-1)))*0.5)


if __name__ == '__main__': unittest.main()
