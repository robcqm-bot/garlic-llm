"""Fail-closed evaluation of PS4 product probes and same-launch target parity."""
import argparse
import hashlib
import json
import math
from pathlib import Path


def probe_result(text):
    rows=[json.loads(line) for line in text.splitlines() if line.strip()]
    if len(rows)<4 or rows[0]!={'kind':'swar_target_parity','rows':4} or rows[-1].get('complete') is not True:
        raise ValueError('complete native product probe required')
    shapes={}; totals=[0,0]
    for row in rows[1:-1]:
        tokens=row['tokens'];key=(row['tensor'],row['fmt'],row['out'],row['in'],tokens);mode=row['canonical'];bad=row['mismatches']
        if type(tokens) is not int or tokens not in (2,3,4) or type(mode) is not int or mode not in (0,1) or type(bad) is not int or not 0<=bad<=tokens*row['out']:
            raise ValueError('invalid probe counts')
        if not math.isfinite(row['max_abs']) or row['max_abs']<0 or (bad==0 and row['max_abs']!=0):raise ValueError('invalid error bound')
        if mode in shapes.setdefault(key,set()):raise ValueError('duplicate probe shape/mode')
        shapes[key].add(mode);totals[mode]+=bad
    footer=rows[-1]
    if any(m!={0,1} for m in shapes.values()) or footer.get('shapes')!=len(shapes) or not shapes:
        raise ValueError('unpaired shape results')
    if [footer.get('legacy_mismatches'),footer.get('canonical_mismatches')]!=totals:raise ValueError('inconsistent probe totals')
    return {'shapes':len(shapes),'legacy_mismatches':totals[0],'canonical_mismatches':totals[1],
            'legacy_difference_reproduced':totals[0]>0,'canonical_products_bit_equal':totals[1]==0}


def evaluate(folder,probe_text,plan=None):
    folder=Path(folder);collection=json.loads((folder/'collection.json').read_text(encoding='utf-8'))
    if not collection['complete'] or collection['restoration']!='verified' or collection.get('expected_version')!='1.57':
        raise ValueError('complete restored1.57 collection required')
    modes={'normal','fixed','fixed_legacy'}
    if set(collection['modes'])!=modes:raise ValueError('normal/fixed/legacy controls required')
    cases={};manifest={}
    for item in collection['items']:
        path=folder/item['file']
        if path.parent!=folder or path.suffix!='.json':raise ValueError('unsafe record path')
        raw=path.read_bytes();row=json.loads(raw)
        if row['case_id']!=item['case'] or row['mode']!=item['mode'] or row['mode'] not in modes:raise ValueError('record identity')
        if row['mode'] in cases.setdefault(row['case_id'],{}):raise ValueError('duplicate case/mode')
        cases[row['case_id']][row['mode']]=row;manifest[path.name]=hashlib.sha256(raw).hexdigest()
    output=[];proposed=kept=0
    for case,arms in cases.items():
        if set(arms)!=modes:raise ValueError('unpaired case')
        a,b,old=(arms[m] for m in ['normal','fixed','fixed_legacy'])
        if any(r['messages']!=a['messages'] or r['sampling']!=a['sampling'] or not r['mode_observed'] for r in arms.values()):
            raise ValueError('unmatched payload or unobserved mode')
        is_reference=a['sampling']['max_tokens']==1
        if not is_reference and any(r['finish_reason']!='stop' for r in arms.values()):raise ValueError('incomplete answer')
        if a['spec_proposed_delta']!=0:raise ValueError('normal path proposed drafts')
        proposed+=b['spec_proposed_delta'];kept+=b['spec_kept_delta']
        prefix=0
        for x,y in zip(a['answer'],old['answer']):
            if x!=y:break
            prefix+=1
        output.append({'case':case,'reference_only':is_reference,'fixed_byte_equal':a['answer']==b['answer'],
                       'legacy_byte_equal':a['answer']==old['answer'],'legacy_common_unicode_prefix':prefix})
    probe=probe_result(probe_text)
    full=[r for r in output if not r['reference_only']]
    if plan is not None:
        expected={row['file'][:-9]:row for row in plan['cases']}
        if {r['case'] for r in full}!=set(expected):raise ValueError('frozen plan cases missing or changed')
        for case,wanted in expected.items():
            messages=cases[case]['normal']['messages']
            digest=hashlib.sha256(json.dumps(messages,ensure_ascii=False,sort_keys=True).encode('utf-8')).hexdigest()
            if digest!=wanted['messages_sha256']:raise ValueError('frozen input messages changed')
    passed=bool(full) and all(r['fixed_byte_equal'] for r in output) and proposed>0 and kept>0 and probe['canonical_products_bit_equal'] and probe['legacy_difference_reproduced']
    return {'status':'PASS' if passed else 'NOT_VALIDATED','probe':probe,'cases':output,'raw_sha256':manifest,
            'fixed_proposed':proposed,'fixed_kept':kept,'frozen_plan_verified':plan is not None,'limits':['Exact equality in tested inputs only, not full model correctness',
            'Unicode prefix is not a native token or layer trace','Corpus and source context must remain frozen separately']}


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['collection','probe','out']:p.add_argument('--'+name,type=Path,required=True)
    p.add_argument('--plan',type=Path)
    a=p.parse_args()
    if a.out.exists():raise FileExistsError('preserve evaluation evidence')
    result=evaluate(a.collection,a.probe.read_text(encoding='utf-8'),json.loads(a.plan.read_text(encoding='utf-8')) if a.plan else None)
    a.out.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print(result['status']);raise SystemExit(result['status']!='PASS')
