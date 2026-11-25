import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc import kv_fs_recovery_campaign as c

ID='0123456789abcdef0123456789abcdef'


def native(boundary=4,action='prepare'):
    prepared=action=='prepare'
    return dict(schema_version=1,kind='kv_fs_recovery_boundary',backend='posix',action=action,
                run_id=ID,boundary=boundary,payload_bytes=4096,
                completed_mask=sum(1<<s for s in c.order(boundary)) if prepared else 0,
                baseline_synced=prepared,current_state=1 if boundary<3 else 2,next_state=2 if boundary<3 else 0,
                failed_step=0,error_code=0,observation_passed=True,durability_verified=False)


def capture(value,plan):
    return c.parse_log(b'private boot data\n[1.0] kv fs recovery: '+json.dumps(value).encode()+b'\n',plan)


class RecoveryCampaignTests(unittest.TestCase):
    def test_record_vector_flags_and_strict_plan_identity(self):
        self.assertEqual(hashlib.sha256(c.record(ID,4,1)).hexdigest(),'42c0b9bd3ea21c54b74faf42181f80602bffe943e56957fe1ce828e5ee42e49a')
        p=c.plan(ID,4);self.assertEqual(c.checked_plan(p),p)
        self.assertEqual(bytes.fromhex(p['flags']['prepare']),('P'+ID+'41').encode())
        for run,boundary,epoch in [('bad',4,1),(ID,True,1),(ID,4,2)]:
            with self.assertRaises(ValueError):c.record(run,boundary,epoch)
        for key,value in [('directory','/data/other'),('payload_bytes',8192),('schema_version',True)]:
            changed=dict(p,**{key:value})
            with self.assertRaises(ValueError):c.checked_plan(changed)

    def test_all_boundaries_and_operator_events_never_promote_durability(self):
        for b in range(1,5):
            p=c.plan(ID,b);before=capture(native(b),p);after=capture(native(b,'verify'),p)
            for event in c.RESTARTS:
                result=c.compare(before,after,p,event)
                self.assertTrue(result['recovery_consistent']);self.assertFalse(result['durability_verified'])
                self.assertFalse(result['restart_independently_verified']);self.assertFalse(result['capabilities_promoted'])
                self.assertNotIn('private boot data',json.dumps(result))
            with self.assertRaises(ValueError):c.compare(before,before,p,'app_relaunch')
            with self.assertRaises(ValueError):c.compare(before,after,c.plan('1'*32,b),'app_relaunch')

    def test_recovery_expectations_preserve_real_failures(self):
        accepted={1:{(1,0),(1,1),(1,2),(1,3)},2:{(1,0),(1,2)},
                  3:{(1,0),(1,2),(2,0),(2,2)},4:{(2,0)}}
        for b in range(1,5):
            p=c.plan(ID,b);prepared=capture(native(b),p)
            for current in range(4):
                for next_state in range(4):
                    value=native(b,'verify');value.update(current_state=current,next_state=next_state,
                        observation_passed=(current,next_state) in accepted[b])
                    result=c.compare(prepared,capture(value,p),p,'app_relaunch')
                    self.assertEqual(result['recovery_consistent'],value['observation_passed'])
        value=native(4,'verify');value.update(current_state=4,failed_step=12,error_code=5,observation_passed=False)
        self.assertFalse(c.validate(value,c.plan(ID,4))['observation_passed'])

    def test_fault_progress_and_forged_schema_are_refused(self):
        for b in range(1,5):
            p=c.plan(ID,b);sequence=c.order(b)
            for i,step in enumerate(sequence):
                value=native(b);value.update(completed_mask=sum(1<<s for s in sequence[:i]),baseline_synced=5 in sequence[:i],
                    current_state=5,next_state=5,failed_step=step,error_code=5,observation_passed=False)
                self.assertFalse(c.validate(value,p)['observation_passed'])
        p=c.plan(ID,4)
        for patch in [dict(schema_version=True),dict(backend='windows_crt'),dict(run_id='1'*32),dict(boundary=3),
                      dict(durability_verified=True),dict(observation_passed=False),dict(error_code=5),dict(current_state=1),
                      dict(completed_mask=0),dict(baseline_synced=False),dict(current_state=True),dict(extra='unknown')]:
            with self.subTest(patch=patch),self.assertRaises(ValueError):c.validate(dict(native(),**patch),p)
        raw=b'kv fs recovery: '+json.dumps(native()).encode()
        for bad in [b'no record',raw+b'\n'+raw,raw.replace(b'"boundary": 4',b'"boundary": 4,"boundary": 4'),b'x'*(2*1024*1024+1)]:
            with self.assertRaises(ValueError):c.parse_log(bad,p)

    def test_cli_plan_and_capture_refuse_overwrite(self):
        root=Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as temp:
            d=Path(temp)/'plan';cmd=[sys.executable,str(root/'pc/kv_fs_recovery_campaign.py')]
            r=subprocess.run(cmd+['plan','--run-id',ID,'--boundary','4','--out-dir',str(d)],capture_output=True)
            self.assertEqual(r.returncode,0,r.stderr)
            self.assertEqual((d/'prepare.flag').read_bytes(),('P'+ID+'41').encode())
            self.assertEqual((d/'verify.flag').read_bytes(),('V'+ID+'41').encode())
            duplicate=subprocess.run(cmd+['plan','--run-id',ID,'--boundary','4','--out-dir',str(d)],capture_output=True)
            self.assertNotEqual(duplicate.returncode,0)
            log=Path(temp)/'boot.txt';log.write_bytes(b'kv fs recovery: '+json.dumps(native()).encode())
            out=Path(temp)/'receipt.json';args=['capture','--plan',str(d/'plan.json'),'--log-file',str(log),'--out',str(out)]
            r=subprocess.run(cmd+args,capture_output=True);self.assertEqual(r.returncode,0,r.stderr)
            initial=out.read_bytes();r=subprocess.run(cmd+args,capture_output=True)
            self.assertNotEqual(r.returncode,0);self.assertEqual(out.read_bytes(),initial)


if __name__=='__main__':unittest.main()
