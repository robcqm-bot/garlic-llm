"""Fail-closed evaluation of PS4 product probes and same-launch target parity."""
import argparse
import hashlib
import json
import math
import statistics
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


def operations_result(text):
    rows=[json.loads(line) for line in text.splitlines() if line.strip()]
    if len(rows)!=12 or rows[0].get('kind')!='target_operation_parity' or rows[-1]!={'complete':True}:
        raise ValueError('complete operation probe required')
    seen=set();canonical_bad=0;legacy_bad=0
    for row in rows[1:-1]:
        op=row.get('op')
        if op in ('conv','delta'):
            key=(op,row['shared'],row['rows']);canonical=row['shared']==1
            if row['shared'] not in (0,1) or row['rows'] not in (1,3):raise ValueError('invalid operation case')
            values=[row['output_mismatches'],row['state_mismatches']]
            errors=[row['output_max_abs'],row['state_max_abs']]
        elif op=='residual':
            key=(op,row['separate']);canonical=row['separate']==1
            if row['separate'] not in (0,1):raise ValueError('invalid residual case')
            values=[row['mismatches']];errors=[row['max_abs']]
        else:raise ValueError('unknown operation')
        if key in seen or any(type(v) is not int or v<0 for v in values) or any(not math.isfinite(v) or v<0 for v in errors):
            raise ValueError('invalid operation evidence')
        seen.add(key)
        if canonical:canonical_bad+=sum(values)
        else:legacy_bad+=sum(values)
    if len(seen)!=10:raise ValueError('operation cases missing')
    return {'canonical_mismatches':canonical_bad,'legacy_mismatches':legacy_bad,'canonical_bit_equal':canonical_bad==0,'rows':rows[1:-1]}


def speed_result(cases,minimum_gain=0.05):
    if not math.isfinite(minimum_gain) or not 0<minimum_gain<1:raise ValueError('invalid predeclared speed gain')
    totals={m:0.0 for m in ('normal','fixed','fixed_serial')};tokens=0;ratios=[]
    for case,arms in cases.items():
        if arms['normal']['sampling']['max_tokens']==1:continue
        counts=[arms[m].get('usage',{}).get('completion_tokens') for m in totals]
        if any(type(n) is not int or n<=0 for n in counts) or len(set(counts))!=1:raise ValueError('matched output token counts required')
        for mode in totals:
            seconds=arms[mode]['wall_seconds']
            if not math.isfinite(seconds) or seconds<=0:raise ValueError('invalid measured time')
            totals[mode]+=seconds
        tokens+=counts[0];ratios.append(arms['fixed']['wall_seconds']/arms['normal']['wall_seconds'])
    if not ratios:raise ValueError('full timing pairs required')
    normal_ratio=totals['fixed']/totals['normal'];serial_ratio=totals['fixed']/totals['fixed_serial']
    return {'wall_seconds':totals,'matched_completion_tokens':tokens,'fixed_over_normal':normal_ratio,'fixed_over_serial':serial_ratio,
            'median_fixed_over_normal':statistics.median(ratios),'minimum_gain':minimum_gain,
            'passes':normal_ratio<=1-minimum_gain and serial_ratio<=1-minimum_gain and statistics.median(ratios)<1,
            'scope':'Matched answer wall time, includes prefill/client overhead; not pure kernel throughput or statistical significance'}


