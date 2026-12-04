"""Provenance-preserving local knowledge retrieval; the PS4 model stays unchanged."""
from __future__ import annotations
import argparse
import hashlib
from html.parser import HTMLParser
import json
from pathlib import Path
import re
import sqlite3
import unicodedata
import xml.etree.ElementTree as ET
import zipfile

try:
    from pc.knowledge_corpus import digest_file
except ModuleNotFoundError:
    from knowledge_corpus import digest_file

STOP=set('de del la las el los un una unos unas y o en a al por para con sin es son se su sus que como cual cuales qué cómo cuál what which how is are the a an of to in on for and or by with'.split())
EXTRACTION_PROFILE='v3-sections-stored-fts'


class Text(HTMLParser):
    def __init__(self):super().__init__(convert_charrefs=True);self.stack=[];self.parts=[]
    def handle_starttag(self,tag,attrs):
        values=dict(attrs);classes=values.get('class','')
        skip=(self.stack and self.stack[-1][1]) or tag in ('script','style','nav','footer','header','form','noscript','svg') or any(c in classes.split() for c in ('navbox','mw-editsection','sidebar','metadata'))
        if not skip and tag in ('p','div','section','li','h1','h2','h3','h4','tr','br','pre'):self.parts.append('\n')
        if tag not in ('br','hr','img','input','meta','link','source','wbr','area','base','embed','param','col'):self.stack.append((tag,bool(skip)))
    def handle_endtag(self,tag):
        for i in range(len(self.stack)-1,-1,-1):
            if self.stack[i][0]==tag:
                if not self.stack[i][1] and tag in ('p','div','section','li','h1','h2','h3','h4','tr','pre'):self.parts.append('\n')
                del self.stack[i:];break
    def handle_data(self,data):
        if not self.stack or not self.stack[-1][1]:self.parts.append(data)


def clean(text):
    text=unicodedata.normalize('NFC',text).replace('\r\n','\n').replace('\r','\n').replace('\x00','')
    return re.sub('\n{3,}','\n\n','\n'.join(line.rstrip() for line in text.splitlines())).strip()


def html_text(value):
    parser=Text();parser.feed(value);return clean(''.join(parser.parts))


