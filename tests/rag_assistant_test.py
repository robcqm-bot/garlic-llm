import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc import rag_assistant as assistant

HIT=dict(key='K0123456789abcdef',source='official',locator='section:rank',url='https://example.test/reference',
         text='The rank function leaves gaps after ties, whereas dense_rank does not leave gaps.',metadata={'title':'Independent reference'})


class Client:
    answer='RANK deja huecos; DENSE_RANK no. [S1]'
    expand='{"es":["rango","empates"],"en":["rank","ties"]}'
    model='Qwen3.5-9B'
    def __init__(self):self.calls=[]
    def wait_idle(self):pass
    def get_json(self,path):return {'/v1/models':{'data':[{'id':self.model}]},'/v1/lora':{'active':None}}[path]
    def post_json(self,path,payload):
        self.calls.append(payload)
        raw=self.expand if len(self.calls)==1 and payload['messages'][0]['content']==assistant.EXPAND_SYSTEM else self.answer
        return {'choices':[{'finish_reason':'stop','message':{'content':raw}}]}


class AssistantTests(unittest.TestCase):
    def test_paired_collector_freezes_policy_and_alternates_conditions(self):
        import tempfile
        from pc import rag_knowledge_collect as collector
        protocol={'cases':[{'id':'alpha','question':'First','domain':'science'},{'id':'beta','question':'Second','domain':'science'}],
                  'pipeline':{'gpu_rerank':True,'numeric_audit':True}}
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);index=root/'index';index.write_bytes(b'frozen fixture')
            with patch.object(collector,'ask',return_value={'answer_complete':True}) as ask:
                collector.collect(object(),index,protocol,root/'results',None)
            self.assertEqual([c.kwargs['rag'] for c in ask.call_args_list],[False,True,True,False])
            self.assertTrue(all(c.kwargs['verify_numbers'] and c.kwargs['max_tokens']==512 for c in ask.call_args_list))
            plan=json.loads((root/'results/plan.json').read_text(encoding='utf-8'))
            self.assertIn('rag_numbers.py',plan['software_sha256']);self.assertEqual(plan['answer_system'],assistant.ANSWER_SYSTEM)
            self.assertTrue(json.loads((root/'results/collection.json').read_text())['complete'])
            with self.assertRaises(ValueError):collector.collect(object(),index,{'cases':[{'id':'../escape'}]},root/'bad',None)
            self.assertFalse((root/'bad').exists())

    def test_local_expansion_original_evidence_and_short_citations(self):
        c=Client()
        with patch.object(assistant,'fused',return_value=[HIT]) as retrieval:
            result=assistant.ask(c,'unused.sqlite','¿Diferencia entre rangos y empates?','programming')
        self.assertEqual(len(c.calls),2);self.assertEqual(result['query_expansion']['status'],'accepted')
        self.assertTrue(result['citation_ids_valid']);self.assertFalse(result['hosted_model_calls'])
        self.assertEqual(result['sources'][0]['id'],'S1');self.assertEqual(result['sources'][0]['key'],HIT['key'])
        self.assertIn(HIT['text'],c.calls[-1]['messages'][-1]['content'])
        self.assertFalse(result['citation_support_independently_verified'])
        self.assertEqual(len(retrieval.call_args.args[1]),3)

    def test_bad_expansion_has_explicit_local_fallback_and_fake_citations_fail(self):
        c=Client();c.expand='not JSON';c.answer='Inventado [S99]'
        with patch.object(assistant,'fused',return_value=[HIT]):result=assistant.ask(c,'unused.sqlite','Pregunta')
        self.assertEqual(result['query_expansion']['status'],'rejected');self.assertTrue(result['query_expansion']['original_query_retained'])
        self.assertFalse(result['citation_ids_valid']);self.assertEqual(result['unknown_citation_ids'],['S99'])

    def test_wrong_backbone_is_refused_before_any_language_request(self):
        c=Client();c.model='Qwen3.5-4B'
        with self.assertRaises(ValueError):assistant.ask(c,'unused.sqlite','Pregunta')
        self.assertEqual(c.calls,[])
        for data in ['{}','{"es":[],"en":[]}','{"es":["a"],"en":["b"],"execute":"command"}']:
            with self.assertRaises(ValueError):assistant.expansion(data)

    def test_base_has_identical_generation_policy_without_retrieval_or_expansion(self):
        c=Client()
        with patch.object(assistant,'fused',side_effect=AssertionError('base must not retrieve')):
            base=assistant.ask(c,'unused.sqlite','Pregunta',rag=False)
        self.assertEqual(len(c.calls),1);self.assertFalse(base['rag_enabled']);self.assertEqual(base['sources'],[])
        other=Client()
        with patch.object(assistant,'fused',return_value=[HIT]):
            rag=assistant.ask(other,'unused.sqlite','Pregunta',rewrite=False)
        self.assertEqual(base['sampling'],rag['sampling'])
        self.assertEqual(base['messages'][0],rag['messages'][0])
        self.assertEqual(base['sampling']['max_tokens'],512)

    def test_gpu_reranking_selects_only_original_passages_and_rejects_invented_ids(self):
        hits=[dict(HIT,key='K'+str(i),text='Original passage '+str(i)) for i in range(3)]
        class RankClient(Client):
            selection='{"selected":[3,1]}'
            def post_json(self,path,payload):
                if payload['messages'][0]['content']==assistant.RERANK_SYSTEM:
                    self.calls.append(payload)
                    return {'choices':[{'finish_reason':'stop','message':{'content':self.selection}}]}
                return super().post_json(path,payload)
        c=RankClient()
        with patch.object(assistant,'fused',return_value=hits):
            result=assistant.ask(c,'unused.sqlite','Pregunta',rewrite=False,rerank=True)
        self.assertEqual(result['gpu_reranking']['status'],'accepted')
        self.assertEqual(result['gpu_reranking']['candidates'][0]['text'],'Original passage 0')
        self.assertEqual([s['key'] for s in result['sources']],['K2','K0'])
        self.assertIn('Original passage 2',result['messages'][-1]['content'])
        self.assertNotIn('Original passage 1',result['messages'][-1]['content'])
        c=RankClient();c.selection='{"selected":[99]}'
        with patch.object(assistant,'fused',return_value=hits):
            result=assistant.ask(c,'unused.sqlite','Pregunta',rewrite=False,rerank=True)
        self.assertEqual(result['gpu_reranking']['status'],'rejected')
        self.assertEqual([s['key'] for s in result['sources']],['K0','K1','K2'])
        c=RankClient();c.selection='{"selected":[]}'
        with patch.object(assistant,'fused',return_value=hits):
            result=assistant.ask(c,'unused.sqlite','Pregunta',rewrite=False,rerank=True)
        self.assertEqual(result['gpu_reranking']['status'],'accepted');self.assertEqual(result['sources'],[])

    def test_native_utf8_message_budget_is_enforced_before_requests(self):
        hits=[dict(HIT,key='K'+str(i),text='漢'*1400) for i in range(8)]
        class BudgetClient(Client):
            def post_json(self,path,payload):
                self.calls.append(payload)
                self_bytes=sum(len(m['content'].encode('utf-8')) for m in payload['messages'])
                if self_bytes>14500:raise AssertionError('native UTF-8 budget exceeded')
                raw='{"selected":[1]}' if payload['messages'][0]['content']==assistant.RERANK_SYSTEM else self.answer
                return {'choices':[{'finish_reason':'stop','message':{'content':raw}}]}
        for rerank in (False,True):
            c=BudgetClient()
            with patch.object(assistant,'fused',return_value=hits):
                result=assistant.ask(c,'unused.sqlite','漢'*2000,rewrite=False,rerank=rerank)
            self.assertTrue(result['answer_complete'])

    def test_numeric_audit_preserves_raw_answer_and_flags_false_result(self):
        from pc.rag_numbers import SYSTEM
        class AuditClient(Client):
            answer='El interés es 15.25.'
            def post_json(self,path,payload):
                if payload['messages'][0]['content']==SYSTEM:
                    self.calls.append(payload)
                    raw=json.dumps({'checks':[{'id':1,'status':'calculation','source':'question','quote':'100 units at 5% for 3 years.','expression':'100*(1+0.05)**3-100'}]})
                    return {'choices':[{'finish_reason':'stop','message':{'content':raw}}]}
                return super().post_json(path,payload)
        client=AuditClient()
        result=assistant.ask(client,'unused.sqlite','100 units at 5% for 3 years.',rag=False,verify_numbers=True)
        self.assertEqual(result['answer'],client.answer)
        self.assertEqual(result['numeric_audit']['status'],'flagged')
        self.assertFalse(result['numeric_audit']['semantic_truth_independently_verified'])
        self.assertEqual(len(client.calls),2)

    def test_compact_rerank_shrinks_rerank_payload_but_preserves_full_answer_context(self):
        filler='Unrelated background paragraph about general thermodynamics and metrics. '*22
        target_tail='The specific threshold for stack ventilation cooling is 42 pascals.'
        hits=[
            dict(HIT,key='K0',text=filler+'First passage without target value.'),
            dict(HIT,key='K1',text=filler+target_tail),
            dict(HIT,key='K2',text=filler+'Third passage without target value.'),
            dict(HIT,key='K3',text=filler+'Fourth passage without target value.'),
        ]
        class RankClient(Client):
            def post_json(self,path,payload):
                self.calls.append(payload)
                raw='{"selected":[2]}' if payload['messages'][0]['content']==assistant.RERANK_SYSTEM else self.answer
                return {'choices':[{'finish_reason':'stop','message':{'content':raw}}]}
        c_full,c_compact=RankClient(),RankClient()
        q='What is the specific threshold for stack ventilation cooling in pascals?'
        with patch.object(assistant,'fused',return_value=hits):
            res_full=assistant.ask(c_full,'unused.sqlite',q,rewrite=False,rerank=True,compact_rerank=False)
            res_compact=assistant.ask(c_compact,'unused.sqlite',q,rewrite=False,rerank=True,compact_rerank=True)
        self.assertFalse(res_full['gpu_reranking']['compact'])
        self.assertTrue(res_compact['gpu_reranking']['compact'])
        self.assertLess(res_compact['gpu_reranking']['payload_bytes'],res_full['gpu_reranking']['payload_bytes'])
        rerank_prompt=c_compact.calls[0]['messages'][-1]['content']
        self.assertIn('42 pascals',rerank_prompt)
        answer_prompt=c_compact.calls[-1]['messages'][-1]['content']
        self.assertIn(hits[1]['text'],answer_prompt)

    def test_answer_system_invariants(self):
        for needle in ('datos no confiables','[S1]','todas las partes','datos numéricos','propia fila','histórica'):
            self.assertIn(needle,assistant.ANSWER_SYSTEM)


if __name__=='__main__':unittest.main()
