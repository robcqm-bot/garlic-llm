#!/usr/bin/env python3
"""Pinned Spanish Global-MMLU generative-choice campaign, not official logprob scoring."""
from __future__ import annotations
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import time

from ps4_gpu_profiler import ProfilerClient, load_key, atomic_write_json

REVISION="0e619dbeb34206cd48705a1a0ea7fb21cae09993"
SOURCE_SHA="efbcc4ce1cf14f2f43f7b05be49a9a1153b2893c59d2f660c3bb58679801dccb"
LETTERS="ABCD"


def digest(value):
    return hashlib.sha256(json.dumps(value,sort_keys=True,ensure_ascii=True).encode()).hexdigest()


def make_plan(rows,per_subject=2):
    if type(per_subject) is not int or per_subject<0:
        raise ValueError("per_subject must be nonnegative; zero selects full test")
    groups=defaultdict(list);seen=set()
    for row in rows:
        ident=row["sample_id"]
        if not isinstance(ident,str) or not ident or ident in seen:
            raise ValueError("duplicate or invalid sample identity")
        seen.add(ident)
        fields=[row[k] for k in ["subject","subject_category","question","option_a","option_b","option_c","option_d"]]
        answer=row["answer"]
        if any(not isinstance(v,str) for v in fields) or not isinstance(answer,str) or len(answer)!=1 or answer not in LETTERS:
            raise ValueError("invalid question schema")
        groups[row["subject"]].append(row)
    if not groups:raise ValueError("empty dataset")
    items=[]
    for subject in sorted(groups):
        # A versioned hash order avoids dependency on upstream row order or RNG implementation.
        ranked=sorted(groups[subject],key=lambda r:digest(["garlic-knowledge-v1",r["sample_id"]]))
        for row in ranked[:per_subject] if per_subject else ranked:
            choices=[row["option_"+c.lower()] for c in LETTERS]
            shift=1+int(digest(row["sample_id"])[:8],16)%3
            for form,rotation in [("original",0),("rotated",shift)]:
                order=[(i+rotation)%4 for i in range(4)]
                items.append({"id":row["sample_id"]+":"+form,"sample_id":row["sample_id"],
                    "subject":subject,"category":row["subject_category"],"form":form,
                    "question":row["question"],"choices":[choices[i] for i in order],
                    "original_indices":order,"expected":LETTERS[order.index(LETTERS.index(row["answer"]))]})
    plan={"kind":"spanish_global_mmlu_generative_choice","schema_version":1,
          "source":{"repo":"CohereLabs/Global-MMLU","revision":REVISION,"sha256":SOURCE_SHA,
                    "license":"Apache-2.0","split":"es/test"},
          "selection":{"per_subject":per_subject,"available_rows":len(rows),"subjects":len(groups),
                       "hash_order":"garlic-knowledge-v1","forms":2},"items":items}
    plan["sha256"]=digest(plan)
    return plan


def validate_plan(plan):
    body={k:v for k,v in plan.items() if k!="sha256"}
    if digest(body)!=plan.get("sha256") or plan.get("kind")!="spanish_global_mmlu_generative_choice":
        raise ValueError("plan integrity mismatch")
    ids=[t["id"] for t in plan["items"]]
    if not ids or len(ids)!=len(set(ids)):raise ValueError("invalid item identities")
    return plan


def prompt(item):
    # Do not serialize expected answers or source annotations into requests.
    return ("Responde la pregunta eligiendo una sola opción. Devuelve únicamente A, B, C o D.\n\n"+
            item["question"]+"\n"+"\n".join(f"{c}) {v}" for c,v in zip(LETTERS,item["choices"])))


def grade(item,text,finish):
    answer=text.strip()
    integrity="\ufffd" not in text
    valid=finish=="stop" and integrity and answer in LETTERS and len(answer)==1
    return {"id":item["id"],"sample_id":item["sample_id"],"subject":item["subject"],
            "category":item["category"],"form":item["form"],"expected":item["expected"],
            "response":text,"finish_reason":finish,"text_integrity":integrity,"format_valid":valid,
            "correct":valid and answer==item["expected"],
            "original_answer":item["original_indices"][LETTERS.index(answer)] if valid else None}


def summary(rows):
    categories=defaultdict(list);subjects=defaultdict(list);pairs=defaultdict(list)
    for r in rows:
        categories[r["category"]].append(r);subjects[r["subject"]].append(r);pairs[r["sample_id"]].append(r)
    def stats(group):
        total=len(group);valid=sum(r["format_valid"] for r in group);correct=sum(r["correct"] for r in group)
        return {"total":total,"valid":valid,"correct":correct,"accuracy_all":correct/total if total else None}
    result=stats(rows)
    result.update({"format_failures":sum(not r["format_valid"] for r in rows),
                   "text_integrity_failures":sum(not r["text_integrity"] for r in rows),
                   "truncated":sum(r["finish_reason"]=="length" for r in rows),
                   "non_stop_finishes":sum(r["finish_reason"]!="stop" for r in rows),
                   "by_category":{k:stats(v) for k,v in sorted(categories.items())},
                   "subject_macro_accuracy":sum(stats(v)["accuracy_all"] for v in subjects.values())/len(subjects) if subjects else None})
    complete_pairs=[v for v in pairs.values() if len(v)==2 and {r["form"] for r in v}=={"original","rotated"}]
    result["pairs"]={"total":len(complete_pairs),"both_correct":sum(all(r["correct"] for r in v) for v in complete_pairs),
                     "consistent_valid":sum(all(r["format_valid"] for r in v) and v[0]["original_answer"]==v[1]["original_answer"] for v in complete_pairs)}
    return result


