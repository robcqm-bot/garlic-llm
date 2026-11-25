import copy
import json
from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc.collect_kv_fs_observer import parse_log,validate

SERIAL=dict(schema_version=1,kind='kv_fs_syscall_probe',io_passed=True,completed_mask=1022,failed_step=0,
            error_code=0,cleanup_error=0,payload_bytes=4096,atomicity_verified=False,durability_verified=False)


def observation():
    return dict(schema_version=1,kind='kv_fs_concurrent_observation',backend='posix_rename',payload_bytes=65536,rounds=128,
                replacements=128,reads=260,during_writer=259,transitions=128,last_epoch=128,missing=0,
                invalid=0,backwards=0,failed_step=0,error_code=0,cleanup_error=0,negative_control=False,
                observation_passed=True,durability_verified=False)


def log(control=None,normal=None):
    control=control or dict(observation(),rounds=2,replacements=2,reads=5,during_writer=4,
                           transitions=2,last_epoch=2,missing=1,negative_control=True,observation_passed=False)
    return ('private boot metadata\nkv fs probe: '+json.dumps(SERIAL)+'\nkv fs observation control: '+
            json.dumps(control)+'\nkv fs observation: '+json.dumps(normal or observation())+'\n').encode()


class ObserverReceiptTests(unittest.TestCase):
    def test_finite_success_never_promotes_power_loss_capability(self):
        result=parse_log(log());self.assertTrue(result['bounded_observation_passed'])
        self.assertFalse(result['durability_verified']);self.assertFalse(result['capabilities_promoted'])
        self.assertNotIn('private boot metadata',json.dumps(result))

    def test_failed_calibration_and_real_anomalies_remain_failures(self):
        control=dict(observation(),rounds=2,replacements=2,reads=3,during_writer=2,transitions=2,
                     last_epoch=2,negative_control=True,observation_passed=False)
        self.assertFalse(parse_log(log(control=control))['bounded_observation_passed'])
        for patch in [dict(missing=1),dict(invalid=1),dict(backwards=1),dict(error_code=5,failed_step=10),dict(cleanup_error=5),dict(during_writer=0)]:
            with self.subTest(patch=patch):
                report=dict(observation(),**patch);report['observation_passed']=False
                self.assertFalse(parse_log(log(normal=report))['bounded_observation_passed'])

    def test_forged_verdict_types_and_oversized_counters_are_refused(self):
        for patch in [dict(durability_verified=True),dict(reads=True),dict(rounds=129),dict(replacements=129),
                      dict(last_epoch=129),dict(transitions=129),dict(missing=300),dict(extra='private'),
                      dict(negative_control=True),dict(observation_passed=False),dict(backend='windows_movefileex'),dict(backend='windows_posix_rename')]:
            with self.subTest(patch=patch),self.assertRaises(ValueError):validate(dict(observation(),**patch))

    def test_duplicate_missing_and_malformed_reports_are_refused(self):
        for raw in [b'none',log()+b'kv fs observation: '+json.dumps(observation()).encode(),
                    log().replace(b'"reads": 260',b'"reads": 260,"reads": 260'),b'x'*(2*1024*1024+1)]:
            with self.assertRaises(ValueError):parse_log(raw)


if __name__=='__main__':unittest.main()
