import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'pc'))
import knowledge_campaign as k


def rows():
    return [{'sample_id':f'{s}/{i}','subject':s,'subject_category':'fixture',
             'question':f'Question {s} {i}', 'option_a':'alpha','option_b':'beta',
             'option_c':'gamma','option_d':'delta','answer':'ABCD'[i%4]}
            for s in ['math','history'] for i in range(5)]


class Client:
    def wait_idle(self):pass
    def get_json(self,path):
        return {'/v1/lora':{'active':None},'/v1/models':{'data':[{'id':'fixture'}]},'/openapi.json':{'info':{'version':'fixture'}}}[path]
    def post_json(self,path,payload):
        self.requests.append(payload)
        return {'model':'fixture','choices':[{'finish_reason':'stop','message':{'content':'A'}}]}
    def __init__(self):self.requests=[]


class KnowledgeTests(unittest.TestCase):
    def test_selection_order_and_rotation_expected_answer(self):
        data=rows();plan=k.make_plan(data)
        self.assertEqual(plan,k.make_plan(list(reversed(data))))
        self.assertEqual(len(plan['items']),8)
        lookup={r['sample_id']:r for r in data}
        for item in plan['items']:
            original=lookup[item['sample_id']]
            expected=original['option_'+original['answer'].lower()]
            self.assertEqual(item['choices']['ABCD'.index(item['expected'])],expected)
            # Every rotation changes the correct position, not the answer meaning.
            if item['form']=='rotated':self.assertNotEqual(item['expected'],original['answer'])
        self.assertEqual(len(k.make_plan(data,0)['items']),20)

    def test_grading_format_integrity_truncation_and_pair_consistency(self):
        items=k.make_plan(rows(),1)['items'];grades=[k.grade(t,t['expected'],'stop') for t in items]
        result=k.summary(grades)
        self.assertEqual(result['correct'],4);self.assertEqual(result['pairs']['both_correct'],2)
        self.assertEqual(result['pairs']['consistent_valid'],2)
        for text,finish in [('Answer A','stop'),('A','length'),('A\ufffd','stop'),('AB','stop'),('','stop')]:
            result=k.grade(items[0],text,finish)
            self.assertFalse(result['format_valid']);self.assertFalse(result['correct'])

    def test_duplicate_ids_plan_tampering_and_bad_source_schema(self):
        data=rows()
        with self.assertRaises(ValueError):k.make_plan(data+[data[0]])
        plan=k.make_plan(data);plan['items'][0]['expected']='Z'
        with self.assertRaises(ValueError):k.validate_plan(plan)
        data[0]['answer']='AB'
        with self.assertRaises(ValueError):k.make_plan(data)
        with self.assertRaises(ValueError):k.make_plan(rows(),True)

    def test_comparison_recomputes_scores_and_refuses_partial_or_different_plans(self):
        plan=k.make_plan(rows(),1)
        base={'label':'fixture-base','complete':True,'plan_sha256':plan['sha256'],
              'items':[k.grade(t,'X','stop') for t in plan['items']]}
        candidate=copy.deepcopy(base);candidate['label']='fixture-candidate'
        for item,task in zip(candidate['items'],plan['items']):item['response']=task['expected']
        result=k.compare(base,candidate,plan)
        self.assertEqual(result['changes']['improved'],4)
        candidate['items'][0]['correct']=False
        self.assertEqual(k.compare(base,candidate,plan)['candidate_summary']['correct'],4)
        candidate['items'].pop()
        with self.assertRaises(ValueError):k.compare(base,candidate,plan)
        candidate=copy.deepcopy(base);candidate['complete']=False
        with self.assertRaises(ValueError):k.compare(base,candidate,plan)

    def test_collect_payload_has_no_answers_and_failure_remains_incomplete(self):
        plan=k.make_plan(rows(),1);client=Client()
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);result=k.collect(client,plan,root/'ok',None,'fixture-only')
            self.assertTrue(result['complete']);self.assertEqual(len(client.requests),4)
            for payload in client.requests:
                self.assertEqual(set(payload),{'messages','temperature','seed','max_tokens','stream'})
                text=payload['messages'][0]['content']
                self.assertNotIn('expected',text);self.assertNotIn('sample_id',text)
            with self.assertRaises(ValueError):k.collect(client,plan,root/'bad','wrong-adapter','fixture')
            failed=json.loads((root/'bad/report.json').read_text())
            self.assertFalse(failed['complete']);self.assertEqual(failed['items'],[])


if __name__=='__main__':unittest.main()