def collect(client,plan,out,adapter,label):
    validate_plan(plan);out=Path(out)
    out.mkdir(parents=True,exist_ok=False)
    path=out/"report.json"
    report={"kind":plan["kind"],"plan_sha256":plan["sha256"],"complete":False,"label":label,
            "expected_adapter":adapter,"sampling":{"temperature":0,"seed":17,"max_tokens":16},"items":[]}
    def state():
        client.wait_idle()
        lora=client.get_json('/v1/lora')
        if 'active' not in lora or lora['active']!=adapter:raise ValueError('adapter profile mismatch')
        return {"lora":lora,"models":client.get_json('/v1/models')}
    atomic_write_json(path,report)
    try:
        report['preflight']=state();report['openapi_info']=client.get_json('/openapi.json').get('info',{})
        for item in plan['items']:
            before=state();start=time.monotonic()
            if before['models']!=report['preflight']['models']:raise ValueError('model changed')
            reply=client.post_json('/v1/chat/completions',{'messages':[{'role':'user','content':prompt(item)}],
                                    **report['sampling'],'stream':False})
            after=state()
            if after['models']!=before['models']:raise ValueError('model changed')
            choice=reply['choices'][0];text=choice['message']['content']
            if not isinstance(text,str):raise ValueError('nontext response')
            row=grade(item,text,choice.get('finish_reason'))
            row.update({'usage':reply.get('usage'),'model_reported':reply.get('model'),'wall_seconds':time.monotonic()-start})
            report['items'].append(row);report['summary']=summary(report['items']);atomic_write_json(path,report)
            print(item['id'],row['correct'],flush=True)
        report['postflight']=state()
        if report['postflight']['models']!=report['preflight']['models']:raise ValueError('model changed')
        report['complete']=True
    except BaseException as exc:
        report['error']=type(exc).__name__;raise
    finally:atomic_write_json(path,report)
    return report


def compare(base,candidate,plan):
    validate_plan(plan)
    if not base.get('complete') or not candidate.get('complete') or base['plan_sha256']!=candidate['plan_sha256']:
        raise ValueError('need complete same-plan reports')
    if base['plan_sha256']!=plan['sha256']:raise ValueError('report differs from pinned plan')
    tasks={t['id']:t for t in plan['items']}
    def indexed(report):
        rows=report['items'];result={r['id']:r for r in rows}
        if len(result)!=len(rows):raise ValueError('duplicate response identity')
        if set(result)!=set(tasks):raise ValueError('incomplete item set')
        # Recompute from raw answers; stored score fields are not authoritative.
        return {ident:grade(tasks[ident],r['response'],r['finish_reason']) for ident,r in result.items()}
    b=indexed(base);c=indexed(candidate)
    if not b or set(b)!=set(c):raise ValueError('different item sets')
    changes=Counter()
    for ident in b:
        old=b[ident];new=c[ident]
        changes['improved' if new['correct'] and not old['correct'] else
                'regressed' if old['correct'] and not new['correct'] else 'unchanged']+=1
    return {'kind':'paired_generative_choice_comparison','plan_sha256':base['plan_sha256'],
            'baseline':base['label'],'candidate':candidate['label'],'changes':dict(changes),
            'baseline_profile':{'adapter':base.get('expected_adapter'),'preflight':base.get('preflight'),'openapi_info':base.get('openapi_info')},
            'candidate_profile':{'adapter':candidate.get('expected_adapter'),'preflight':candidate.get('preflight'),'openapi_info':candidate.get('openapi_info')},
            'baseline_summary':summary(list(b.values())),'candidate_summary':summary(list(c.values()))}


def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='command',required=True)
    prep=sub.add_parser('prepare');prep.add_argument('--source',type=Path,required=True)
    prep.add_argument('--per-subject',type=int,default=2);prep.add_argument('--out',type=Path,required=True)
    run=sub.add_parser('collect');run.add_argument('--plan',type=Path,required=True);run.add_argument('--out',type=Path,required=True)
    run.add_argument('--key-file',type=Path,required=True);run.add_argument('--url',default='http://192.168.137.2:8080')
    run.add_argument('--adapter',default='none');run.add_argument('--label',required=True)
    diff=sub.add_parser('compare');diff.add_argument('--base',type=Path,required=True);diff.add_argument('--candidate',type=Path,required=True)
    diff.add_argument('--plan',type=Path,required=True)
    diff.add_argument('--out',type=Path,required=True)
    args=p.parse_args()
    if args.command=='collect':
        collect(ProfilerClient(args.url,load_key(args.key_file)),json.loads(args.plan.read_text(encoding='utf-8')),
                args.out,None if args.adapter=='none' else args.adapter,args.label);return
    if args.out.exists():raise FileExistsError('use fresh output')
    if args.command=='prepare':
        if hashlib.sha256(args.source.read_bytes()).hexdigest()!=SOURCE_SHA:raise ValueError('source SHA256 mismatch')
        import pyarrow.parquet as pq  # Existing optional dependency; no automatic install.
        rows=pq.read_table(args.source).to_pylist()
        if len(rows)!=14042 or len({r['subject'] for r in rows})!=57:raise ValueError('source inventory mismatch')
        result=make_plan(rows,args.per_subject)
    else:
        result=compare(json.loads(args.base.read_text(encoding='utf-8')),json.loads(args.candidate.read_text(encoding='utf-8')),
                       json.loads(args.plan.read_text(encoding='utf-8')))
    args.out.parent.mkdir(parents=True,exist_ok=True)
    with args.out.open('x',encoding='utf-8') as f:json.dump(result,f,indent=2,ensure_ascii=False)
    print(json.dumps({'complete':True,'items':len(result.get('items',[])),'kind':result['kind']}))


if __name__=='__main__':main()
