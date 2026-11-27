"""Restart gates reject reused processes, changed arithmetic and lost speed/answers."""
import copy
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pc.mtp_boot_eval import evaluate_launches, launch_receipt


class Tests(unittest.TestCase):
    def campaign(self, boots=(100, 200), mutate=None, gain=True):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            reference = root / 'reference'; reference.mkdir()
            shape = {'fmt': 6, 'rows': 128, 'cols': 4096, 'effective': [1, 1, 1, 1]}
            items = [{'file': mode+'.json', 'case': 'q', 'mode': mode} for mode in ('normal', 'fixed', 'fixed_serial')]
            collection = {'complete': True, 'restoration': 'verified', 'expected_version': '1.59', 'items': items}
            (reference/'collection.json').write_text(json.dumps(collection))
            original = {'messages': [{'role': 'user', 'content': 'frozen'}], 'sampling': {'max_tokens': 512},
                        'answer': 'same', 'finish_reason': 'stop', 'usage': {'completion_tokens': 10},
                        'spec_proposed_delta': 4, 'spec_kept_delta': 2, 'wall_seconds': 10.0}
            for item in items: (reference/item['file']).write_text(json.dumps(original))
            plan = {'expected_version': '1.60', 'minimum_launches': 2, 'maximum_over_159_wall_ratio': 1.05,
                    'stable_profile': [shape], 'reference_collection_sha256': hashlib.sha256((reference/'collection.json').read_bytes()).hexdigest()}
            launches = []
            for index, boot in enumerate(boots):
                launch = root/str(index); paired = launch/'paired'; paired.mkdir(parents=True); launches.append(launch)
                (launch/'math.jsonl').write_text('probe'); (launch/'ops.jsonl').write_text('ops')
                (paired/'collection.json').write_text(json.dumps(collection))
                for item in items:
                    row = copy.deepcopy(original)
                    row['swar_policy'] = {'boot_tsc': boot, 'profile_revision': 1, 'policy': 0,
                                          'shapes': [dict(copy.deepcopy(shape), profiled=True, timed=[index]*4)]}
                    if mutate: mutate(index, row)
                    (paired/item['file']).write_text(json.dumps(row))
            evaluated = {'status': 'PASS', 'performance': {'wall_seconds': {'fixed': 9.0 if gain else 11.0}}}
            with patch('pc.mtp_boot_eval.evaluate', return_value=evaluated):
                return evaluate_launches(launches, reference, plan)

    def test_distinct_launches_same_effective_profile_pass(self):
        self.assertEqual(self.campaign()['status'], 'PASS')

    def test_one_launch_is_pending(self):
        self.assertEqual(self.campaign((100,))['status'], 'PENDING_SECOND_LAUNCH')

    def test_same_process_reused_rejected(self):
        with self.assertRaises(ValueError): self.campaign((100, 100))

    def test_changed_effective_topology_rejected(self):
        def change(index, row): row['swar_policy']['shapes'][0]['effective'][0] = 2
        with self.assertRaises(ValueError): self.campaign(mutate=change)

    def test_timed_policy_cannot_masquerade_as_stable(self):
        def change(index, row): row['swar_policy']['policy'] = 1
        with self.assertRaises(ValueError): self.campaign(mutate=change)

    def test_changed_answer_does_not_pass(self):
        def change(index, row): row['answer'] = 'changed'
        self.assertEqual(self.campaign(mutate=change)['status'], 'NOT_VALIDATED')

    def test_lost_159_speed_does_not_pass(self):
        self.assertEqual(self.campaign(gain=False)['status'], 'NOT_VALIDATED')

    def test_changed_inputs_rejected(self):
        def change(index, row): row['messages'][0]['content'] = 'different'
        with self.assertRaises(ValueError): self.campaign(mutate=change)

    def test_uncovered_shape_rejected(self):
        def change(index, row): row['swar_policy']['shapes'][0]['profiled'] = False
        with self.assertRaises(ValueError): self.campaign(mutate=change)


if __name__ == '__main__': unittest.main()
