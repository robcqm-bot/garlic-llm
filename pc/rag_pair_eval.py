"""Reviewed paired coding evaluation: reject incomplete cases without executing them."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

PC=Path(__file__).resolve().parent
if str(PC) not in sys.path:sys.path.insert(0,str(PC))
from owned_temp import owned_directory

try:
    from pc import coding_real_eval as evaluator
    from pc.coding_real_collect import digest,source_text
    from pc.coding_real_tasks import TASKS
except ModuleNotFoundError:
    import coding_real_eval as evaluator
    from coding_real_collect import digest,source_text
    from coding_real_tasks import TASKS


def checked(folder,review):
    folder=Path(folder);data=json.loads((folder/'collection.json').read_text(encoding='utf-8'))
    if not data.get('complete') or data.get('task_sha256')!=digest(TASKS):raise ValueError('incomplete or changed tasks')
    tasks={t['id']:t for t in TASKS};items=data['items']
    if len(items)!=len(tasks) or {i['id'] for i in items}!=set(tasks):raise ValueError('incomplete task set')
    if data.get('preflight',{}).get('models',{}).get('data',[{}])[0].get('id')!='Qwen3.5-9B':raise ValueError('9B backbone required')
    if data.get('expected_adapter') is not None:raise ValueError('LoRAs must remain inactive')
    for state in [data.get('preflight',{}),data.get('postflight',{}),*[s for item in items for s in (item.get('before',{}),item.get('after',{}))]]:
        lora=state.get('lora',{})
        if 'active' not in lora or lora['active'] is not None or state.get('models')!=data['preflight']['models']:
            raise ValueError('backbone or adapter changed in saved state')
    sources=[]
    for item in items:
        task=tasks[item['id']];ext={'c':'c','sql':'sql','python':'py'}[task['language']];name=task['id']+'.'+ext
        if item['file']!=name or item['language']!=task['language']:raise ValueError('source identity mismatch')
        raw=(folder/name).read_bytes();sha=hashlib.sha256(raw).hexdigest()
        if sha!=review.get(item['id']) or sha!=item['source_sha256'] or source_text(item['raw_response']).encode()!=raw:
            raise ValueError('unreviewed or modified source')
        sources.append((item,raw.decode('utf-8')))
    return data,sources


def evaluate_pair(base_folder,rag_folder,base_review,rag_review):
    # Validate both complete batches and every reviewed byte before executing
    # any case. The legacy evaluator's strict whole-batch policy is unchanged.
    base,bs=checked(base_folder,base_review);rag,rs=checked(rag_folder,rag_review)
    for field in ('sampling','task_sha256','request_policy_sha256','openapi_info'):
        if base.get(field)!=rag.get(field):raise ValueError('paired profile mismatch: '+field)
    if not base.get('request_policy_sha256') or base.get('condition')!='base' or rag.get('condition')!='rag':raise ValueError('same-wrapper base/RAG pair required')
    if base['preflight']['models']!=rag['preflight']['models']:raise ValueError('paired model mismatch')
    results={}
    for label,sources in [('base',bs),('rag',rs)]:
        rows=[]
        for item,source in sources:
            row={'id':item['id'],'source_sha256':item['source_sha256'],'passed':False,'executed':False,
                 'wall_seconds':item['wall_seconds'],'usage':item.get('usage')}
            if item.get('finish_reason')!='stop' or '\ufffd' in source:
                row.update(status='generation_refused',reason='truncated or damaged source; never executed')
            else:
                with owned_directory(prefix='garlic-reviewed-rag-') as tmp:
                    try:
                        row.update(executed=True)
                        checks=evaluator.evaluate_source(item['language'],source,Path(tmp))
                        row.update(passed=True,status='passed',checks=checks)
                    except (RuntimeError,AssertionError,subprocess.TimeoutExpired,sqlite3.Error,ValueError) as error:
                        row.update(status='functional_failure',error=str(error)[:1200])
            rows.append(row)
        results[label]={'passed':sum(r['passed'] for r in rows),'tasks':len(rows),'cases':rows}
    return {'schema_version':1,'kind':'reviewed_paired_rag_coding','complete':True,'results':results,
            'sampling':base['sampling'],'task_sha256':base['task_sha256'],'request_policy_sha256':base['request_policy_sha256'],
            'delta_tasks_passed':results['rag']['passed']-results['base']['passed'],
            'collection_sha256':{label:hashlib.sha256((Path(folder)/'collection.json').read_bytes()).hexdigest()
                                for label,folder in [('base',base_folder),('rag',rag_folder)]},
            'functional_evaluator_sha256':hashlib.sha256(Path(evaluator.__file__).read_bytes()).hexdigest(),
            'limits':['Three fixed tasks, one pair; not broad expertise or statistical significance',
                      'Generation refusals count as not passed and are never executed',
                      'Existing whole-batch strict evaluator was not weakened; this paired report distinguishes generation and functional failures']}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('base','rag','base-review','rag-review','out'):p.add_argument('--'+name,type=Path,required=True)
    a=p.parse_args()
    if a.out.exists():raise FileExistsError('preserve existing evidence')
    report=evaluate_pair(a.base,a.rag,json.loads(a.base_review.read_text()),json.loads(a.rag_review.read_text()))
    a.out.parent.mkdir(parents=True,exist_ok=True)
    with a.out.open('x',encoding='utf-8') as f:json.dump(report,f,indent=2)
    print(json.dumps({'base_passed':report['results']['base']['passed'],'rag_passed':report['results']['rag']['passed'],'tasks_per_condition':3}))


if __name__=='__main__':main()
