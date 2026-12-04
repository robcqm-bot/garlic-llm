"""Download catalogued knowledge artifacts with provenance and bounded resumption."""
from __future__ import annotations
import argparse
import concurrent.futures
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import time
import urllib.error
import urllib.request
import zipfile


def utc():return datetime.datetime.now(datetime.timezone.utc).isoformat()


def digest_file(path):
    with Path(path).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()


def container_check(path,fmt):
    if fmt=='pdf':
        with Path(path).open('rb') as f:header=f.read(1024)
        if b'%PDF-' not in header:raise ValueError('publisher returned non-PDF content; artifact not published')
    if fmt in ('zip_text','zip_xml','zip_html') and not zipfile.is_zipfile(path):
        raise ValueError('publisher returned an invalid ZIP; artifact not published')


def save(path,value):
    path=Path(path);temp=path.with_suffix(path.suffix+'.tmp')
    temp.write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n',encoding='utf-8');os.replace(temp,path)


def validate(source):
    if not re.fullmatch('[a-z0-9][a-z0-9_-]{0,95}',source['id']):raise ValueError('unsafe source ID')
    if source['format'] not in ('pdf','zip_text','zip_xml','zip_html','html','text','zim'):raise ValueError('unsupported artifact format')
    if not source['url'].startswith('https://') or not source.get('license') or not source.get('landing_url'):
        raise ValueError('source requires HTTPS, provenance and reuse terms')
    max_limit=64<<30 if source['format']=='zim' else 32<<30
    if type(source['max_bytes']) is not int or not 0<source['max_bytes']<=max_limit:raise ValueError('invalid download bound')
    if source.get('expected_sha256') and not re.fullmatch('[0-9a-f]{64}',source['expected_sha256']):raise ValueError('invalid upstream digest')


