"""Collect counterbalanced PS4 9B answers with/without local retrieval; never grade itself."""
import argparse
import hashlib
import json
import re
from pathlib import Path
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc.rag_assistant import ask,ANSWER_SYSTEM,EXPAND_SYSTEM,RERANK_SYSTEM
from pc.rag_numbers import SYSTEM as NUMERIC_SYSTEM
from pc.rag_kiwix import load
from pc.local_rag_enrich import local_url
from pc.ps4_gpu_profiler import ProfilerClient,load_key
from pc.knowledge_corpus import digest_file


def collect(client,index,protocol,out,reader):
    cases=protocol.get('cases')
    if not isinstance(cases,list) or not 1<=len(cases)<=32 or any(not re.fullmatch('[a-z0-9][a-z0-9_-]{0,63}',c.get('id','')) for c in cases) or len({c['id'] for c in cases})!=len(cases):
        raise ValueError('bounded unique safe case IDs required')
    out=Path(out);out.mkdir(parents=True,exist_ok=False)
    frozen={'protocol':protocol,'index_sha256':digest_file(index),'answer_system':ANSWER_SYSTEM,
            'expansion_system':EXPAND_SYSTEM,'rerank_system':RERANK_SYSTEM,'numeric_audit_system':NUMERIC_SYSTEM,
            'reader_config':getattr(reader,'config',None),
            'software_sha256':{name:digest_file(Path(__file__).with_name(name)) for name in
                ('rag_knowledge_collect.py','rag_assistant.py','rag_library.py','rag_structure.py','rag_kiwix.py','rag_numbers.py')},
            'sampling':{'temperature':0,'seed':17,'max_tokens':512},'model':'Qwen3.5-9B',
            'limits':['Same questions, system prompt and generation budget in both conditions',
                      'RAG adds GPU query expansion and retrieval; total latency includes those steps',
                      'No automatic semantic grades, no cherry-picking or retries to improve answers']}
    (out/'plan.json').write_text(json.dumps(frozen,ensure_ascii=False,indent=2),encoding='utf-8')
    rows=[]
    for number,case in enumerate(protocol['cases']):
        for condition in (('base','rag') if number%2==0 else ('rag','base')):
            result=ask(client,index,case['question'],case['domain'],k=4,rewrite=True,max_tokens=512,
                       kiwix=reader,rag=condition=='rag',rerank=protocol.get('pipeline',{}).get('gpu_rerank',False),
                       verify_numbers=protocol.get('pipeline',{}).get('numeric_audit',False))
            result['case_id']=case['id'];result['condition']=condition
            path=out/(case['id']+'-'+condition+'.json')
            path.write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
            rows.append({'case_id':case['id'],'condition':condition,'file':path.name,
                         'sha256':digest_file(path),'complete':result['answer_complete']})
            (out/'collection.json').write_text(json.dumps({'complete':False,'graded':False,'items':rows},indent=2),encoding='utf-8')
            print(json.dumps(rows[-1]),flush=True)
    (out/'collection.json').write_text(json.dumps({'complete':True,'executed':False,'graded':False,
        'index_sha256':frozen['index_sha256'],'protocol_sha256':hashlib.sha256(json.dumps(protocol,sort_keys=True).encode()).hexdigest(),
        'items':rows},indent=2),encoding='utf-8')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('index','protocol','out','key-file','kiwix-config'):p.add_argument('--'+name,type=Path,required=True)
    p.add_argument('--url',default='http://192.168.137.2:8080');a=p.parse_args()
    protocol=json.loads(a.protocol.read_text(encoding='utf-8'))
    client=ProfilerClient(local_url(a.url),load_key(a.key_file),timeout=180)
    collect(client,a.index,protocol,a.out,load(a.kiwix_config))


if __name__=='__main__':main()