def chunks(text,size=1500,overlap=180):
    if not 0<=overlap<size or size<200:raise ValueError('invalid chunk geometry')
    text=clean(text);start=0
    while start<len(text):
        end=min(start+size,len(text))
        if end<len(text):
            cut=max(text.rfind('\n',start+size//2,end),text.rfind(' ',start+size//2,end))
            if cut>start:end=cut
        part=text[start:end].strip()
        if len(part)>=60:yield part
        if end==len(text):break
        start=max(start+1,end-overlap)


def units(path,source):
    fmt=source['format']
    if fmt=='pdf':
        import fitz  # already installed; no new runtime or console dependency.
        with fitz.open(path) as document:
            for page in document:
                # Text blocks avoid the synthetic horizontal padding of sorted text.
                text='\n\n'.join(block[4] for block in page.get_text('blocks',sort=True) if block[6]==0)
                yield f'page:{page.number+1}',clean(text),source['url']+'#page='+str(page.number+1)
    elif fmt=='text':
        yield 'document',clean(path.read_text(encoding='utf-8',errors='replace')),source['landing_url']
    elif fmt=='html':
        raw=path.read_text(encoding='utf-8',errors='replace');revision=re.search(r'(?:revision/|oldid=)(\d+)',raw)
        yield 'revision:'+revision[1] if revision else 'document',html_text(raw),source['landing_url']
    elif fmt in ('zip_text','zip_xml','zip_html'):
        with zipfile.ZipFile(path) as archive:
            total=0
            exts=('.txt','.md','.rst') if fmt=='zip_text' else (('.html','.htm') if fmt=='zip_html' else ('.xml',))
            for member in archive.infolist():
                if member.is_dir() or not member.filename.lower().endswith(exts):continue
                total+=member.file_size
                if member.file_size>32<<20 or total>512<<20:raise ValueError('archive extraction exceeds bound')
                raw=archive.read(member)
                if fmt=='zip_text':
                    yield member.filename,clean(raw.decode('utf-8',errors='replace')),source['landing_url']
                elif fmt=='zip_html':
                    yield member.filename,html_text(raw.decode('utf-8',errors='replace')),source['landing_url']
                else:
                    if b'<!ENTITY' in raw:raise ValueError('entity declarations refused')
                    tree=ET.fromstring(raw)
                    for topic in tree.iter('health-topic'):
                        summary=topic.find('full-summary')
                        if summary is None:continue
                        title=topic.attrib.get('title','');text=html_text(''.join(summary.itertext()))
                        yield 'topic:'+topic.attrib.get('id','')+':'+title,title+'\n'+text,topic.attrib.get('url',source['landing_url'])
    else:raise ValueError('archive requires an additional reader; not falsely marked indexed')


def structured_units(path,source):
    try:from pc.rag_structure import pdf_records,fragments
    except ModuleNotFoundError:from rag_structure import pdf_records,fragments
    if source['format']=='pdf':
        for ordinal,(text,meta) in enumerate(fragments(pdf_records(path))):
            first=meta['first_page'];last=meta['last_page']
            if meta.get('heading','').lower() in ('contents','table of contents','índice','contenido'):meta['kind']='contents'
            yield f'page:{first}:fragment:{ordinal}',clean(text),source['url']+'#page='+str(first),{**meta,'page_range':[first,last]}
    else:
        for locator,text,url in units(path,source):
            heading='';records=[]
            for paragraph in re.split(r'\n\s*\n',text):
                paragraph=paragraph.strip('\n').rstrip()
                if not paragraph.strip():continue
                if not paragraph.startswith((' ','\t')) and len(paragraph)<120 and '\n' not in paragraph and not re.search(r'[.;,:]$',paragraph):heading=paragraph
                records.append((paragraph,{'kind':'prose','heading':heading,'page':0,'preserve_indentation':source['format']=='zip_text'}))
            for ordinal,(part,meta) in enumerate(fragments(records)):
                yield locator+':fragment:'+str(ordinal),part,url,meta


def connect(path):
    c=sqlite3.connect(path);c.row_factory=sqlite3.Row
    c.executescript('''PRAGMA journal_mode=WAL;
    CREATE TABLE IF NOT EXISTS sources(id TEXT PRIMARY KEY, artifact_sha TEXT NOT NULL, metadata TEXT NOT NULL);
    CREATE TABLE IF NOT EXISTS chunks(id INTEGER PRIMARY KEY, key TEXT UNIQUE NOT NULL, source TEXT NOT NULL,
       domain TEXT NOT NULL, historical INTEGER NOT NULL, tier INTEGER NOT NULL, locator TEXT NOT NULL,
       url TEXT NOT NULL, text TEXT NOT NULL, structure TEXT NOT NULL DEFAULT '{}');
    CREATE VIRTUAL TABLE IF NOT EXISTS search USING fts5(text,tokenize='unicode61 remove_diacritics 2');''')
    return c


def ingest(root,index,source_ids=None):
    index=Path(index);index.parent.mkdir(parents=True,exist_ok=True)
    if index.exists():
        existing=sqlite3.connect('file:'+index.resolve().as_posix()+'?mode=ro',uri=True)
        try:
            tables={r[0] for r in existing.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if 'sources' in tables and existing.execute('SELECT COUNT(*) FROM sources').fetchone()[0]:
                profile=existing.execute('SELECT version FROM extraction_profile').fetchall() if 'extraction_profile' in tables else []
                if profile!=[(EXTRACTION_PROFILE,)]:raise ValueError('extraction policy changed; build a new versioned index')
        finally:existing.close()
    connection=connect(index);report=[]
    try:
        connection.execute('CREATE TABLE IF NOT EXISTS extraction_profile(version TEXT NOT NULL)')
        profile=connection.execute('SELECT version FROM extraction_profile').fetchall()
        if (profile and [r[0] for r in profile]!=[EXTRACTION_PROFILE]) or (not profile and connection.execute('SELECT COUNT(*) FROM sources').fetchone()[0]):
            raise ValueError('extraction policy changed; build a new versioned index')
        if not profile:
            connection.execute('INSERT INTO extraction_profile VALUES(?)',(EXTRACTION_PROFILE,));connection.commit()
        for receipt_path in sorted((Path(root)/'sources').glob('*/receipt.json')):
            receipt=json.loads(receipt_path.read_text(encoding='utf-8'));source=receipt['source']
            if source_ids is not None and source['id'] not in source_ids:continue
            if not source.get('indexable',True):continue
            existing=connection.execute('SELECT artifact_sha FROM sources WHERE id=?',(source['id'],)).fetchone()
            if existing:
                if existing[0]!=receipt['sha256']:raise ValueError('source revision changed; build a new versioned index')
                continue
            artifact=receipt_path.parent/('artifact.'+{'zip_text':'zip','zip_xml':'zip','zip_html':'zip'}.get(source['format'],source['format']))
            if artifact is None or artifact.stat().st_size!=receipt['bytes'] or digest_file(artifact)!=receipt['sha256']:
                raise ValueError('artifact missing or failed hash verification')
            count=0;sparse=0;replaced=0
            try:
                with connection:
                    for locator,text,url,structure in structured_units(artifact,source):
                        if len(text)<60:sparse+=1;continue
                        replaced+=text.count('\ufffd')
                        if text.count('\ufffd')/len(text)>.01:raise ValueError('extraction replacement rate exceeds quality threshold')
                        for ordinal,part in enumerate([text]):
                            key='K'+hashlib.sha256((source['id']+'\0'+locator+'\0'+str(ordinal)+'\0'+part).encode()).hexdigest()[:16]
                            cursor=connection.execute('INSERT INTO chunks(key,source,domain,historical,tier,locator,url,text,structure) VALUES(?,?,?,?,?,?,?,?,?)',
                                (key,source['id'],source['domain'],int(source.get('historical',False)),source.get('tier',2),locator,url,part,json.dumps(structure,ensure_ascii=False)))
                            connection.execute('INSERT INTO search(rowid,text) VALUES(?,?)',(cursor.lastrowid,structure.get('heading','')+'\n'+part));count+=1
                    if not count:raise ValueError('no usable text extracted; source not marked indexed')
                    metadata={**source,'artifact_sha256':receipt['sha256'],'retrieved_utc':receipt['retrieved_utc'],
                              'chunks':count,'sparse_units':sparse,'replacement_characters':replaced,'extraction_profile':EXTRACTION_PROFILE}
                    connection.execute('INSERT INTO sources VALUES(?,?,?)',(source['id'],receipt['sha256'],json.dumps(metadata,ensure_ascii=False)))
                item={'source':source['id'],'chunks':count,'sparse_units':sparse,'status':'indexed'}
            except (ValueError,zipfile.BadZipFile,ET.ParseError,RuntimeError) as error:
                item={'source':source['id'],'status':'extraction_failed','error_type':type(error).__name__,'error':str(error)[:180]}
            report.append(item);print(json.dumps(item),flush=True)
        connection.execute("INSERT INTO search(search) VALUES('optimize')");connection.commit()
        summary={'sources':connection.execute('SELECT COUNT(*) FROM sources').fetchone()[0],
                 'chunks':connection.execute('SELECT COUNT(*) FROM chunks').fetchone()[0],
                 'domains':{r[0]:r[1] for r in connection.execute('SELECT domain,COUNT(*) FROM chunks GROUP BY domain')},'ingested':report}
        return summary
    finally:connection.close()


def terms(query):
    result=[]
    for word in re.findall(r'[^\W_]+',query.lower(),flags=re.UNICODE):
        if len(word)>1 and word not in STOP and word not in result:result.append(word[:64])
    return result[:24]


def search(index,query,domain=None,k=4,historical=False):
    words=terms(query)
    if not words:return []
    if not 1<=k<=12:raise ValueError('bounded retrieval required')
    match=' OR '.join('"'+w.replace('"','""')+'"' for w in words)
    connection=sqlite3.connect('file:'+Path(index).resolve().as_posix()+'?mode=ro',uri=True);connection.row_factory=sqlite3.Row
    try:
        where='search MATCH ?';args=[match]
        if domain:where+=' AND c.domain=?';args.append(domain)
        if not historical:where+=' AND c.historical=0'
        if domain in ('medicine','survival','food_preservation'):where+=' AND c.tier<=2'
        rows=connection.execute('SELECT c.*,s.metadata,bm25(search) AS score FROM search JOIN chunks c ON c.id=search.rowid JOIN sources s ON s.id=c.source WHERE '+where+' ORDER BY score LIMIT 100',args).fetchall()
        # Diversity prevents one repeated chapter from occupying all context.
        selected=[];seen={}
        for row in rows:
            structure=json.loads(dict(row).get('structure','{}'))
            if structure.get('kind')=='contents':continue
            signature=(row['source'],row['locator'])
            if seen.get(signature,0)>=2:continue
            seen[signature]=seen.get(signature,0)+1;value=dict(row);value['metadata']=json.loads(value['metadata']);value['structure']=json.loads(value.get('structure','{}'));selected.append(value)
            if len(selected)==k:break
        return selected
    finally:connection.close()


def context(hits,max_chars=6500):
    output=[];used=0
    for hit in hits:
        edition=hit['metadata'].get('source_updated',hit['metadata'].get('edition','no especificada'))
        historical='sí' if hit.get('historical') else 'no'
        structure=hit.get('structure',{});section=' / '.join(dict.fromkeys(s for s in (structure.get('chapter',''),structure.get('heading','')) if s));kind=structure.get('kind','prose')
        label=f"\nSección: {section} | Tipo: {kind}" if section or kind!='prose' else ''
        if structure.get('page_range'):label+=' | Páginas: '+str(structure['page_range'])
        if kind!='prose':label+=' | Las cifras solo describen esta tabla/figura; no trasladarlas a otra magnitud.'
        block=f"[{hit['key']}] {hit['metadata']['title']} | {hit['locator']} | {hit['url']}\nEdición: {edition} | Marcada histórica: {historical}{label}\n{hit['text']}"
        if used+len(block)>max_chars:break
        output.append(block);used+=len(block)
    return '\n\n'.join(output)


def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='command',required=True)
    ing=sub.add_parser('ingest');ing.add_argument('--root',type=Path,required=True);ing.add_argument('--index',type=Path,required=True);ing.add_argument('--report',type=Path,required=True);ing.add_argument('--only',nargs='+')
    se=sub.add_parser('search');se.add_argument('--index',type=Path,required=True);se.add_argument('--query',required=True);se.add_argument('--domain');se.add_argument('--k',type=int,default=4);se.add_argument('--historical',action='store_true')
    a=p.parse_args()
    if a.command=='ingest':
        result=ingest(a.root,a.index,set(a.only) if a.only else None);a.report.parent.mkdir(parents=True,exist_ok=True);a.report.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
        print(json.dumps({k:v for k,v in result.items() if k!='ingested'}))
    else:print(json.dumps(search(a.index,a.query,a.domain,a.k,a.historical),ensure_ascii=False,indent=2))


if __name__=='__main__':main()