def fetch(source,root,attempts=3):
    validate(source);directory=Path(root)/'sources'/source['id'];directory.mkdir(parents=True,exist_ok=True)
    target=directory/('artifact.'+{'zip_text':'zip','zip_xml':'zip','zip_html':'zip'}.get(source['format'],source['format']))
    receipt=directory/'receipt.json';part=target.with_suffix(target.suffix+'.part');meta=part.with_suffix(part.suffix+'.json')
    if target.exists():
        if not receipt.exists():raise FileExistsError('existing artifact lacks provenance; preserve it')
        old=json.loads(receipt.read_text(encoding='utf-8'))
        if old['source']['url']!=source['url'] or digest_file(target)!=old['sha256']:raise ValueError('existing artifact changed')
        container_check(target,source['format'])
        return {'id':source['id'],'status':'verified_existing','bytes':target.stat().st_size}
    print(json.dumps({'id':source['id'],'status':'downloading'}),flush=True)
    last_error=None
    for attempt in range(attempts):
        try:
            offset=0;previous={}
            if part.exists():
                if not meta.exists():raise FileExistsError('unowned partial artifact')
                previous=json.loads(meta.read_text(encoding='utf-8'))
                if previous.get('url')!=source['url']:raise ValueError('partial source collision')
                offset=part.stat().st_size
            headers={'User-Agent':'GarlicKnowledge/0.1 (personal offline research)','Accept-Encoding':'identity'}
            if offset:
                headers['Range']=f'bytes={offset}-'
                if previous.get('etag') or previous.get('last_modified'):
                    headers['If-Range']=previous.get('etag') or previous['last_modified']
            request=urllib.request.Request(source['url'],headers=headers)
            with urllib.request.urlopen(request,timeout=35) as response:
                status=response.status;start=offset
                if offset and status==206:
                    match=re.fullmatch(r'bytes (\d+)-(\d+)/(\d+)',response.headers.get('Content-Range',''))
                    if not match or int(match[1])!=offset:raise ValueError('invalid resumed byte range')
                    total=int(match[3])
                    if previous.get('etag') and response.headers.get('ETag')!=previous['etag']:raise ValueError('resumed entity changed')
                elif status==200:
                    start=0;total=int(response.headers.get('Content-Length','0'))
                else:raise ValueError('unexpected HTTP status')
                if total>source['max_bytes'] or start>source['max_bytes']:raise ValueError('source exceeds declared bound')
                if shutil.disk_usage(directory).free<max(total-start,1<<20)+(1<<30):raise OSError('insufficient disk reserve')
                metadata={'url':source['url'],'etag':response.headers.get('ETag'),'last_modified':response.headers.get('Last-Modified'),'total':total}
                save(meta,metadata);count=start
                with part.open('ab' if start else 'wb') as out:
                    while True:
                        block=response.read(1<<20)
                        if not block:break
                        count+=len(block)
                        if count>source['max_bytes'] or (total and count>total):raise ValueError('oversized artifact')
                        out.write(block)
                    out.flush();os.fsync(out.fileno())
                if total and count!=total:raise OSError('incomplete artifact')
                resolved=response.url
            sha=digest_file(part)
            if source.get('expected_sha256') and sha!=source['expected_sha256']:
                rejected=part.with_suffix(part.suffix+'.sha-mismatch-'+sha[:12]);part.rename(rejected)
                raise ValueError('publisher checksum mismatch; rejected artifact retained')
            container_check(part,source['format'])
            result={'schema_version':1,'source':source,'resolved_url':resolved,'bytes':count,'sha256':sha,
                    'publisher_checksum_verified':bool(source.get('expected_sha256')),'retrieved_utc':utc(),**metadata}
            # Publish only after all integrity checks. A crash between rename and
            # receipt refuses adoption instead of inventing missing provenance.
            part.rename(target);save(receipt,result)
            print(json.dumps({'id':source['id'],'status':'downloaded','bytes':count,'sha256':sha}),flush=True)
            return {'id':source['id'],'status':'downloaded','bytes':count}
        except (urllib.error.URLError,TimeoutError,OSError) as error:
            if isinstance(error,FileExistsError):raise
            if isinstance(error,urllib.error.HTTPError) and error.code in (400,401,403,404,410):raise
            last_error=error
            if attempt+1<attempts:time.sleep(min(2**attempt,4))
    raise RuntimeError('download transport failed after bounded attempts') from last_error


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--catalog',type=Path,required=True)
    p.add_argument('--root',type=Path,required=True);p.add_argument('--workers',type=int,default=4)
    p.add_argument('--only',nargs='*');p.add_argument('--skip-archives',action='store_true');p.add_argument('--report',type=Path,required=True)
    a=p.parse_args();catalog=json.loads(a.catalog.read_text(encoding='utf-8'));sources=catalog['sources']
    if not 1<=a.workers<=6:raise ValueError('bounded worker count required')
    selected=[s for s in sources if (not a.only or s['id'] in a.only) and (not a.skip_archives or s.get('indexable',True))]
    if len({s['id'] for s in sources})!=len(sources):raise ValueError('duplicate source IDs')
    for s in selected:validate(s)
    a.root.mkdir(parents=True,exist_ok=True);results=[]
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.workers) as pool:
        futures={pool.submit(fetch,s,a.root):s['id'] for s in selected}
        for future in concurrent.futures.as_completed(futures):
            try:results.append(future.result())
            except Exception as error:
                item={'id':futures[future],'status':'failed','error_type':type(error).__name__,'error':str(error)[:240]}
                results.append(item);print(json.dumps(item),flush=True)
            a.report.parent.mkdir(parents=True,exist_ok=True);save(a.report,{'schema_version':1,'root':str(a.root),'results':results,'terminal':False})
    save(a.report,{'schema_version':1,'root':str(a.root),'results':results,'terminal':True})
    return int(any(r['status']=='failed' for r in results))


if __name__=='__main__':raise SystemExit(main())
