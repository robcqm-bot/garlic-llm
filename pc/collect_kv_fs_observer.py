"""Read bounded native concurrent-FS evidence, never promote power-loss durability."""
from __future__ import annotations
import argparse
import datetime
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:sys.path.insert(0,str(ROOT))
from pc.collect_kv_fs_probe import MAX_LOG_BYTES, fetch_log, parse_log as syscall_log

FIELDS={"schema_version","kind","backend","payload_bytes","rounds","replacements","reads","during_writer",
        "transitions","last_epoch","missing","invalid","backwards","failed_step","error_code","cleanup_error",
        "negative_control","observation_passed","durability_verified"}


def unique(pairs):
    result={}
    for key,value in pairs:
        if key in result:raise ValueError("duplicate observer field")
        result[key]=value
    return result


def validate(report):
    if not isinstance(report,dict) or set(report)!=FIELDS:raise ValueError("unexpected observer schema")
    for key in FIELDS-{"kind","backend","negative_control","observation_passed","durability_verified"}:
        if type(report[key]) is not int or not 0<=report[key]<=0x7fffffff:raise ValueError("invalid integer field")
    for key in ["negative_control","observation_passed"]:
        if type(report[key]) is not bool:raise ValueError("invalid boolean field")
    if report["schema_version"]!=1 or report["kind"]!="kv_fs_concurrent_observation" or report["payload_bytes"]!=65536:
        raise ValueError("unsupported observer version/geometry")
    if report["durability_verified"] is not False:raise ValueError("unsupported durability claim")
    if not 0<=report["failed_step"]<=13 or bool(report["failed_step"])!=bool(report["error_code"]):
        raise ValueError("inconsistent failure frontier")
    if report["backend"]!="posix_rename":raise ValueError("native receipt requires POSIX rename, not host replacement")
    rounds=report["rounds"];reads=report["reads"]
    if not 2<=rounds<=128 or reads>4096 or report["replacements"]>rounds or report["during_writer"]>reads:
        raise ValueError("invalid bounded counters")
    if report["transitions"]>report["replacements"] or report["last_epoch"]>report["replacements"]:
        raise ValueError("epoch counters exceed publication")
    if sum(report[k] for k in ["missing","invalid","backwards"])>reads:raise ValueError("invalid observation counts")
    passed=(not report["negative_control"] and not report["error_code"] and not report["cleanup_error"] and
            report["replacements"]==rounds and report["during_writer"]>=rounds and report["transitions"]>=2 and
            report["last_epoch"]==rounds and not any(report[k] for k in ["missing","invalid","backwards"]))
    if report["observation_passed"]!=passed:raise ValueError("inconsistent observation verdict")
    return report


def parse_log(raw):
    if len(raw)>MAX_LOG_BYTES:raise ValueError("boot log exceeds cap")
    serial=syscall_log(raw);found={"control":[],"observation":[]}
    for line in raw.decode("utf-8",errors="replace").splitlines():
        for key,prefix in [("control","kv fs observation control: "),("observation","kv fs observation: ")]:
            if prefix in line:
                found[key].append(validate(json.loads(line.split(prefix,1)[1],object_pairs_hook=unique)))
    if any(len(v)!=1 for v in found.values()):raise ValueError("need exactly one control and observation")
    control=found["control"][0];observation=found["observation"][0]
    if not control["negative_control"] or control["rounds"]!=2 or observation["negative_control"] or observation["rounds"]!=128:
        raise ValueError("unexpected control/production rounds")
    calibrated=(control["missing"]>0 and control["replacements"]==2 and not control["error_code"] and not control["cleanup_error"])
    passed=serial["native"]["io_passed"] and calibrated and observation["observation_passed"]
    return {"schema_version":1,"kind":"kv_fs_concurrent_receipt","syscall_probe":serial["native"],
            "control":control,"observation":observation,"control_detected_gap":calibrated,
            "bounded_observation_passed":passed,"durability_verified":False,
            "kv_durability_gate":"PENDING_HARDWARE","capabilities_promoted":False}


def main():
    p=argparse.ArgumentParser(description=__doc__);src=p.add_mutually_exclusive_group(required=True)
    src.add_argument('--log-file',type=Path);src.add_argument('--ftp-host');p.add_argument('--ftp-port',type=int,default=2121)
    p.add_argument('--4b',dest='four_b',action='store_true');p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    if args.out.exists():raise FileExistsError('preserve existing evidence')
    if args.log_file:
        with args.log_file.open('rb') as f:raw=f.read(MAX_LOG_BYTES+1)
    else:raw=fetch_log(args.ftp_host,args.ftp_port,args.four_b)
    report=parse_log(raw);report['source']='provided_boot_log' if args.log_file else 'ps4_ftp_boot_log'
    report['utc']=datetime.datetime.now(datetime.timezone.utc).isoformat();args.out.parent.mkdir(parents=True,exist_ok=True)
    with args.out.open('x',encoding='utf-8') as f:json.dump(report,f,indent=2)
    print(json.dumps({'bounded_observation_passed':report['bounded_observation_passed'],'durability_verified':False}))
    return 0 if report['bounded_observation_passed'] else 1


if __name__=='__main__':raise SystemExit(main())
