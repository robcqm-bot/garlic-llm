import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch
from urllib.error import HTTPError
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc.rag_kiwix import Kiwix,article_fragments
from pc import rag_assistant as assistant

CONFIG={'book':'artifact','uuid':'urn:uuid:approved','source_id':'wiki','edition':'2026-10',
        'archive_sha256':'a'*64,'license':'CC BY-SA'}
CATALOG=b'<feed xmlns="http://www.w3.org/2005/Atom"><entry><id>urn:uuid:approved</id><link href="/content/artifact"/></entry></feed>'
RESULT=b'<rss><channel><item><title>Cloroplasto</title><link>/content/artifact/Cloroplasto</link></item></channel></rss>'
ARTICLE=('<html><nav>Noise</nav><p>Cloroplasto: la fotosintesis transforma energia en las plantas.</p>'*20+'</html>').encode()


class ReaderTests(unittest.TestCase):
    def test_sections_and_tables_do_not_bleed_into_each_other(self):
        rows=article_fragments('<h2>Measurement</h2><p>Direct explanation of the measured quantity. '*4+'</p><table><tr><th>Storage capacity</th></tr><tr><td>150</td></tr></table><table class="navbox"><tr><td>Hidden navigation</td></tr></table><h2>Other topic</h2><p>Unrelated prose remains separate. '*4+'</p>')
        self.assertTrue(any(m['kind']=='table_or_figure' and '150' in t for t,m in rows))
        tail=next((t,m) for t,m in rows if 'Unrelated prose' in t)
        self.assertEqual(tail[1]['kind'],'prose');self.assertEqual(tail[1]['heading'],'Other topic')
        self.assertNotIn('150',tail[0]);self.assertNotIn('Hidden navigation',' '.join(t for t,m in rows))

    def test_verified_offline_evidence_and_critical_domain_exclusion(self):
        reader=Kiwix(CONFIG)
        with patch.object(reader,'read',side_effect=[CATALOG,RESULT,ARTICLE]) as read:
            hits=reader.search('cloroplasto',4,'botany')
            self.assertTrue(hits);self.assertEqual(read.call_count,3)
            self.assertNotIn('Noise',hits[0]['text']);self.assertIn('Cloroplasto',hits[0]['text'])
            self.assertEqual(hits[0]['metadata']['artifact_sha256'],'a'*64)
            self.assertEqual(hits[0]['url'],'https://es.wikipedia.org/wiki/Cloroplasto')
            self.assertEqual(reader.search('cloroplasto',4,'medicine'),[])
            self.assertEqual(read.call_count,3)

    def test_foreign_links_wrong_archive_and_remote_reader_refused(self):
        for url in ['http://192.168.137.2:18080','http://localhost:18080','https://127.0.0.1','http://127.0.0.1@evil.test']:
            with self.assertRaises(ValueError):Kiwix(CONFIG,url)
        reader=Kiwix(CONFIG)
        with patch.object(reader,'read',return_value=CATALOG.replace(b'approved',b'other')):
            with self.assertRaises(ValueError):reader.search('cloroplasto')
        for link in ['https://evil.test/article','//evil.test/a','/content/artifact/../secret']:
            reader=Kiwix(CONFIG)
            result=RESULT.replace(b'/content/artifact/Cloroplasto',link.encode())
            with patch.object(reader,'read',side_effect=[CATALOG,result]) as read:
                with self.assertRaises(ValueError):reader.search('cloroplasto')
                self.assertEqual(read.call_count,2)

    def test_institutional_passages_retain_room_in_fusion(self):
        wiki=Kiwix(CONFIG);wiki.verified=True
        hit=dict(key='official',source='official',locator='page:1',text='Evidence',url='https://example.test',metadata={'title':'Official'})
        extras=[dict(hit,key='wiki'+str(i),source='wiki',metadata={'title':'Wiki','retrieval':'kiwix-offline'}) for i in range(4)]
        with patch.object(assistant,'search',return_value=[hit]),patch.object(wiki,'search',return_value=extras):
            hits=assistant.fused('index',['question'],'botany',4,False,wiki)
            self.assertIn('official',[h['key'] for h in hits])
            self.assertLessEqual(sum(h['source']=='wiki' for h in hits),2)

    def test_multi_zim_library_routing_verification_and_critical_gate(self):
        from pc.rag_kiwix import KiwixLibrary
        lib_cfg={'books':[
            {'book':'wiki_es','uuid':'urn:uuid:es','source_id':'wiki-es','edition':'2026-10','archive_sha256':'a'*64,'license':'CC BY-SA','domains':[],'priority':50},
            {'book':'devdocs_c.2026-10','uuid':'urn:uuid:c','source_id':'devdocs-c','edition':'2026-10','archive_sha256':'b'*64,'license':'MIT','domains':['programming'],'priority':10,'base_url':'https://devdocs.io/c/'},
            {'book':'wikimed_es','uuid':'urn:uuid:med','source_id':'wikimed-es','edition':'2026-10','archive_sha256':'c'*64,'license':'CC BY-SA','domains':['medicine'],'allow_critical':True,'priority':5},
        ]}
        lib=KiwixLibrary(lib_cfg)
        multi_cat=(b'<feed xmlns="http://www.w3.org/2005/Atom">'
                   b'<entry><id>urn:uuid:es</id><link href="/content/wiki_es"/></entry>'
                   b'<entry><id>urn:uuid:c</id><link href="/content/devdocs_c.2026-10"/></entry>'
                   b'<entry><id>urn:uuid:med</id><link href="/content/wikimed_es"/></entry></feed>')
        c_res=b'<rss><channel><item><title>printf</title><link>/content/devdocs_c.2026-10/printf</link></item></channel></rss>'
        c_art=('<html><h1>printf</h1><p>Formatted C output function in stdio.h. '*8+'</p></html>').encode()
        med_res=b'<rss><channel><item><title>Insulina</title><link>/content/wikimed_es/Insulina</link></item></channel></rss>'
        med_art=('<html><h1>Insulina</h1><p>Hormona reguladora de la glucosa sanguinea. '*8+'</p></html>').encode()
        with patch.object(lib,'read',return_value=multi_cat):
            lib.verify()
        self.assertTrue(lib.verified)
        self.assertEqual([c['source_id'] for c,_ in lib.select_books('programming')],['devdocs-c','wiki-es'])
        self.assertEqual([c['source_id'] for c,_ in lib.select_books('medicine')],['wikimed-es'])
        self.assertEqual(lib.select_books('survival'),[])
        empty_res=b'<rss><channel></channel></rss>'
        with patch.object(lib.entries[1][1],'read',side_effect=[c_res,c_art]),patch.object(lib.entries[0][1],'read',return_value=empty_res):
            hits=lib.search('printf',2,'programming')
        self.assertTrue(hits and hits[0]['source']=='devdocs-c')
        self.assertEqual(hits[0]['url'],'https://devdocs.io/c/printf')
        with patch.object(lib.entries[2][1],'read',side_effect=[med_res,med_art]):
            mhits=lib.search('insulina',2,'medicine')
        self.assertTrue(mhits and mhits[0]['tier']==2)
        bad=KiwixLibrary({'books':[lib_cfg['books'][0],{'book':'missing','uuid':'urn:uuid:nope','source_id':'missing','edition':'1','archive_sha256':'d'*64,'license':'CC0'}]})
        with patch.object(bad,'read',return_value=multi_cat),self.assertRaises(ValueError):
            bad.verify()

    def test_multilingual_search_400_falls_back_to_suggest(self):
        mul_cfg={**CONFIG,'book':'es_mul','source_id':'es-mul','domains':['culture']}
        mul_cat=b'<feed xmlns="http://www.w3.org/2005/Atom"><entry><id>urn:uuid:approved</id><link href="/content/es_mul"/></entry></feed>'
        sug_json=json.dumps([{'kind':'path','path':'questions/1/subjuntivo','value':'Subjuntivo de traer'}]).encode()
        art_html=('<html><h1>Subjuntivo</h1><p>Modo verbal del espanol usado en contextos volitivos. '*8+'</p></html>').encode()
        reader=Kiwix(mul_cfg)
        http_400=HTTPError('http://127.0.0.1:18080/search',400,'Bad Request',{},None)
        with patch.object(reader,'read',side_effect=[mul_cat,http_400,sug_json,art_html]) as read:
            hits=reader.search('subjuntivo',2,'culture')
            self.assertTrue(hits)
            self.assertEqual(hits[0]['source'],'es-mul')
            self.assertEqual(hits[0]['metadata']['title'],'Subjuntivo de traer')
            self.assertEqual(read.call_count,4)
        bad_sug=json.dumps([{'kind':'path','path':'../../etc/passwd','value':'Bad'}]).encode()
        reader_bad=Kiwix(mul_cfg);reader_bad.verified=True
        with patch.object(reader_bad,'read',side_effect=[http_400,bad_sug]):
            with self.assertRaises(ValueError):
                reader_bad.search('subjuntivo',2,'culture')


if __name__=='__main__':unittest.main()