def evaluate(folder,probe_text,plan=None,ops_text=None):
    folder=Path(folder);collection=json.loads((folder/'collection.json').read_text(encoding='utf-8'))
    version=collection.get('expected_version')
    if not collection['complete'] or collection['restoration']!='verified' or version not in ('1.57','1.58','1.59','1.60'):
        raise ValueError('complete restored versioned collection required')
    if plan is not None and plan.get('expected_version',version)!=version:raise ValueError('frozen plan version changed')
    control='fixed_serial' if version in ('1.59','1.60') else 'fixed_legacy'
    modes={'normal','fixed',control}
    if set(collection['modes'])!=modes:raise ValueError('normal/fixed/versioned control required')
    cases={};manifest={}
    for item in collection['items']:
        path=folder/item['file']
        if path.parent!=folder or path.suffix!='.json':raise ValueError('unsafe record path')
        raw=path.read_bytes();row=json.loads(raw)
        if row['case_id']!=item['case'] or row['mode']!=item['mode'] or row['mode'] not in modes:raise ValueError('record identity')
        if row['mode'] in cases.setdefault(row['case_id'],{}):raise ValueError('duplicate case/mode')
        cases[row['case_id']][row['mode']]=row;manifest[path.name]=hashlib.sha256(raw).hexdigest()
    output=[];proposed=kept=control_proposed=control_kept=0;draft_counts_equal=True
    for case,arms in cases.items():
        if set(arms)!=modes:raise ValueError('unpaired case')
        a,b,old=(arms[m] for m in ['normal','fixed',control])
        if any(r['messages']!=a['messages'] or r['sampling']!=a['sampling'] or not r['mode_observed'] for r in arms.values()):
            raise ValueError('unmatched payload or unobserved mode')
        is_reference=a['sampling']['max_tokens']==1
        if not is_reference and any(r['finish_reason']!='stop' for r in arms.values()):raise ValueError('incomplete answer')
        if a['spec_proposed_delta']!=0:raise ValueError('normal path proposed drafts')
        proposed+=b['spec_proposed_delta'];kept+=b['spec_kept_delta']
        control_proposed+=old['spec_proposed_delta'];control_kept+=old['spec_kept_delta']
        draft_counts_equal=draft_counts_equal and b['spec_proposed_delta']==old['spec_proposed_delta'] and b['spec_kept_delta']==old['spec_kept_delta']
        prefix=0
        for x,y in zip(a['answer'],old['answer']):
            if x!=y:break
            prefix+=1
        output.append({'case':case,'reference_only':is_reference,'fixed_byte_equal':a['answer']==b['answer'],
                       ('serial_byte_equal' if control=='fixed_serial' else 'legacy_byte_equal'):a['answer']==old['answer'],
                       'control_mode':control,'control_common_unicode_prefix':prefix})
    probe=probe_result(probe_text)
    ops=operations_result(ops_text) if ops_text is not None else None
    if version in ('1.58','1.59','1.60') and ops is None:raise ValueError('operation probe required')
    full=[r for r in output if not r['reference_only']]
    if plan is not None:
        expected={row['file'][:-9]:row for row in plan['cases']}
        if {r['case'] for r in full}!=set(expected):raise ValueError('frozen plan cases missing or changed')
        for case,wanted in expected.items():
            messages=cases[case]['normal']['messages']
            digest=hashlib.sha256(json.dumps(messages,ensure_ascii=False,sort_keys=True).encode('utf-8')).hexdigest()
            if digest!=wanted['messages_sha256']:raise ValueError('frozen input messages changed')
    passed=bool(full) and all(r['fixed_byte_equal'] for r in output) and proposed>0 and kept>0 and probe['canonical_products_bit_equal'] and probe['legacy_difference_reproduced'] and (ops is None or ops['canonical_bit_equal'])
    performance=speed_result(cases,plan.get('minimum_speed_gain',0.05) if plan else 0.05) if version in ('1.59','1.60') else None
    if version in ('1.59','1.60'):passed=passed and all(r['serial_byte_equal'] for r in output) and control_proposed>0 and control_kept>0 and draft_counts_equal and performance['passes']
    return {'status':'PASS' if passed else 'NOT_VALIDATED','probe':probe,'operation_probe':ops,'cases':output,'raw_sha256':manifest,
            'fixed_proposed':proposed,'fixed_kept':kept,'control_proposed':control_proposed,'control_kept':control_kept,'draft_counts_equal':draft_counts_equal,'performance':performance,'frozen_plan_verified':plan is not None,'limits':['Exact equality in tested inputs only, not full model correctness',
            'Unicode prefix is not a native token or layer trace','Corpus and source context must remain frozen separately']}


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['collection','probe','out']:p.add_argument('--'+name,type=Path,required=True)
    p.add_argument('--plan',type=Path)
    p.add_argument('--ops-probe',type=Path)
    a=p.parse_args()
    if a.out.exists():raise FileExistsError('preserve evaluation evidence')
    result=evaluate(a.collection,a.probe.read_text(encoding='utf-8'),json.loads(a.plan.read_text(encoding='utf-8')) if a.plan else None,
                    a.ops_probe.read_text(encoding='utf-8') if a.ops_probe else None)
    a.out.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print(result['status']);raise SystemExit(result['status']!='PASS')
