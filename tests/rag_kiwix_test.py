import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc.rag_kiwix import Kiwix
from pc import rag_assistant as assistant

CONFIG={'book':'artifact','uuid':'urn:uuid:approved','source_id':'wiki','edition':'2026-10',
        'archive_sha256':'a'*64,'license':'CC BY-SA'}
CATALOG=b'<feed xmlns="http://www.w3.org/2005/Atom"><entry><id>urn:uuid:approved</id><link href="/content/artifact"/></entry></feed>'
RESULT=b'<rss><channel><item><title>Cloroplasto</title><link>/content/artifact/Cloroplasto</link></item></channel></rss>'
ARTICLE=('<html><nav>Noise</nav><p>Cloroplasto: la fotosintesis transforma energia en las plantas.</p>'*20+'</html>').encode()


class ReaderTests(unittest.TestCase):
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


if __name__=='__main__':unittest.main()
