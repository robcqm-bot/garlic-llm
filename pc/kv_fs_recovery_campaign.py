"""Plan and collect disposable native restart records; never operate console power."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import secrets
import struct
import sys

ROOT=Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:sys.path.insert(0,str(ROOT))
from pc.collect_kv_fs_probe import MAX_LOG_BYTES,fetch_log
from pc.collect_kv_fs_observer import unique

FIELDS={'schema_version','kind','backend','action','run_id','boundary','payload_bytes',
        'completed_mask','baseline_synced','current_state','next_state','failed_step',
        'error_code','observation_passed','durability_verified'}
RESTARTS=['unspecified','app_relaunch','console_restart','unclean_restart']


def valid_id(value):
    return isinstance(value,str) and re.fullmatch('[0-9a-f]{32}',value) is not None


def record(run_id,boundary,epoch):
    if not valid_id(run_id) or type(boundary) is not int or boundary not in range(1,5) or type(epoch) is not int or epoch not in (0,1):
        raise ValueError('invalid record identity')
    token=bytes.fromhex(run_id);data=bytearray(4096);data[:4]=b'KVRP'
    struct.pack_into('<III',data,4,1,boundary,epoch);data[16:32]=token
    for i in range(64,len(data)):data[i]=((i*37+epoch*113+boundary*19)^token[i%16]^(i>>7))&255
    data[32:64]=hashlib.sha256(data[:32]+data[64:]).digest();return bytes(data)


def plan(run_id,boundary):
    old=record(run_id,boundary,0);new=record(run_id,boundary,1)
    return dict(schema_version=1,kind='kv_fs_recovery_plan',run_id=run_id,boundary=boundary,
                payload_bytes=4096,directory=f'/data/garlic-kv-recovery-{run_id}-{boundary}',
                expected_records={'old':hashlib.sha256(old).hexdigest(),'new':hashlib.sha256(new).hexdigest()},
                flags={action:(code+run_id+str(boundary)+'1').encode().hex() for action,code in [('prepare','P'),('verify','V')]})


def canonical_hash(value):
    return hashlib.sha256(json.dumps(value,sort_keys=True,separators=(',',':')).encode()).hexdigest()


def load(path):
    with Path(path).open(encoding='utf-8') as f:return json.load(f,object_pairs_hook=unique)


def checked_plan(value):
    if not isinstance(value,dict) or type(value.get('schema_version')) is not int:raise ValueError('invalid plan')
    expected=plan(value.get('run_id'),value.get('boundary'))
    if value!=expected:raise ValueError('plan geometry/records changed')
    return value


def order(boundary):
    return [1,2,3,4,5,6]+([7] if boundary>=2 else [])+([8] if boundary>=3 else [])+([9] if boundary>=4 else [])+[10,11]


def verify_verdict(boundary,current,next_state):
    current_ok=current==1 if boundary<3 else current in (1,2) if boundary==3 else current==2
    next_ok=next_state in (0,1,2,3) if boundary==1 else next_state in (0,2) if boundary<4 else next_state==0
    return current_ok and next_ok


def validate(native,expected):
    checked_plan(expected)
    if not isinstance(native,dict) or set(native)!=FIELDS:raise ValueError('unexpected boundary schema')
    if native['kind']!='kv_fs_recovery_boundary' or native['backend']!='posix' or native['action'] not in ('prepare','verify'):
        raise ValueError('native POSIX prepare/verify required')
    for key in ['schema_version','boundary','payload_bytes','completed_mask','current_state','next_state','failed_step','error_code']:
        if type(native[key]) is not int or not 0<=native[key]<=0x7fffffff:raise ValueError('invalid integer')
    for key in ['baseline_synced','observation_passed']:
        if type(native[key]) is not bool:raise ValueError('invalid boolean')
    if native['durability_verified'] is not False:raise ValueError('unsupported durability claim')
    if native['schema_version']!=1 or native['payload_bytes']!=4096 or native['run_id']!=expected['run_id'] or native['boundary']!=expected['boundary']:
        raise ValueError('wrong run/geometry')
    if native['current_state'] not in range(6) or native['next_state'] not in range(6):raise ValueError('invalid record state')
    error=native['error_code'];step=native['failed_step'];mask=native['completed_mask'];b=native['boundary']
    if bool(step)!=bool(error):raise ValueError('inconsistent failure frontier')
    if native['action']=='prepare':
        sequence=order(b)
        if error:
            if step not in sequence:raise ValueError('invalid prepare failure step')
            completed=sequence[:sequence.index(step)]
        else:completed=sequence
        if mask!=sum(1<<s for s in completed) or native['baseline_synced']!=(5 in completed):raise ValueError('invalid prepare progress')
        if error and (native['current_state'],native['next_state'])!=(5,5):raise ValueError('failed prepare cannot claim observed states')
        passed=not error
        if passed and (native['current_state'],native['next_state'])!=((1,2) if b<3 else (2,0)):
            raise ValueError('invalid prepared record state')
    else:
        if mask or native['baseline_synced'] or (error and step!=12):raise ValueError('verification may not claim prepare writes')
        if error and 4 not in (native['current_state'],native['next_state']):raise ValueError('read error without I/O state')
        if not error and any(native[k] in (4,5) for k in ('current_state','next_state')):raise ValueError('unobserved verification state')
        passed=not error and verify_verdict(b,native['current_state'],native['next_state'])
    if native['observation_passed']!=passed:raise ValueError('forged observation verdict')
    return native


def parse_log(raw,expected):
    if len(raw)>MAX_LOG_BYTES:raise ValueError('boot log exceeds bound')
    reports=[]
    for line in raw.decode('utf-8',errors='replace').splitlines():
        prefix='kv fs recovery: '
        if prefix in line:
            payload=line.split(prefix,1)[1]
            if payload.startswith('{'):reports.append(validate(json.loads(payload,object_pairs_hook=unique),expected))
    if len(reports)!=1:raise ValueError('need exactly one boundary record')
    return dict(schema_version=1,kind='kv_fs_recovery_capture',plan_sha256=canonical_hash(expected),native=reports[0])


def compare(prepared,verified,expected,restart_kind):
    if restart_kind not in RESTARTS:raise ValueError('unknown operator event')
    for captured,action in [(prepared,'prepare'),(verified,'verify')]:
        if not isinstance(captured,dict) or set(captured)!={'schema_version','kind','plan_sha256','native'} or type(captured['schema_version']) is not int or captured['schema_version']!=1 or captured['kind']!='kv_fs_recovery_capture':
            raise ValueError('invalid capture envelope')
        if captured['plan_sha256']!=canonical_hash(checked_plan(expected)):raise ValueError('mismatched plan capture')
        validate(captured['native'],expected)
        if captured['native']['action']!=action:raise ValueError('need distinct prepare/verify actions')
    consistent=prepared['native']['observation_passed'] and verified['native']['observation_passed']
    return dict(schema_version=1,kind='kv_fs_restart_observation',plan=expected,prepare=prepared['native'],
                verify=verified['native'],recovery_consistent=consistent,operator_reported_restart_kind=restart_kind,
                restart_independently_verified=False,durability_verified=False,capabilities_promoted=False,
                kv_durability_gate='PENDING_HARDWARE')


def save(path,value):
    path=Path(path);path.parent.mkdir(parents=True,exist_ok=True)
    with path.open('x',encoding='utf-8') as f:json.dump(value,f,indent=2);f.write('\n')


def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='command',required=True)
    pp=sub.add_parser('plan');pp.add_argument('--boundary',type=int,choices=range(1,5),required=True)
    pp.add_argument('--run-id');pp.add_argument('--out-dir',type=Path,required=True)
    cap=sub.add_parser('capture');cap.add_argument('--plan',type=Path,required=True)
    src=cap.add_mutually_exclusive_group(required=True);src.add_argument('--log-file',type=Path);src.add_argument('--ftp-host')
    cap.add_argument('--ftp-port',type=int,default=2121);cap.add_argument('--4b',dest='four_b',action='store_true');cap.add_argument('--out',type=Path,required=True)
    cmp=sub.add_parser('compare');cmp.add_argument('--plan',type=Path,required=True)
    cmp.add_argument('--prepare',type=Path,required=True);cmp.add_argument('--verify',type=Path,required=True)
    cmp.add_argument('--restart-kind',choices=RESTARTS,default='unspecified');cmp.add_argument('--out',type=Path,required=True)
    a=p.parse_args()
    if a.command=='plan':
        value=plan(a.run_id or secrets.token_hex(16),a.boundary);a.out_dir.mkdir(parents=True,exist_ok=False)
        save(a.out_dir/'plan.json',value)
        for action in ('prepare','verify'):(a.out_dir/f'{action}.flag').write_bytes(bytes.fromhex(value['flags'][action]))
        print(json.dumps({'run_id':value['run_id'],'boundary':a.boundary,'console_writes':False}));return 0
    if a.out.exists():raise FileExistsError('preserve existing evidence')
    expected=checked_plan(load(a.plan))
    if a.command=='capture':
        if a.log_file:
            with a.log_file.open('rb') as f:raw=f.read(MAX_LOG_BYTES+1)
        else:raw=fetch_log(a.ftp_host,a.ftp_port,a.four_b)
        result=parse_log(raw,expected);passed=result['native']['observation_passed']
    else:result=compare(load(a.prepare),load(a.verify),expected,a.restart_kind);passed=result['recovery_consistent']
    save(a.out,result);print(json.dumps({'observation_passed':passed,'durability_verified':False}));return 0 if passed else 1


if __name__=='__main__':raise SystemExit(main())
