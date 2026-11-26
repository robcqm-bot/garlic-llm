"""Controlled PS4 prompt/oracle ablations; never mix oracle results with RAG accuracy."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import time
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc.ps4_gpu_profiler import ProfilerClient,load_key
from pc.local_rag_enrich import local_url
from pc.knowledge_corpus import digest_file

SIMPLE=('Responde directamente en español a todas las partes de la pregunta, en un máximo de 180 palabras. '
        'Si recibes una ficha de control, úsala y no añadas afirmaciones que la contradigan. '
        'No inventes mediciones personales ni capacidades de herramientas. No menciones documentos ausentes.')


def collect(client,protocol,out):
    out=Path(out);out.mkdir(parents=True,exist_ok=False)
    def state():
        client.wait_idle();m=client.get_json('/v1/models');l=client.get_json('/v1/lora')
        if [x['id'] for x in m.get('data',[])]!=['Qwen3.5-9B'] or l.get('active','missing') is not None:
            raise ValueError('unchanged native9B without LoRA required')
        return {'models':m,'lora':l,'stats':client.get_json('/v1/stats')}
    pre=state();report={'kind':'native9b_controlled_ablation','complete':False,'preflight':pre,'protocol':protocol,
        'software_sha256':digest_file(__file__),'items':[],'limits':['Oracle capsules intentionally provide correct answers; not a retrieval/knowledge benchmark',
            'Prompt variants change framing; same model/decoder and answer budget','No claim of implementation parity without an independent forward reference']}
    def save():(out/'collection.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf-8')
    save()
    try:
        jobs=[]
        for i,case in enumerate(protocol['cases']):
            arms=['simple_base','original_oracle','simple_oracle'];arms=arms[i%3:]+arms[:i%3]
            for arm in arms:
                system=protocol['original_system'] if arm=='original_oracle' else SIMPLE
                evidence=case['oracle'] if arm!='simple_base' else ''
                user=('Pregunta:\n'+case['question']+'\n\n<reference_documents>\n[S1] Ficha de control con respuesta conocida\n'+evidence+'\n</reference_documents>'
                      if arm=='original_oracle' else case['question']+('\n\nFicha de control:\n'+evidence if evidence else ''))
                jobs.append((case['id'],arm,[{'role':'system','content':system},{'role':'user','content':user}],512))
        for control in protocol['copy_controls']:
            jobs.append((control['id'],'copy_control',[{'role':'system','content':'Return only the requested exact text. No explanation.'},{'role':'user','content':control['prompt']}],64))
        for case,arm,messages,limit in jobs:
            before=state();started=time.monotonic()
            reply=client.post_json('/v1/chat/completions',{'messages':messages,'temperature':0,'seed':17,'max_tokens':limit,'stream':False})
            after=state();choice=reply['choices'][0]
            row={'case_id':case,'condition':arm,'messages':messages,'sampling':{'temperature':0,'seed':17,'max_tokens':limit},
                 'answer':choice['message']['content'],'finish_reason':choice.get('finish_reason'),'usage':reply.get('usage'),
                 'wall_seconds':time.monotonic()-started,'before':before,'after':after}
            path=out/(case+'-'+arm+'.json');path.write_text(json.dumps(row,ensure_ascii=False,indent=2),encoding='utf-8')
            report['items'].append({'case_id':case,'condition':arm,'file':path.name,'sha256':digest_file(path),'finish_reason':row['finish_reason']});save()
            print(json.dumps(report['items'][-1]),flush=True)
        report['postflight']=state();report['complete']=True
    except BaseException as e:report['error_type']=type(e).__name__;raise
    finally:save()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for key in ['protocol','out','key-file']:p.add_argument('--'+key,type=Path,required=True)
    p.add_argument('--url',default='http://192.168.137.2:8080');a=p.parse_args()
    collect(ProfilerClient(local_url(a.url),load_key(a.key_file),timeout=180),json.loads(a.protocol.read_text(encoding='utf-8')),a.out)


if __name__=='__main__':main()
