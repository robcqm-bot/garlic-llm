import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc import rag_pair_eval as pair
from pc.coding_real_collect import digest,source_text
from pc.coding_real_tasks import TASKS


def fixture(root,condition,truncated=False):
    root.mkdir();items=[];review={};state={'models':{'data':[{'id':'Qwen3.5-9B'}]},'lora':{'active':None}}
    for task in TASKS:
        raw='reviewed synthetic source '+task['id'];source=source_text(raw);sha=hashlib.sha256(source.encode()).hexdigest()
        ext={'c':'c','sql':'sql','python':'py'}[task['language']];name=task['id']+'.'+ext
        (root/name).write_bytes(source.encode());review[task['id']]=sha
        items.append(dict(id=task['id'],language=task['language'],file=name,source_sha256=sha,raw_response=raw,
                          finish_reason='length' if truncated and task['language']=='c' else 'stop',
                          wall_seconds=1.0,before=state,after=state))
    data=dict(complete=True,task_sha256=digest(TASKS),items=items,preflight=state,postflight=state,expected_adapter=None,
              sampling={'temperature':0,'seed':17,'max_tokens':1024},request_policy_sha256='same-policy',condition=condition,openapi_info={'version':'1.54'})
    (root/'collection.json').write_text(json.dumps(data));return review


class PairTests(unittest.TestCase):
    def test_incomplete_case_is_never_executed_or_discarded_from_denominator(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);b=root/'base';r=root/'rag';br=fixture(b,'base');rr=fixture(r,'rag',True)
            with patch.object(pair.evaluator,'evaluate_source',return_value=60) as execute:
                result=pair.evaluate_pair(b,r,br,rr)
            self.assertEqual(execute.call_count,5)
            self.assertEqual(result['results']['base']['passed'],3);self.assertEqual(result['results']['rag']['passed'],2)
            self.assertEqual(result['results']['rag']['tasks'],3)
            self.assertFalse(result['results']['rag']['cases'][0]['executed'])

    def test_every_hash_and_profile_are_checked_before_any_execution(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);b=root/'base';r=root/'rag';br=fixture(b,'base');rr=fixture(r,'rag')
            rr[TASKS[-1]['id']]='0'*64
            with patch.object(pair.evaluator,'evaluate_source') as execute,self.assertRaises(ValueError):pair.evaluate_pair(b,r,br,rr)
            execute.assert_not_called()
            rr=json.loads((r/'collection.json').read_text());rr['sampling']['seed']=18;(r/'collection.json').write_text(json.dumps(rr))
            review={i['id']:i['source_sha256'] for i in rr['items']}
            with patch.object(pair.evaluator,'evaluate_source') as execute,self.assertRaises(ValueError):pair.evaluate_pair(b,r,br,review)
            execute.assert_not_called()
            rr['sampling']['seed']=17;rr['preflight']['lora']['active']='forbidden-adapter';(r/'collection.json').write_text(json.dumps(rr))
            with patch.object(pair.evaluator,'evaluate_source') as execute,self.assertRaises(ValueError):pair.evaluate_pair(b,r,br,review)
            execute.assert_not_called()


if __name__=='__main__':unittest.main()
