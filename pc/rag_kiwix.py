"""Read bounded, attributed Wikipedia passages from the approved loopback reader."""
from __future__ import annotations
import hashlib
import ipaddress
import json
import re
from pathlib import Path
from urllib.parse import quote,unquote,urlsplit,urlencode
from urllib.request import build_opener,HTTPRedirectHandler,ProxyHandler
import xml.etree.ElementTree as ET

try:
    from pc.rag_library import html_text,chunks,terms
except ModuleNotFoundError:
    from rag_library import html_text,chunks,terms


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self,*args,**kwargs):raise ValueError('reader redirect refused')


class Kiwix:
    def __init__(self,config,url='http://127.0.0.1:18080'):
        parsed=urlsplit(url)
        if parsed.scheme!='http' or parsed.username or parsed.password or parsed.path not in ('','/') or parsed.query or parsed.fragment:
            raise ValueError('plain loopback reader URL required')
        try:valid=ipaddress.ip_address(parsed.hostname).is_loopback
        except ValueError:valid=False
        if not valid:raise ValueError('numeric loopback reader required')
        self.url=url.rstrip('/');self.config=dict(config);self.opener=build_opener(ProxyHandler({}),NoRedirect())
        book=self.config['book']
        if not book or any(c not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-' for c in book):
            raise ValueError('invalid book identifier')
        self.verified=False;self.cache={}

    def read(self,path,limit=4<<20):
        if not path.startswith('/') or path.startswith('//'):raise ValueError('reader-relative path required')
        with self.opener.open(self.url+path,timeout=30) as response:
            raw=response.read(limit+1)
        if len(raw)>limit:raise ValueError('reader response exceeds bound')
        return raw

    def verify(self):
        raw=self.read('/catalog/v2/entries?count=100',1<<20)
        root=ET.fromstring(raw);ns={'a':'http://www.w3.org/2005/Atom'}
        entries=root.findall('a:entry',ns)
        target='/content/'+self.config['book']
        if not any(e.findtext('a:id',namespaces=ns)==self.config['uuid'] and any(l.get('href')==target for l in e.findall('a:link',ns)) for e in entries):
            raise ValueError('reader archive identity mismatch')
        self.verified=True

    def search(self,query,k=4,domain=None):
        # Wikipedia is supplementary; critical domains retain institutional-only retrieval.
        if domain in ('medicine','survival','food_preservation'):return []
        if not 1<=k<=8 or not 1<=len(query)<=3000:raise ValueError('bounded query required')
        if not self.verified:self.verify()
        query=' '.join(terms(query)[:12])
        if not query:return []
        if (query,k,domain) in self.cache:return self.cache[query,k,domain]
        params=urlencode({'content':self.config['book'],'pattern':query,'format':'xml','pageLength':min(k,4)})
        root=ET.fromstring(self.read('/search?'+params,1<<20));hits=[]
        prefix='/content/'+self.config['book']+'/'
        words=set(terms(query))
        for item in root.findall('./channel/item')[:min(k,4)]:
            path=item.findtext('link','');parsed=urlsplit(path)
            if parsed.scheme or parsed.netloc or parsed.query or parsed.fragment or not path.startswith(prefix):
                raise ValueError('foreign article link refused')
            article=unquote(path[len(prefix):])
            if not article or any(p in ('.','..') for p in article.split('/')):raise ValueError('invalid article path')
            raw=self.read(path);text=html_text(raw.decode('utf-8'))
            candidates=list(chunks(text));ranked=sorted(enumerate(candidates),key=lambda pair:(-len(words & set(re.findall(r'[^\W_]+',pair[1].lower()))),pair[0]))
            for ordinal,part in ranked[:2]:
                key='K'+hashlib.sha256((self.config['archive_sha256']+'\0'+article+'\0'+str(ordinal)+'\0'+part).encode()).hexdigest()[:16]
                hits.append({'key':key,'source':self.config['source_id'],'domain':domain or 'culture','tier':3,'historical':0,
                    'locator':article+':chunk:'+str(ordinal),'url':'https://es.wikipedia.org/wiki/'+quote(article,safe='/_()'),
                    'text':part,'metadata':{'title':item.findtext('title',article),'edition':self.config['edition'],
                        'artifact_sha256':self.config['archive_sha256'],'license':self.config['license'],'reader_url':self.url,
                        'article_html_sha256':hashlib.sha256(raw).hexdigest(),'retrieval':'kiwix-offline'}})
        self.cache[query,k,domain]=hits[:k]
        return hits[:k]


def load(config,url='http://127.0.0.1:18080'):
    return Kiwix(json.loads(Path(config).read_text(encoding='utf-8')),url)
