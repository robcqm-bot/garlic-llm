"""Same-launch normal/MTP diagnostic using guarded, restored existing bench selector."""
import argparse
import ftplib
import json
from pathlib import Path
import sys
import time
sys.path.insert(0,str(Path(__file__).resolve().parent))
from bench_modes import fetch,write,restore,MODE
from bench import stats_counter
from ps4_gpu_profiler import ProfilerClient,load_key


ALLOWED_MODES=('normal','fixed','fixed_legacy','fixed_probe','normal_legacy','fixed_157','fixed_serial','normal_tuned','fixed_tuned','normal_prev','fixed_prev')


def run(client,ftp,source,out,reference_messages,modes=('normal','fixed'),expected_version=None):
    if not modes or len(set(modes))!=len(modes) or any(m not in ALLOWED_MODES for m in modes):raise ValueError('invalid diagnostic modes')
    if expected_version and client.get_json('/openapi.json').get('info',{}).get('version')!=expected_version:
        raise ValueError('unexpected application version; no selector was changed')
    out=Path(out);out.mkdir(parents=True,exist_ok=False)
    client.wait_idle();original=fetch(ftp,MODE)
    report={'kind':'same_launch_native9b_decode_modes','complete':False,'expected_version':expected_version,'modes':list(modes),'original_mode_hex':None if original is None else original.hex(),'restoration':'pending','items':[]}
    def save():(out/'collection.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf-8')
    save()
    try:
        paths=sorted(Path(source).glob('*-rag.json'))
        jobs=[('reference_first',reference_messages,1)]
        jobs += [(p.name[:-9],json.loads(p.read_text(encoding='utf-8'))['messages'],512) for p in paths]
        for i,(name,messages,max_tokens) in enumerate(jobs):
            for mode in (list(modes) if i%2==0 else list(reversed(modes))):
                client.wait_idle()
                if client.get_json('/v1/lora').get('active','missing') is not None:raise ValueError('no LoRA required')
                if [x['id'] for x in client.get_json('/v1/models').get('data',[])]!=['Qwen3.5-9B']:raise ValueError('9B required')
                write(ftp,MODE,(mode+'\n').encode('ascii'));before=client.get_json('/v1/stats');started=time.monotonic()
                reply=client.post_json('/v1/chat/completions',{'messages':messages,'temperature':0,'seed':17,'max_tokens':max_tokens,'stream':False})
                client.wait_idle();after=client.get_json('/v1/stats')
                def delta(key):return stats_counter(after,key,True)-stats_counter(before,key,True)
                if delta('bench_mode_'+mode)!=1:raise ValueError('mode application not observed')
                row={'case_id':name,'mode':mode,'messages':messages,'sampling':{'temperature':0,'seed':17,'max_tokens':max_tokens},'answer':reply['choices'][0]['message']['content'],
                    'finish_reason':reply['choices'][0].get('finish_reason'),'usage':reply.get('usage'),'wall_seconds':time.monotonic()-started,
                    'mode_observed':True,'spec_proposed_delta':delta('spec_proposed'),'spec_kept_delta':delta('api_spec_kept'),'stats_before':before,'stats_after':after}
                if expected_version=='1.60':
                    policy=json.loads(fetch(ftp,'/data/garlic_swar_policy.json'))
                    wanted=1 if mode.endswith('_tuned') else (2 if mode.endswith('_prev') else 0)
                    if policy.get('policy')!=wanted or policy.get('profile_revision')!=1 or not policy.get('boot_tsc') or len(policy.get('shapes',[]))!=9 or not all(r.get('profiled') for r in policy['shapes']):raise ValueError('SWAR policy receipt missing or inconsistent')
                    row['swar_policy']=policy
                path=out/(name+'-'+mode+'.json');path.write_text(json.dumps(row,ensure_ascii=False,indent=2),encoding='utf-8');report['items'].append({'file':path.name,'case':name,'mode':mode});save()
                print(name,mode,row['finish_reason'],flush=True)
        report['complete']=True
    finally:
        client.wait_idle();current=fetch(ftp,MODE)
        if current not in tuple((m+'\n').encode('ascii') for m in modes)+(original,):raise RuntimeError('selector changed externally; restoration requires inspection')
        restore(ftp,MODE,original);report['restoration']='verified' if fetch(ftp,MODE)==original else 'failed';save()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for x in ['source','out','key-file','reference-messages']:p.add_argument('--'+x,type=Path,required=True)
    p.add_argument('--modes',nargs='+',choices=ALLOWED_MODES,default=['normal','fixed'])
    p.add_argument('--expected-version')
    a=p.parse_args();c=ProfilerClient('http://192.168.137.2:8080',load_key(a.key_file),timeout=180)
    f=ftplib.FTP();f.connect('192.168.137.2',2121,timeout=20);f.login()
    try:run(c,f,a.source,a.out,json.loads(a.reference_messages.read_text(encoding='utf-8')),a.modes,a.expected_version)
    finally:f.quit()


if __name__=='__main__':main()
