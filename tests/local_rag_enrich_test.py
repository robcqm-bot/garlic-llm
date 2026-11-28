import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc import local_rag_enrich as enrich

TEXT='A transformer transfers electrical energy between circuits by electromagnetic induction. It does not create energy.'


def answer():
    return dict(summary_es='Un transformador transfiere energía eléctrica.',keywords_es=['transformador','inducción'],
                keywords_en=['transformer','induction'],supporting_quotes=['A transformer transfers electrical energy between circuits'])


class Client:
    active=None;model='Qwen3.5-9B';raw=None
    def wait_idle(self):pass
    def get_json(self,path):
        return {'/v1/models':{'data':[{'id':self.model}]},'/v1/lora':{'active':self.active},'/v1/stats':{},'/openapi.json':{'info':{'version':'fixture'}}}[path]
    def post_json(self,path,payload):
        self.payload=payload
        return {'choices':[{'finish_reason':'stop','message':{'content':self.raw or json.dumps(answer())}}]}


def plan():
    return dict(kind='local_ps4_rag_enrichment_plan',expected_model='Qwen3.5-9B',
                system_prompt_sha256=hashlib.sha256(enrich.SYSTEM.encode()).hexdigest(),
                items=[dict(key='test-key',source='synthetic',title='Synthetic reference',locator='test',text=TEXT,text_sha256=hashlib.sha256(TEXT.encode()).hexdigest())])


class EnrichmentTests(unittest.TestCase):
    def test_hosted_endpoints_and_unreviewed_model_profiles_are_refused(self):
        for url in ['https://api.anthropic.com','https://api.openai.com/v1','http://public.example/v1','http://user:password@192.168.137.2:8080']:
            with self.assertRaises(ValueError):enrich.local_url(url)
        self.assertEqual(enrich.local_url('http://192.168.137.2:8080'),'http://192.168.137.2:8080')
        with tempfile.TemporaryDirectory() as temp:
            c=Client();c.model='Qwen3.5-4B'
            with self.assertRaises(ValueError):enrich.run(c,plan(),Path(temp)/'out')
            self.assertFalse(hasattr(c,'payload'))

    def test_invented_quotes_wrong_schema_and_duplicate_fields_are_rejected(self):
        good=answer();self.assertEqual(enrich.validate_answer(json.dumps(good),TEXT),good)
        for value in [dict(good,supporting_quotes=['An invented sentence not in the original reference']),dict(good,keywords_en=['x']*9),dict(good,execute='dangerous'),dict(good,summary_es='')]:
            with self.assertRaises(ValueError):enrich.validate_answer(json.dumps(value),TEXT)
        with self.assertRaises(ValueError):enrich.validate_answer(json.dumps(good)[:-1]+',"summary_es":"duplicate"}',TEXT)

    def test_valid_output_stays_candidate_and_bad_output_remains_recorded(self):
        with tempfile.TemporaryDirectory() as temp:
            c=Client();result=enrich.run(c,plan(),Path(temp)/'valid')
            self.assertTrue(result['complete']);self.assertEqual(result['quote_checked_candidates'],1)
            self.assertFalse(result['hosted_model_calls']);self.assertFalse(result['promoted_to_library'])
            self.assertFalse(result['items'][0]['semantic_faithfulness_verified'])
            c=Client();c.raw='not valid JSON';result=enrich.run(c,plan(),Path(temp)/'bad')
            self.assertTrue(result['complete']);self.assertEqual(result['quote_checked_candidates'],0)
            self.assertEqual(result['items'][0]['status'],'rejected')
            changed=plan();changed['items'][0]['text']+=' tampered'
            with self.assertRaises(ValueError):enrich.run(Client(),changed,Path(temp)/'tampered')


if __name__=='__main__':unittest.main()
